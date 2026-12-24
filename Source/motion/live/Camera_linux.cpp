#include "CameraThread.h"

#if JUCE_LINUX
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// Video4Linux. A camera is a /dev/video node, but not every node is a camera:
// most webcams have a second one, for its frames' details.
namespace motion::camera {
namespace {
int control(int file, unsigned long request, void* argument) {
    int result = 0;
    do { result = ioctl(file, request, argument); } while (result == -1 && errno == EINTR);
    return result;
}

class Node {
public:
    explicit Node(const juce::String& path) : file(::open(path.toRawUTF8(), O_RDWR | O_NONBLOCK | O_CLOEXEC)), error(file < 0 ? errno : 0) {}
    ~Node() { if (file >= 0) { ::close(file); } }
    Node(const Node&) = delete;
    Node& operator=(const Node&) = delete;

    const int file;
    // Why it didn't open.
    const int error;
};

State stateFor(int error) {
    if (error == EACCES || error == EPERM) { return State::refused; }
    if (error == EBUSY) { return State::busy; }
    if (error == ENODEV || error == ENXIO || error == ENOENT) { return State::unplugged; }
    return State::failed;
}

// Pictures osci-motion can read. Where two are as large and as smooth, the
// earlier is less work.
constexpr std::uint32_t formats[] {V4L2_PIX_FMT_YUYV, V4L2_PIX_FMT_UYVY, V4L2_PIX_FMT_NV12, V4L2_PIX_FMT_YUV420, V4L2_PIX_FMT_MJPEG, V4L2_PIX_FMT_JPEG};

std::vector<std::uint32_t> readableFormats(int file) {
    std::vector<std::uint32_t> offered, result;
    v4l2_fmtdesc description {};
    description.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    for (; control(file, VIDIOC_ENUM_FMT, &description) == 0; ++description.index) { offered.push_back(description.pixelformat); }
    for (const auto format : formats) {
        if (std::find(offered.begin(), offered.end(), format) != offered.end()) { result.push_back(format); }
    }
    return result;
}

// Whether it sends pictures osci-motion can read, and what it is called.
// The infrared cameras laptops know faces by send none.
std::optional<juce::String> captures(int file) {
    v4l2_capability about {};
    if (control(file, VIDIOC_QUERYCAP, &about) != 0) { return std::nullopt; }
    const auto can = (about.capabilities & V4L2_CAP_DEVICE_CAPS) != 0 ? about.device_caps : about.capabilities;
    if ((can & V4L2_CAP_VIDEO_CAPTURE) == 0 || (can & V4L2_CAP_STREAMING) == 0 || readableFormats(file).empty()) { return std::nullopt; }
    return juce::String::fromUTF8(reinterpret_cast<const char*>(about.card));
}

// "Integrated Camera: Integrated C" is a name said twice and cut short.
juce::String tidy(const juce::String& name) {
    const auto first = name.upToFirstOccurrenceOf(": ", false, false).trim();
    const auto second = name.fromFirstOccurrenceOf(": ", false, false).trim();
    return second.isNotEmpty() && first.startsWith(second) ? first : name.trim();
}

juce::String realPath(const juce::String& path) {
    char result[PATH_MAX] {};
    return ::realpath(path.toRawUTF8(), result) != nullptr ? juce::String::fromUTF8(result) : juce::String();
}

// Where a camera is plugged in, for one with no name of its own. Nodes are
// numbered as they appear, so their numbers don't last, except those of
// cameras made by software: whoever made them chose the number.
juce::String place(const juce::String& entry, const juce::String& node, int index) {
    const auto parent = realPath(entry).upToLastOccurrenceOf("/video4linux/", false, false).fromFirstOccurrenceOf("/sys/devices/", false, false);
    return parent.startsWith("virtual") ? "virtual/" + node : parent + "/" + juce::String(index);
}

// What each webcam's node said when it was asked. Opening one can wake the
// camera, and the list is looked at every second.
class Asked {
public:
    // What captures() says, or the error that kept it from asking.
    struct Answer {
        std::optional<juce::String> name;
        int error = 0;
    };
    Answer ask(const juce::String& path) {
        struct stat about {};
        if (::stat(path.toRawUTF8(), &about) != 0) { return {std::nullopt, errno}; }
        const Made made {static_cast<std::uint64_t>(about.st_ino), static_cast<std::int64_t>(about.st_ctim.tv_sec), static_cast<std::int64_t>(about.st_ctim.tv_nsec)};
        {
            const juce::SpinLock::ScopedLockType lock(asking);
            const auto known = webcams.find(path);
            if (known != webcams.end() && known->second.first == made) { return {known->second.second}; }
        }
        const Node node(path);
        if (node.file < 0) { return {std::nullopt, node.error}; }
        const auto name = captures(node.file);
        // Only a webcam's own driver: a camera made by software comes and
        // goes with whatever fills it.
        v4l2_capability driver {};
        if (control(node.file, VIDIOC_QUERYCAP, &driver) == 0 && juce::String::fromUTF8(reinterpret_cast<const char*>(driver.driver)) == "uvcvideo") {
            const juce::SpinLock::ScopedLockType lock(asking);
            webcams[path] = {made, name};
        }
        return {name};
    }

private:
    // Changes with the node, and with who may use it.
    using Made = std::tuple<std::uint64_t, std::int64_t, std::int64_t>;
    juce::SpinLock asking;
    std::map<juce::String, std::pair<Made, std::optional<juce::String>>> webcams;
};

struct Found {
    Device device;
    juce::String path;
};

std::vector<Found> find() {
    // Never destroyed: a camera's thread may still look at it on quitting.
    static auto& asked = *new Asked;
    std::map<juce::String, juce::String> lasting;
    for (const auto& link : juce::File("/dev/v4l/by-id").findChildFiles(juce::File::findFilesAndDirectories, false)) {
        lasting[realPath(link.getFullPathName())] = link.getFileName();
    }
    std::vector<Found> result;
    auto entries = juce::File("/sys/class/video4linux").findChildFiles(juce::File::findFilesAndDirectories, false, "video*");
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.getFileName().compareNatural(b.getFileName()) < 0; });
    for (const auto& entry : entries) {
        const auto path = "/dev/" + entry.getFileName();
        const auto index = entry.getChildFile("index").loadFileAsString().getIntValue();
        const auto answer = asked.ask(path);
        juce::String name;
        if (answer.name.has_value()) {
            name = *answer.name;
        } else if (stateFor(answer.error) == State::refused && index == 0) {
            // It can't be asked, but a camera's first node is the one with pictures.
            name = entry.getChildFile("name").loadFileAsString();
        } else {
            continue;
        }
        const auto known = lasting.find(path);
        const auto id = known != lasting.end() ? known->second : place(entry.getFullPathName(), entry.getFileName(), index);
        const auto same = std::count_if(result.begin(), result.end(), [&](const auto& found) { return found.device.id == id || found.device.id.startsWith(id + " "); });
        result.push_back({{tidy(name), same > 0 ? id + " " + juce::String(same + 1) : id}, path});
    }
    return result;
}

