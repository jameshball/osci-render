#include "MotionCli.h"
#include "CommandNames.h"
#include "FrameStats.h"
#include "SignalDiff.h"
#include "ScopeRender.h"
#include "PropertyReference.h"
#include "../export/SignalExporter.h"
#include "../import/VideoSourcePreparer.h"
#include "../../video/VideoEncodingConstants.h"

// osci-motion on the command line: projects drawn offline exactly as Export
// draws them, to a signal, numbers, or (rendered by the app) video and
// pictures of frames, so a change to the renderer can be seen on real
// projects and compared before and after.

namespace {
using namespace motion::cli;

juce::File fileArgument(const juce::String& text) { return juce::File::getCurrentWorkingDirectory().getChildFile(text); }

// A project's or recipe's name, for what is written from it.
juce::String sceneName(const juce::File& file) {
    const auto name = file.getFileName();
    return Recipe::isRecipe(file) ? name.dropLastCharacters(juce::String(".recipe.json").length()) : file.getFileNameWithoutExtension();
}

// The arguments after the command that are not options.
juce::StringArray positional(const juce::ArgumentList& args) {
    juce::StringArray found;
    for (int index = 1; index < args.size(); ++index) {
        if (!args[index].isOption()) { found.add(args[index].text); }
    }
    return found;
}

bool isNumber(const juce::String& text) {
    const auto trimmed = text.trim();
    return trimmed.isNotEmpty() && trimmed.containsOnly("0123456789.-+eE") && trimmed.containsAnyOf("0123456789");
}

// --rate, or 0: the project's own (48 kHz times its ratio).
double sampleRateOf(const juce::ArgumentList& args) {
    const auto text = args.getValueForOption("--rate");
    if (text.isEmpty()) { return 0; }
    const auto rate = text.getDoubleValue();
    if (!motion::Project::validSampleRate(rate)) { juce::ConsoleApplication::fail("--rate must be a sample rate in Hz from " + juce::String(motion::Project::lowestSampleRate, 0) + " to " + juce::String(motion::Project::highestSampleRate, 0) + "."); }
    return rate;
}

// The frames asked for: --at=times (seconds, comma separated), or --frames=N
// evenly over the composition (8 unless asked). A time past `last` (the last
// frame's start) is the last frame.
std::vector<double> timesOf(const juce::ArgumentList& args, double duration, double last, double frameRate) {
    const auto at = args.getValueForOption("--at");
    if (args.containsOption("--at")) {
        std::vector<double> times;
        for (const auto& time : juce::StringArray::fromTokens(at, ",", {})) {
            if (!isNumber(time)) { juce::ConsoleApplication::fail("--at takes times in seconds, with commas between: --at=1.5,3"); }
            times.push_back(motion::Stretches::frameStart(motion::Stretches::within(time.getDoubleValue(), last), frameRate));
        }
        return times;
    }
    const auto count = args.getValueForOption("--frames");
    if (args.containsOption("--frames") && (!isNumber(count) || count.getIntValue() < 1)) { juce::ConsoleApplication::fail("--frames takes how many, from 1 up: --frames=12"); }
    return frameTimes(duration, count.isEmpty() ? 8 : std::max(1, count.getIntValue()));
}

std::vector<double> timesOf(const juce::ArgumentList& args, const Composition& composition) {
    return timesOf(args, composition.duration(), motion::Stretches::lastFrame(composition.duration(), composition.frameRate), composition.frameRate);
}

Composition open(const juce::File& file, double sampleRate) {
    if (!file.existsAsFile()) { juce::ConsoleApplication::fail("There is no project at " + file.getFullPathName() + "."); }
    Composition composition;
    const auto opened = Composition::open(file, sampleRate, composition);
    if (opened.failed()) { juce::ConsoleApplication::fail(file.getFileName() + ": " + opened.getErrorMessage()); }
    return composition;
}

void say(const juce::String& line) { std::cout << line << std::endl; }

juce::String timeText(double seconds) { return juce::String(seconds, 3) + " s"; }

std::vector<BeamFrame::Stats> statsAt(const Composition& composition, const std::vector<double>& times) {
    std::vector<BeamFrame::Stats> stats;
    for (const auto time : times) { stats.push_back(BeamFrame::at(composition, time).stats()); }
    return stats;
}

void writeImage(const juce::Image& image, const juce::File& file) {
    file.deleteFile();
    juce::FileOutputStream stream(file);
    if (!stream.openedOk() || !juce::PNGImageFormat().writeImageToStream(image, stream)) { juce::ConsoleApplication::fail("Couldn't write " + file.getFullPathName() + "."); }
}

// Each frame as the Scope shows it, taken from a video the app rendered at
// `at` (its time in the video for each of `times`), as its own image, or with `sheet` all of them
// on one, in rows of four, each with its time.
void writePreviews(const juce::File& video, const std::vector<double>& times, const std::function<double(std::size_t)>& at, const juce::File& folder, const juce::String& name, bool sheet) {
    if (!folder.createDirectory()) { juce::ConsoleApplication::fail("Couldn't make " + folder.getFullPathName() + "."); }
    juce::Array<juce::File> stills;
    for (std::size_t index = 0; index < times.size(); ++index) {
        // Its index first: two times can round to the same name.
        const auto file = folder.getChildFile(name + "-" + juce::String(index + 1) + "-" + juce::String(times[index], 3) + "s.png");
        const auto taken = ScopeRender::still(video, at(index), file);
        if (taken.failed()) { juce::ConsoleApplication::fail(taken.getErrorMessage()); }
        stills.add(file);
        if (!sheet) { say("Preview " + file.getFullPathName()); }
    }
    if (!sheet) { return; }
    constexpr int size = 360, across = 4;
    const auto count = static_cast<int>(times.size());
    juce::Image image(juce::Image::RGB, size * std::min(count, across), size * ((count + across - 1) / across), true);
    juce::Graphics g(image);
    g.fillAll(juce::Colours::black);
    for (int index = 0; index < count; ++index) {
        const juce::Rectangle<int> cell(size * (index % across), size * (index / across), size, size);
        const auto still = juce::ImageFileFormat::loadFrom(stills[index]);
        // An image is drawn at the opacity of the colour last set (the cell's faint border).
        g.setOpacity(1.0f);
        g.drawImage(still, cell.toFloat(), juce::RectanglePlacement::centred);
        g.setColour(juce::Colours::white.withAlpha(.6f));
        g.drawText(juce::String(times[static_cast<std::size_t>(index)], 2) + " s", cell.reduced(8).removeFromTop(16), juce::Justification::topLeft);
        g.setColour(juce::Colours::white.withAlpha(.12f));
        g.drawRect(cell);
        stills[index].deleteFile();
    }
    const auto file = folder.getChildFile(name + "-sheet.png");
    writeImage(image, file);
    say("Sheet " + file.getFullPathName());
}

// The kind of file a project's video goes in, as its codec has it (ProRes
// in a .mov, as a transparent one always is), with the dot.
juce::String videoExtension(const juce::File& project) {
    int codec = 0;
    bool transparent = false;
    if (Recipe::isRecipe(project)) {
        const auto exporting = juce::JSON::parse(project.loadFileAsString()).getProperty("export", {});
        codec = static_cast<int>(exporting.getProperty("codec", 0));
        transparent = static_cast<bool>(exporting.getProperty("transparent", false));
    } else {
        juce::MemoryBlock bytes;
        std::unique_ptr<juce::XmlElement> xml;
        if (project.loadFileAsData(bytes)) { xml = juce::AudioProcessor::getXmlFromBinary(bytes.getData(), static_cast<int>(bytes.getSize())); }
        const auto* document = xml != nullptr ? xml->getChildByName("composition") : nullptr;
        const auto* exporting = document != nullptr ? document->getChildByName("export") : nullptr;
        codec = exporting != nullptr ? exporting->getIntAttribute("codec", 0) : 0;
        transparent = exporting != nullptr && exporting->getBoolAttribute("transparent");
    }
    if (transparent) { return ".mov"; }
    const auto known = codec >= 0 && codec < static_cast<int>(VideoEncodingConstants::videoCodecs.size());
    return "." + juce::String(VideoEncodingConstants::getVideoCodecInfo(static_cast<VideoCodec>(known ? codec : 0)).defaultFileExtension);
}

// A video of the project as Export makes it, rendered by the app.
juce::File renderVideo(const juce::ArgumentList& args, const juce::File& project, const juce::File& destination, const std::vector<double>& stills = {}) {
    say("Rendering " + project.getFileName() + (stills.empty() ? juce::String() : " (" + juce::String(static_cast<int>(stills.size())) + " stills)") + " with the app...");
    const auto start = juce::Time::getMillisecondCounterHiRes();
    juce::String said;
    const auto rendered = ScopeRender::video(project, destination, stills, &said);
    if (rendered.failed()) { juce::ConsoleApplication::fail(rendered.getErrorMessage()); }
    // The rate it rendered at, as the app said.
    for (const auto& line : juce::StringArray::fromLines(said)) {
        if (line.startsWith("osci-motion rendering")) { say(line.fromFirstOccurrenceOf(" at ", false, false).upToFirstOccurrenceOf(" to ", false, false).trim() + " in the app"); }
        if (line.startsWith("osci-motion: leaving out")) { std::cerr << line << std::endl; }
    }
    say("Video " + destination.getFullPathName() + " in " + juce::String((juce::Time::getMillisecondCounterHiRes() - start) / 1000.0, 1) + " s");
    return destination;
}

void video(const juce::ArgumentList& args) {
    const auto files = positional(args);
    if (files.size() != 1) { juce::ConsoleApplication::fail("video takes one project."); }
    const auto project = fileArgument(files[0]);
    if (!project.existsAsFile()) { juce::ConsoleApplication::fail("There is no project at " + project.getFullPathName() + "."); }
    const auto out = args.getValueForOption("--out");
    const auto folder = out.isNotEmpty() ? fileArgument(out).getParentDirectory() : project.getParentDirectory();
    if (!folder.isDirectory()) { juce::ConsoleApplication::fail("There is no folder at " + folder.getFullPathName() + "."); }
    renderVideo(args, project, out.isNotEmpty() ? fileArgument(out) : project.getSiblingFile(sceneName(project) + videoExtension(project)));
}

// A recipe made into a project file, to open in the app.
void make(const juce::ArgumentList& args) {
    const auto files = positional(args);
    if (files.size() != 1) { juce::ConsoleApplication::fail("make takes one recipe."); }
    const auto recipe = fileArgument(files[0]);
    if (!Recipe::isRecipe(recipe) || !recipe.existsAsFile()) { juce::ConsoleApplication::fail("There is no recipe (<scene>.recipe.json) at " + recipe.getFullPathName() + "."); }
    motion::Project project;
    const auto read = Recipe::read(recipe, project);
    if (read.failed()) { juce::ConsoleApplication::fail(recipe.getFileName() + ": " + read.getErrorMessage()); }
    const auto out = args.getValueForOption("--out");
    const auto destination = out.isNotEmpty() ? fileArgument(out) : recipe.getSiblingFile(sceneName(recipe) + ".osci-motion");
    if (!destination.hasFileExtension(".osci-motion")) { juce::ConsoleApplication::fail("A project is an .osci-motion file: name --out with .osci-motion."); }
    const auto written = motion::ProjectFile::write(project, destination);
    if (written.failed()) { juce::ConsoleApplication::fail(written.getErrorMessage()); }
    // "picture": a time, in seconds, whose frame the app draws as the
    // project's picture (see ProjectSummary).
    const auto picture = juce::JSON::parse(recipe.loadFileAsString()).getProperty("picture", {});
    if (!picture.isVoid()) {
        const std::vector<double> times {motion::Stretches::within(static_cast<double>(picture), motion::Stretches::lastFrame(project.duration, project.frameRate))};
        const juce::TemporaryFile video(videoExtension(destination)), still(".png");
        renderVideo(args, destination, video.getFile(), times);
        const auto at = motion::Stretches::upTo(times, project.frameRate, project.duration).exportTime(0, times[0]) + .5 / (project.frameRate > 0 ? project.frameRate : 60.0);
        const auto taken = ScopeRender::still(video.getFile(), at, still.getFile());
        if (taken.failed()) { juce::ConsoleApplication::fail(taken.getErrorMessage()); }
        const auto jpeg = motion::ProjectSummary::encode(juce::ImageFileFormat::loadFrom(still.getFile()));
        if (jpeg.isEmpty()) { juce::ConsoleApplication::fail("Couldn't make the picture from " + still.getFile().getFullPathName() + "."); }
        const auto pictured = motion::ProjectFile::write(project, destination, jpeg);
        if (pictured.failed()) { juce::ConsoleApplication::fail(pictured.getErrorMessage()); }
        say("Picture at " + timeText(times[0]));
    }
    say("Project " + destination.getFullPathName());
}

// The beam's channels, as an Output choice plays them: --output=xy, xyz,
// xyz-inverted or xyrgb (the default).
motion::OutputMode outputOf(const juce::ArgumentList& args) {
    const auto text = args.getValueForOption("--output");
    if (text.isEmpty() || text == "xyrgb") { return motion::OutputMode::xyrgb; }
    if (text == "xy") { return motion::OutputMode::xy; }
    if (text == "xyz") { return motion::OutputMode::xyz; }
    if (text == "xyz-inverted") { return motion::OutputMode::xyzInverted; }
    juce::ConsoleApplication::fail("--output must be xy, xyz, xyz-inverted or xyrgb.");
    return motion::OutputMode::xyrgb;
}

void render(const juce::ArgumentList& args) {
    const auto files = positional(args);
    if (files.size() != 1) { juce::ConsoleApplication::fail("render takes one project."); }
    const auto project = fileArgument(files[0]);
    auto composition = open(project, sampleRateOf(args));
    const auto previews = args.getValueForOption("--previews");
    const auto out = args.getValueForOption("--out");
    if (previews.isEmpty() && args.containsOption("--previews|--sheet|--frames|--at|--whole|--video")) { juce::ConsoleApplication::fail("Pictures go in a folder: name it with --previews=folder."); }
    if (out.isNotEmpty() && !fileArgument(out).hasFileExtension(".wav")) { juce::ConsoleApplication::fail("The signal is a WAV file: name --out with .wav."); }
    if (previews.isNotEmpty()) {
        // The Scope's picture, from a video the app renders: of only a short
        // stretch up to each frame (its persistence built as playing builds
        // it), or with --whole all of it, kept beside the pictures to watch or
        // take more from (--video). A picture is of a whole frame, so they
        // spread over the frames' starts: half a frame on from the last is
        // still within the video.
        const auto last = motion::Stretches::lastFrame(composition.duration(), composition.frameRate);
        const auto times = timesOf(args, last, last, composition.frameRate);
        const auto given = args.getValueForOption("--video");
        const auto whole = given.isNotEmpty() || args.containsOption("--whole");
        const auto folder = fileArgument(previews);
        if (!folder.createDirectory()) { juce::ConsoleApplication::fail("Couldn't make " + folder.getFullPathName() + "."); }
        const auto stretches = motion::Stretches::upTo(times, composition.frameRate, composition.duration());
        const auto halfFrame = .5 / (composition.frameRate > 0 ? composition.frameRate : 60.0);
        const juce::TemporaryFile stills(videoExtension(project));
        const auto source = given.isNotEmpty() ? fileArgument(given) : renderVideo(args, project, whole ? folder.getChildFile(sceneName(project) + videoExtension(project)) : stills.getFile(), whole ? std::vector<double> {} : times);
        writePreviews(source, times, [&](std::size_t index) { return whole ? times[index] + halfFrame : stretches.exportTime(index, times[index]) + halfFrame; }, folder, sceneName(project), args.containsOption("--sheet"));
        if (out.isEmpty()) { return; }
    }
    // A long one's are removed as it is drawn.
    const auto* lines = composition.prepared->hiddenLines.get();
    if (lines == nullptr || !motion::hidden::Baker::Ahead::inStretches(*lines)) { composition.bakeAll(); }
    say("Prepared in " + juce::String(composition.prepareMilliseconds, 1) + " ms, hidden lines in " + juce::String(composition.bakeMilliseconds, 1) + " ms");
    const auto destination = out.isNotEmpty() ? fileArgument(out) : project.getSiblingFile(sceneName(project) + ".wav");
    const std::atomic<bool> cancel {false};
    const auto start = juce::Time::getMillisecondCounterHiRes();
    const auto written = motion::SignalExporter::write(*composition.prepared, destination, composition.sampleRate, cancel, nullptr, nullptr, nullptr, outputOf(args));
    if (written.failed()) { juce::ConsoleApplication::fail(written.getErrorMessage()); }
    say("Signal " + destination.getFullPathName() + " (" + timeText(composition.duration()) + " in " + juce::String((juce::Time::getMillisecondCounterHiRes() - start) / 1000, 2) + " s)");
}

void stats(const juce::ArgumentList& args) {
    const auto files = positional(args);
    if (files.size() != 1) { juce::ConsoleApplication::fail("stats takes one project."); }
    auto composition = open(fileArgument(files[0]), sampleRateOf(args));
    const auto times = timesOf(args, composition);
    composition.bakeAt(times);
    const auto frames = statsAt(composition, times);
    if (args.containsOption("--json")) {
        juce::Array<juce::var> list;
        for (const auto& frame : frames) { list.add(toVar(frame, true)); }
        say(juce::JSON::toString(juce::var(list), true));
        return;
    }
    say("Prepared in " + juce::String(composition.prepareMilliseconds, 1) + " ms, hidden lines in " + juce::String(composition.bakeMilliseconds, 1) + " ms");
    say("time        ms   samples   drawn  travel  bright   lit  fingerprint");
    for (const auto& frame : frames) {
        say(juce::String(frame.time, 3).paddedLeft(' ', 7) + juce::String(frame.milliseconds, 2).paddedLeft(' ', 8) + juce::String(frame.samples).paddedLeft(' ', 10)
            + juce::String(frame.drawn, 2).paddedLeft(' ', 8) + juce::String(frame.travelled, 2).paddedLeft(' ', 8) + juce::String(frame.brightness, 3).paddedLeft(' ', 8)
            + juce::String(frame.litShare, 2).paddedLeft(' ', 6) + "  " + frame.fingerprint);
    }
}

// What a frame is made of once its hidden lines are removed: each clip's
// drawing and what each mirror shows, with how long and in how many pieces.
// Where each clip's corners land on screen, to compare with where another
// program puts them.
void points(const juce::ArgumentList& args) {
    const auto files = positional(args);
    if (files.size() != 1) { juce::ConsoleApplication::fail("points takes one project."); }
    const auto file = fileArgument(files[0]);
    if (!file.existsAsFile()) { juce::ConsoleApplication::fail("There is no project at " + file.getFullPathName() + "."); }
    motion::ProjectFile read;
    const auto opened = motion::cli::Recipe::isRecipe(file) ? motion::cli::Recipe::read(file, read.project) : motion::ProjectFile::read(file, read);
    if (opened.failed()) { juce::ConsoleApplication::fail(opened.getErrorMessage()); }
    Composition composition;
    const auto prepared = Composition::prepare(read.project, sampleRateOf(args), composition);
    if (prepared.failed()) { juce::ConsoleApplication::fail(prepared.getErrorMessage()); }
    std::map<motion::Id, juce::String> names;
    for (const auto& track : read.project.tracks) {
        for (const auto& clip : track.clips) { names[clip.id] = juce::String(track.name); }
    }
    auto* all = new juce::DynamicObject();
    const juce::var result(all);
    for (const auto time : timesOf(args, composition)) {
        auto* shown = new juce::DynamicObject();
        const auto* camera = composition.prepared->activeCamera(time);
        const auto frame = camera != nullptr ? camera->frame(time) : std::optional(motion::PreparedCamera::fixedFrame());
        for (const auto& clip : composition.prepared->clips) {
            if (!frame.has_value() || !clip.active(time) || !clip.visible(time) || clip.source == nullptr) { continue; }
            const auto* drawing = clip.source->drawingAt(clip.source->frameIndex(clip.sourceTime(time)));
            if (drawing == nullptr) { continue; }
            juce::Array<juce::var> corners;
            const auto add = [&](const osci::Point& point) {
                const auto eye = composition.prepared->eyePoint(clip.processPoint(point, time), time);
                if (eye.has_value() && eye->z > 0) { corners.add(juce::Array<juce::var> {eye->x / eye->z * frame->focalLength, eye->y / eye->z * frame->focalLength}); }
            };
            for (const auto& vertex : drawing->faces().vertices) { add(vertex); }
            for (std::size_t index = 0; drawing->faces().empty() && index < drawing->shapeCount(); ++index) { add(drawing->shape(index)->nextVector(0)); }
            shown->setProperty(names[clip.editorId()], corners);
        }
        all->setProperty(juce::Identifier(juce::String(time, 6)), juce::var(shown));
    }
    say(juce::JSON::toString(result, true, 6));
}

void frame(const juce::ArgumentList& args) {
    const auto files = positional(args);
    if (files.size() != 1) { juce::ConsoleApplication::fail("frame takes one project."); }
    auto composition = open(fileArgument(files[0]), sampleRateOf(args));
    const auto times = timesOf(args, composition);
    composition.bakeAt(times);
    const auto* bake = composition.prepared->hiddenLines.get();
    for (const auto time : times) {
        say("At " + timeText(time) + ":");
        const auto* baked = bake != nullptr ? bake->at(time) : nullptr;
        if (baked == nullptr) { say("  nothing baked"); continue; }
        const auto list = [](const juce::String& kind, const std::vector<motion::hidden::Frame::Entry>& entries) {
            for (const auto& entry : entries) {
                if (entry.drawing == nullptr) { say("  " + kind + " " + juce::String(static_cast<int>(entry.clip)) + ": hidden"); continue; }
                // Pieces: runs of shapes each starting where the last ended.
                int pieces = 0;
                osci::Point end;
                for (std::size_t index = 0; index < entry.drawing->shapeCount(); ++index) {
                    auto* shape = entry.drawing->shape(index);
                    const auto start = shape->nextVector(0);
                    if (index == 0 || std::abs(start.x - end.x) > 1.0e-5f || std::abs(start.y - end.y) > 1.0e-5f || std::abs(start.z - end.z) > 1.0e-5f) { ++pieces; }
                    end = shape->nextVector(1);
                }
                say("  " + kind + " " + juce::String(static_cast<int>(entry.clip)) + ": " + juce::String(static_cast<int>(entry.drawing->shapeCount())) + " shapes in " + juce::String(pieces)
                    + " pieces, length " + juce::String(entry.drawing->length(), 3) + ", weighted " + juce::String(entry.drawing->beamLength(), 3) + ", shown " + juce::String(entry.shown, 3));
            }
        };
        list("drawing", baked->drawings);
        list("reflection", baked->reflections);
        list("hatching", baked->hatching);
        // How the beam shares the cycle: each drawing's samples, beside the
        // samples its strokes need whole and the fewest it can make do with.
        motion::BeamRenderer beam;
        beam.planCycle(*composition.prepared, time, composition.sampleRate);
        const auto cycle = composition.sampleRate / composition.prepared->beamRate;
        std::int64_t drawn = 0, moving = 0;
        say("  beam (" + juce::String(cycle, 0) + " samples a cycle" + (beam.plannedSimplified() ? ", simplified to fit" : "") + "):");
        for (const auto& segment : beam.plannedSegments()) {
            if (segment.kind != motion::BeamRenderer::Kind::draw) { moving += segment.count; continue; }
            drawn += segment.count;
            const auto* drawing = segment.drawing;
            const auto clip = segment.clip != nullptr ? static_cast<int>(segment.clip - composition.prepared->clips.data()) : -1;
            const auto kind = drawing != nullptr && std::any_of(baked->reflections.begin(), baked->reflections.end(), [&](const auto& entry) { return entry.drawing.get() == drawing; }) ? "reflection" : "drawing";
            say("    " + juce::String(kind) + " " + juce::String(clip) + ": " + juce::String(segment.count) + " samples (whole " + juce::String(drawing != nullptr ? drawing->minimumTraversalSamples() : 0)
                + ", coarse " + juce::String(drawing != nullptr ? drawing->coarseTraversalSamples() : 0) + ")");
        }
        say("    drawing " + juce::String(drawn) + ", moving " + juce::String(moving));
    }
}

void diff(const juce::ArgumentList& args) {
    const auto files = positional(args);
    if (files.size() != 2) { juce::ConsoleApplication::fail("diff takes two signals (.wav) or two projects."); }
    const auto one = fileArgument(files[0]), other = fileArgument(files[1]);
    const auto toleranceText = args.getValueForOption("--tolerance");
    const auto tolerance = toleranceText.isEmpty() ? 1.0e-4 : toleranceText.getDoubleValue();
    if (one.hasFileExtension("wav") && other.hasFileExtension("wav")) {
        SignalDiff result;
        const auto compared = SignalDiff::compare(one, other, tolerance, result);
        if (compared.failed()) { juce::ConsoleApplication::fail(compared.getErrorMessage()); }
        const auto names = juce::StringArray {"x", "y", "r", "g", "b"};
        const auto channel = result.largestChannel < names.size() ? names[result.largestChannel] : juce::String(result.largestChannel);
        say("Largest difference " + juce::String(result.largest, 6) + " (" + channel + " at " + timeText(result.largestAt) + "), rms " + juce::String(result.rms, 6));
        if (result.firstAt < 0) {
            say("Same within " + juce::String(tolerance));
            return;
        }
        juce::ConsoleApplication::fail("They differ by more than " + juce::String(tolerance) + " from " + timeText(result.firstAt) + ".");
    }
    // Two projects: each frame drawn from both, side by side.
    const auto rate = sampleRateOf(args);
    auto first = open(one, rate), second = open(other, rate);
    const auto last = std::min(motion::Stretches::lastFrame(first.duration(), first.frameRate), motion::Stretches::lastFrame(second.duration(), second.frameRate));
    const auto times = timesOf(args, std::min(first.duration(), second.duration()), last, first.frameRate);
    first.bakeAt(times);
    second.bakeAt(times);
    int differing = 0;
    for (const auto time : times) {
        const auto a = BeamFrame::at(first, time).stats(), b = BeamFrame::at(second, time).stats();
        const auto change = changeBetween(a, b);
        say(juce::String(a.time, 3).paddedLeft(' ', 7) + "  " + (change.isEmpty() ? juce::String("same") : change));
        differing += change.isEmpty() ? 0 : 1;
    }
    if (differing > 0) { juce::ConsoleApplication::fail(juce::String(differing) + (differing == 1 ? " frame differs." : " frames differ.")); }
}

// Every project and recipe under a folder against the stats kept beside it
// (<name>.stats.json): what changed, frame by frame. --update keeps the new
// stats instead.
void check(const juce::ArgumentList& args) {
    const auto folders = positional(args);
    if (folders.size() != 1) { juce::ConsoleApplication::fail("check takes one folder of projects."); }
    const auto folder = fileArgument(folders[0]);
    if (!folder.isDirectory()) { juce::ConsoleApplication::fail("There is no folder at " + folder.getFullPathName() + "."); }
    const auto rate = sampleRateOf(args);
    const auto update = args.containsOption("--update");
    int changed = 0, added = 0, failed = 0, same = 0;
    for (const auto& entry : juce::RangedDirectoryIterator(folder, true, "*.osci-motion;*.recipe.json")) {
        const auto project = entry.getFile();
        const auto kept = project.withFileExtension("stats.json");
        const auto name = project.getRelativePathFrom(folder);
        Composition composition;
        const auto opened = Composition::open(project, rate, composition);
        if (opened.failed()) {
            say("FAILED   " + name + ": " + opened.getErrorMessage());
            ++failed;
            continue;
        }
        const auto before = juce::JSON::parse(kept);
        const auto* beforeFrames = before["frames"].getArray();
        // The frames kept before, unless others are asked for.
        std::vector<double> times;
        if (beforeFrames != nullptr && !args.containsOption("--frames") && !args.containsOption("--at")) {
            for (const auto& frame : *beforeFrames) { times.push_back(frame["time"]); }
        } else {
            times = timesOf(args, composition);
        }
        composition.bakeAt(times);
        const auto frames = statsAt(composition, times);
        juce::StringArray changes;
        if (beforeFrames != nullptr) {
            for (std::size_t index = 0; index < frames.size() && index < static_cast<std::size_t>(beforeFrames->size()); ++index) {
                const auto change = changeBetween(statsFrom((*beforeFrames)[static_cast<int>(index)]), frames[index]);
                if (change.isNotEmpty()) { changes.add("  at " + timeText(frames[index].time) + ": " + change); }
            }
        }
        if (beforeFrames == nullptr || update) {
            juce::Array<juce::var> list;
            for (const auto& frame : frames) { list.add(toVar(frame, false)); }
            auto object = std::make_unique<juce::DynamicObject>();
            object->setProperty("rate", composition.sampleRate);
            object->setProperty("frames", list);
            if (!kept.replaceWithText(juce::JSON::toString(juce::var(object.release()), false), false, false, "\n")) { juce::ConsoleApplication::fail("Couldn't write " + kept.getFullPathName() + "."); }
        }
        if (beforeFrames == nullptr) {
            say("NEW      " + name);
            ++added;
        } else if (changes.isEmpty()) {
            ++same;
        } else {
            say((update ? "UPDATED  " : "CHANGED  ") + name);
            for (const auto& line : changes) { say(line); }
            ++changed;
        }
    }
    if (same + changed + added + failed == 0) { juce::ConsoleApplication::fail("There are no projects or recipes in " + folder.getFullPathName() + "."); }
    say(juce::String(same) + " same, " + juce::String(changed) + (update ? " updated, " : " changed, ") + juce::String(added) + " new, " + juce::String(failed) + " failed");
    if (failed > 0 || (changed > 0 && !update)) { juce::ConsoleApplication::fail({}); }
}

// What a recipe can use, or all that one thing in it has to set.
void properties(const juce::ArgumentList& args) {
    const auto names = positional(args);
    if (names.isEmpty()) {
        std::cout << PropertyReference::list();
        return;
    }
    const auto found = PropertyReference::of(names[0]);
    if (found.isEmpty()) { juce::ConsoleApplication::fail("Nothing is called \"" + names[0] + "\". \"osci-motion properties\" lists what there is."); }
    std::cout << found;
}

bool isNamed(const juce::ConsoleApplication::Command& command, const juce::String& name) { return juce::StringArray::fromTokens(command.commandOption, "|", {}).contains(name); }

// Every command, or all about the one named.
void help(const juce::ConsoleApplication& app, const juce::String& name, const juce::ArgumentList& args) {
    for (const auto& command : app.getCommands()) {
        if (name.isNotEmpty() && !name.startsWith("-") && name != "help" && isNamed(command, name)) {
            app.printCommandDetails(args, command);
            return;
        }
    }
    say("osci-motion makes and draws projects from the terminal, as Export draws them. Without a command, it opens the app.\n"
        "Times are in seconds. --rate=Hz sets the sample rate (the project's own unless given).\n");
    app.printCommandList(args);
}
}