struct Mode {
    std::uint32_t format = 0;
    Shape shape;
};

// The best it does at that size, or 0 if it doesn't say.
double fastest(int file, std::uint32_t format, int width, int height) {
    v4l2_frmivalenum interval {};
    interval.pixel_format = format;
    interval.width = static_cast<std::uint32_t>(width);
    interval.height = static_cast<std::uint32_t>(height);
    double best = 0;
    for (; control(file, VIDIOC_ENUM_FRAMEINTERVALS, &interval) == 0; ++interval.index) {
        const auto each = interval.type == V4L2_FRMIVAL_TYPE_DISCRETE ? interval.discrete : interval.stepwise.min;
        if (each.numerator > 0) { best = std::max(best, static_cast<double>(each.denominator) / each.numerator); }
        if (interval.type != V4L2_FRMIVAL_TYPE_DISCRETE) { break; }
    }
    return best;
}

std::optional<Mode> choose(int file) {
    std::optional<Mode> best;
    const auto consider = [&](std::uint32_t format, int width, int height) {
        const Shape shape {width, height, fastest(file, format, width, height)};
        if (!best.has_value() || shape.betterThan(best->shape)) { best = Mode {format, shape}; }
    };
    for (const auto format : readableFormats(file)) {
        v4l2_frmsizeenum size {};
        size.pixel_format = format;
        for (; control(file, VIDIOC_ENUM_FRAMESIZES, &size) == 0; ++size.index) {
            if (size.type == V4L2_FRMSIZE_TYPE_DISCRETE) {
                consider(format, static_cast<int>(size.discrete.width), static_cast<int>(size.discrete.height));
                continue;
            }
            const auto& range = size.stepwise;
            const auto within = [](std::uint32_t wanted, std::uint32_t least, std::uint32_t most, std::uint32_t step) {
                return static_cast<int>(least + (std::clamp(wanted, least, most) - least) / std::max(1u, step) * std::max(1u, step));
            };
            consider(format, within(Shape::mostWidth, range.min_width, range.max_width, range.step_width), within(Shape::mostHeight, range.min_height, range.max_height, range.step_height));
            break;
        }
        // It lists no sizes: asked for the one wanted, it gives its nearest.
        if (size.index == 0 && !best.has_value()) { best = Mode {format, {}}; }
    }
    return best;
}

std::uint8_t clip(int value) { return static_cast<std::uint8_t>(std::clamp(value >> 8, 0, 255)); }

// Two pixels sharing their colour, as cameras send them (BT.601, 16 to 235).
void writePair(std::uint8_t* out, int first, int second, int u, int v) {
    const auto blue = 516 * (u - 128) + 128, green = -100 * (u - 128) - 208 * (v - 128) + 128, red = 409 * (v - 128) + 128;
    for (const auto luma : {first, second}) {
        const auto light = 298 * (luma - 16);
        out[0] = clip(light + blue);
        out[1] = clip(light + green);
        out[2] = clip(light + red);
        out[3] = 255;
        out += 4;
    }
}

// A camera's JPEG with nothing in it that the reader trusts and shouldn't.
// Frames do arrive damaged, over a poor cable, and JUCE's reader writes out of
// bounds on a bad header. Damage to the picture itself only looks wrong.
class CheckedJpeg {
public:
    // The same picture with only the parts that draw it, or nothing if its
    // header isn't sound. Good until the next.
    const std::vector<std::uint8_t>* check(const std::uint8_t* data, std::size_t size) {
        clean.assign({0xff, 0xd8});
        parts.clear();
        quantised = 0;
        if (size < 4 || data[0] != 0xff || data[1] != 0xd8) { return nullptr; }
        for (std::size_t at = 2; at + 4 <= size;) {
            const auto marker = data[at + 1];
            const auto length = static_cast<std::size_t>(data[at + 2] << 8 | data[at + 3]);
            if (data[at] != 0xff || length < 2 || at + 2 + length > size) { return nullptr; }
            const auto* body = data + at + 4;
            const auto count = length - 2;
            const auto end = at + 2 + length;
            const auto restart = marker == 0xdd, start = marker == 0xda;
            const auto drawn = marker == 0xdb || marker == 0xc4 || marker == 0xc0 || marker == 0xc1 || restart || start;
            if (marker == 0xdb && !quantisation(body, count)) { return nullptr; }
            if (marker == 0xc4 && !codes(body, count)) { return nullptr; }
            if ((marker == 0xc0 || marker == 0xc1) && !frame(body, count)) { return nullptr; }
            if (restart && count != 2) { return nullptr; }
            if (start && !scan(body, count)) { return nullptr; }
            if (drawn) { clean.insert(clean.end(), data + at, data + end); }
            if (start) {
                picture(data + end, data + size);
                return &clean;
            }
            at = end;
        }
        return nullptr;
    }

private:
    struct Part {
        int id = 0, across = 0, down = 0, table = 0;
    };
    bool quantisation(const std::uint8_t* body, std::size_t count) {
        while (count > 0) {
            const auto wide = body[0] >> 4, table = body[0] & 15;
            const auto size = static_cast<std::size_t>(1 + 64 * (wide + 1));
            if (wide > 1 || table > 3 || size > count) { return false; }
            quantised |= 1 << table;
            body += size;
            count -= size;
        }
        return true;
    }
    static bool codes(const std::uint8_t* body, std::size_t count) {
        while (count > 0) {
            if (count < 17) { return false; }
            const auto kind = body[0] >> 4, table = body[0] & 15;
            std::size_t total = 0;
            // No more codes of each length than there is room for.
            int used = 0;
            for (int bits = 1; bits <= 16; ++bits) {
                total += body[bits];
                used = used * 2 + body[bits];
                if (used > 1 << bits) { return false; }
            }
            const auto size = 17 + total;
            if (kind > 1 || table > 3 || total > 256 || size > count) { return false; }
            if (kind == 0 && std::any_of(body + 17, body + size, [](auto value) { return value > 11; })) { return false; }
            body += size;
            count -= size;
        }
        return true;
    }
    bool frame(const std::uint8_t* body, std::size_t count) {
        if (!parts.empty() || count < 6 || body[0] != 8) { return false; }
        const auto height = body[1] << 8 | body[2], width = body[3] << 8 | body[4], number = static_cast<int>(body[5]);
        if (width < 1 || height < 1 || width > 8192 || height > 8192 || (number != 1 && number != 3) || count != static_cast<std::size_t>(6 + 3 * number)) { return false; }
        int blocks = 0;
        for (int index = 0; index < number; ++index) {
            const auto* each = body + 6 + 3 * index;
            const Part part {each[0], each[1] >> 4, each[1] & 15, each[2]};
            const auto& first = parts.empty() ? part : parts.front();
            if (part.across < 1 || part.down < 1 || part.across > 4 || part.down > 4 || part.table > 3) { return false; }
            if (first.across % part.across != 0 || first.down % part.down != 0) { return false; }
            blocks += part.across * part.down;
            parts.push_back(part);
        }
        return blocks <= 10;
    }
    bool scan(const std::uint8_t* body, std::size_t count) const {
        if (parts.empty() || count != 4 + 2 * parts.size() || body[0] != parts.size()) { return false; }
        for (std::size_t index = 0; index < parts.size(); ++index) {
            const auto tables = body[2 + 2 * index];
            if (body[1 + 2 * index] != parts[index].id || (tables >> 4) > 1 || (tables & 15) > 1 || (quantised & 1 << parts[index].table) == 0) { return false; }
        }
        return true;
    }
    // As far as the first thing that isn't picture, and an end put to it.
    void picture(const std::uint8_t* at, const std::uint8_t* end) {
        const auto* stop = at;
        while (stop < end) {
            stop = std::find(stop, end, std::uint8_t {0xff});
            if (end - stop < 2) { break; }
            if (stop[1] != 0 && (stop[1] < 0xd0 || stop[1] > 0xd7)) { break; }
            stop += 2;
        }
        clean.insert(clean.end(), at, stop);
        clean.insert(clean.end(), {0xff, 0xd9});
    }