namespace motion::cli {
bool isCommand(const juce::ArgumentList& arguments) {
    return arguments.size() > 0 && meansCommand(arguments[0].text.toStdString());
}

int run(const juce::ArgumentList& arguments) {
    // For the videos of the projects opened here.
    motion::VideoSourcePreparer::usualDecoder() = appFFmpeg();
    const juce::ScopedJuceInitialiser_GUI initialiser;
    juce::ConsoleApplication app;
    // "help render" and "render --help" say all there is about one command.
    app.addCommand({"help|--help|-h", "help [command]", "Lists the commands, or says more about one.", {}, [&app](const juce::ArgumentList& args) { help(app, args.size() > 1 ? args[1].text : juce::String(), args); }});
    app.addCommand({"--version", "--version", "Prints the version.", {}, [](const juce::ArgumentList&) { say("osci-motion " + juce::String(ProjectInfo::versionString)); }});
    app.addCommand({"make", "make <scene.recipe.json> [--out=scene.osci-motion]",
        "Makes a project from a recipe: objects from generators or files, their properties and keys, a camera.",
        "A recipe is a project written as text. Every command takes one wherever it takes a project.\n"
        "How to write one: https://osci-render.com/motion/recipes", make});
    app.addCommand({"properties", "properties [name]",
        "What a recipe can use: every object, effect and light preset, or all that one of them has to set.", {}, properties});
    app.addCommand({"render", "render <project> [--out=signal.wav] [--output=xy|xyz|xyz-inverted|xyrgb] [--previews=folder [--sheet] [--frames=N | --at=t1,t2] [--whole | --video=file.mp4]] [--rate=Hz]",
        "Writes the beam's signal (XYRGB unless --output; beside the project unless --out), and pictures of frames as the Preview shows them.",
        "With --previews and no --out, writes only the pictures, rendered by the app: a short stretch up to each frame, in seconds,\n"
        "or with --whole a video of all of it, kept in that folder (--video takes them from one rendered before). --sheet puts them on one image.", render});
    app.addCommand({"video", "video <project> [--out=file.mp4|.mov, as its codec has it]",
        "Renders the project to video with the app, as Export does.", {}, video});
    app.addCommand({"stats", "stats <project> [--frames=N | --at=t1,t2] [--json] [--rate=Hz]",
        "Each frame's beam in numbers: drawn and travelled length, brightness, a fingerprint of its samples.", {}, stats});
    app.addCommand({"diff", "diff <a.wav> <b.wav> [--tolerance=1e-4] | diff <a> <b> [--frames=N | --at=t1,t2] [--rate=Hz]",
        "Compares two signals sample by sample, or two projects frame by frame.", {}, diff});
    app.addCommand({"frame", "frame <project> [--frames=N | --at=t1,t2] [--rate=Hz]",
        "What a baked frame is made of: each clip's drawing and what each mirror shows, with length and pieces.", {}, frame});
    app.addCommand({"points", "points <project> [--frames=N | --at=t1,t2] [--rate=Hz]",
        "Where the corners of each clip's shapes are on screen (-1 to 1 across the picture), as JSON.", {}, points});
    app.addCommand({"check", "check <folder> [--update] [--frames=N | --at=t1,t2] [--rate=Hz]",
        "Draws every project and recipe under a folder and compares each with the stats kept beside it.", {}, check});
    const auto named = arguments[0].text;
    const auto& commands = app.getCommands();
    if (std::none_of(commands.begin(), commands.end(), [&named](const auto& command) { return isNamed(command, named); })) {
        std::cerr << "There is no command \"" << named << "\". \"osci-motion help\" lists them." << std::endl;
        return 1;
    }
    if (arguments.containsOption("--help|-h")) {
        help(app, named, arguments);
        return 0;
    }
    // An option it doesn't have would be passed over without a word.
    for (const auto& command : commands) {
        if (!isNamed(command, named)) { continue; }
        for (int index = 1; index < arguments.size(); ++index) {
            const auto option = arguments[index].text.upToFirstOccurrenceOf("=", false, false);
            if (!option.startsWith("--")) { continue; }
            const auto known = juce::StringArray::fromTokens(command.argumentDescription, " []|=", {});
            if (!known.contains(option)) {
                std::cerr << named << " has no " << option << ". \"osci-motion help " << named << "\" lists what it has." << std::endl;
                return 1;
            }
        }
    }
    return app.findAndRunCommand(arguments, true);
}
}