    std::vector<std::uint8_t> clean;
    std::vector<Part> parts;
    int quantised = 0;
};

// Turns what the camera sends into a Picture, in memory of its own.
class Converter {
public:
    explicit Converter(const v4l2_pix_format& chosen)
        : format(chosen.pixelformat), width(static_cast<int>(chosen.width) & ~1), height(static_cast<int>(chosen.height)), line(chosen.bytesperline) {
        const auto least = format == V4L2_PIX_FMT_YUYV || format == V4L2_PIX_FMT_UYVY ? chosen.width * 2 : chosen.width;
        line = std::max<std::size_t>(line, least);
    }

    // None if the frame was cut short.
    std::optional<Picture> convert(const std::uint8_t* data, std::size_t size) {
        if (format == V4L2_PIX_FMT_MJPEG || format == V4L2_PIX_FMT_JPEG) { return decode(data, size); }
        const auto rows = static_cast<std::size_t>(height);
        const auto packed = format == V4L2_PIX_FMT_YUYV || format == V4L2_PIX_FMT_UYVY;
        const auto colourRows = (rows + 1) / 2;
        if (size < line * rows + (packed ? 0 : format == V4L2_PIX_FMT_NV12 ? line * colourRows : line / 2 * colourRows * 2)) { return std::nullopt; }
        const auto stride = room(width, height);
        for (int y = 0; y < height; ++y) {
            auto* out = pixels.data() + static_cast<std::size_t>(y) * stride;
            const auto* row = data + static_cast<std::size_t>(y) * line;
            if (packed) {
                const auto light = format == V4L2_PIX_FMT_YUYV ? 0 : 1, colour = 1 - light;
                for (int x = 0; x < width; x += 2, row += 4, out += 8) { writePair(out, row[light], row[light + 2], row[colour], row[colour + 2]); }
                continue;
            }
            const auto* colours = data + line * rows;
            const auto half = static_cast<std::size_t>(y / 2);
            const auto together = format == V4L2_PIX_FMT_NV12;
            const auto* u = colours + half * (together ? line : line / 2);
            const auto* v = together ? u + 1 : u + line / 2 * colourRows;
            const auto step = together ? 2 : 1;
            for (int x = 0; x < width; x += 2, row += 2, u += step, v += step, out += 8) { writePair(out, row[0], row[1], *u, *v); }
        }
        return Picture {pixels.data(), width, height, stride};
    }

private:
    std::size_t room(int across, int down) {
        const auto stride = static_cast<std::size_t>(across) * 4;
        pixels.resize(stride * static_cast<std::size_t>(down));
        return stride;
    }
    std::optional<Picture> decode(const std::uint8_t* data, std::size_t size) {
        const auto* checked = jpeg.check(data, size);
        if (checked == nullptr) { return std::nullopt; }
        juce::MemoryInputStream stream(checked->data(), checked->size(), false);
        const auto image = juce::JPEGImageFormat().decodeImage(stream);
        if (!image.isValid()) { return std::nullopt; }
        const juce::Image::BitmapData from(image, juce::Image::BitmapData::readOnly);
        const auto stride = room(from.width, from.height);
        for (int y = 0; y < from.height; ++y) {
            const auto* in = from.getLinePointer(y);
            auto* out = pixels.data() + static_cast<std::size_t>(y) * stride;
            for (int x = 0; x < from.width; ++x, in += from.pixelStride, out += 4) {
                const auto* colour = reinterpret_cast<const juce::PixelRGB*>(in);
                out[0] = colour->getBlue();
                out[1] = colour->getGreen();
                out[2] = colour->getRed();
                out[3] = 255;
            }
        }
        return Picture {pixels.data(), from.width, from.height, stride};
    }

    const std::uint32_t format;
    const int width, height;
    std::size_t line;
    std::vector<std::uint8_t> pixels;
    CheckedJpeg jpeg;
};

// The frames' memory, shared with the camera, and the camera sending while
// this lasts.
class Frames {
public:
    explicit Frames(int device) : file(device) {}
    ~Frames() {
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        control(file, VIDIOC_STREAMOFF, &type);
        for (const auto& [start, length] : memory) { ::munmap(start, length); }
        v4l2_requestbuffers none {};
        none.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        none.memory = V4L2_MEMORY_MMAP;
        control(file, VIDIOC_REQBUFS, &none);
    }
    // 0, or why not.
    int start() {
        v4l2_requestbuffers request {};
        request.count = 4;
        request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        request.memory = V4L2_MEMORY_MMAP;
        if (control(file, VIDIOC_REQBUFS, &request) != 0) { return errno; }
        for (std::uint32_t index = 0; index < request.count; ++index) {
            auto buffer = described(index);
            if (control(file, VIDIOC_QUERYBUF, &buffer) != 0) { return errno; }
            auto* start = ::mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, file, buffer.m.offset);
            if (start == MAP_FAILED) { return errno; }
            memory.emplace_back(start, buffer.length);
            if (control(file, VIDIOC_QBUF, &buffer) != 0) { return errno; }
        }
        int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        return control(file, VIDIOC_STREAMON, &type) != 0 ? errno : 0;
    }
    // The newest frame waiting, if there is a whole one: older ones are let
    // go. 0, or why the camera can't go on.
    template <typename Take>
    int newest(Take&& take) {
        std::optional<v4l2_buffer> latest;
        for (;;) {
            auto buffer = described(0);
            if (control(file, VIDIOC_DQBUF, &buffer) != 0) {
                if (errno != EAGAIN) { return errno; }
                break;
            }
            if (latest.has_value() && control(file, VIDIOC_QBUF, &*latest) != 0) { return errno; }
            latest = buffer;
        }
        if (!latest.has_value()) { return 0; }
        if ((latest->flags & V4L2_BUF_FLAG_ERROR) == 0 && latest->index < memory.size()) {
            const auto& [start, length] = memory[latest->index];
            take(static_cast<const std::uint8_t*>(start), std::min<std::size_t>(latest->bytesused, length));
        }
        return control(file, VIDIOC_QBUF, &*latest) != 0 ? errno : 0;
    }

private:
    static v4l2_buffer described(std::uint32_t index) {
        v4l2_buffer buffer {};
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = index;
        return buffer;
    }
    const int file;
    std::vector<std::pair<void*, std::size_t>> memory;
};

bool plugged(const juce::String& id) {
    const auto all = find();
    return std::any_of(all.begin(), all.end(), [&](const auto& found) { return found.device.id == id; });
}

// The state it ends in, if not because its stream has gone.
State readFrom(int file, Reading& reading) {
    const auto mode = choose(file);
    if (!mode.has_value()) { return State::failed; }
    v4l2_format format {};
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    format.fmt.pix.width = static_cast<std::uint32_t>(mode->shape.width);
    format.fmt.pix.height = static_cast<std::uint32_t>(mode->shape.height);
    format.fmt.pix.pixelformat = mode->format;
    format.fmt.pix.field = V4L2_FIELD_NONE;
    if (control(file, VIDIOC_S_FMT, &format) != 0) { return stateFor(errno); }
    // It may give something else than it was asked for.
    if (std::find(std::begin(formats), std::end(formats), format.fmt.pix.pixelformat) == std::end(formats)) { return State::failed; }
    // Some have one speed, and say no.
    v4l2_streamparm speed {};
    speed.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    speed.parm.capture.timeperframe = {1, 30};
    control(file, VIDIOC_S_PARM, &speed);

    Converter converter(format.fmt.pix);
    Frames frames(file);
    const auto refused = frames.start();
    if (refused != 0) { return stateFor(refused); }
    int quiet = 0;
    while (!reading.gone()) {
        pollfd waiting {file, POLLIN, 0};
        // Woken by each frame; now and then without any, to see if it's gone.
        const auto ready = ::poll(&waiting, 1, 100);
        if (ready < 0 && errno != EINTR) { return stateFor(errno); }
        if (ready <= 0) {
            if (++quiet % 20 == 0 && !plugged(reading.id)) { return State::unplugged; }
            continue;
        }
        quiet = 0;
        const auto error = frames.newest([&](const std::uint8_t* data, std::size_t size) {
            const auto picture = converter.convert(data, size);
            if (picture.has_value()) { reading.deliver(*picture); }
        });
        if (error != 0 || (waiting.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            // A camera pulled out can fail in other ways before it is gone.
            reading.wake.wait(200);
            return plugged(reading.id) ? stateFor(error) : State::unplugged;
        }
    }
    return State::starting;
}

void read(const std::shared_ptr<Reading>& shared) {
    auto& reading = *shared;
    const auto all = find();
    const auto found = std::find_if(all.begin(), all.end(), [&](const auto& each) { return each.device.id == reading.id; });
    if (found == all.end()) {
        reading.become(State::unplugged);
        return;
    }
    State ended;
    {
        const Node node(found->path);
        ended = node.file < 0 ? stateFor(node.error) : readFrom(node.file, reading);
    }
    // Once it is closed: this may be tried again as soon as it is seen.
    reading.become(ended);
}

class LinuxSystem final : public System {
public:
    std::vector<Device> devices() override {
        std::vector<Device> result;
        for (auto& found : find()) { result.push_back(std::move(found.device)); }
        return result;
    }
    std::unique_ptr<Stream> open(const juce::String& id, Receive receive) override { return streams.open(id, std::move(receive), read); }

private:
    ThreadStreams streams;
};
}

System& System::native() {
    static LinuxSystem system;
    return system;
}
}
#endif
