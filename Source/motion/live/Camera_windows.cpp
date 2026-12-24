#include "CameraThread.h"

#if JUCE_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// Defines Media Foundation's ids here, which leaves nothing of it to link.
#include <initguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <wrl/implements.h>

namespace motion::camera {
namespace {
using Microsoft::WRL::ComPtr;

// Media Foundation, looked for when first needed: Windows N doesn't have it,
// and osci-motion must still open there. Never let go once started.
class MediaFoundation {
public:
    static const MediaFoundation& get() {
        // Never destroyed: a camera's thread may still use it on quitting.
        static const auto& own = *new MediaFoundation;
        return own;
    }
    bool working() const { return started; }

    decltype(&::MFCreateAttributes) createAttributes = nullptr;
    decltype(&::MFCreateMediaType) createMediaType = nullptr;
    decltype(&::MFEnumDeviceSources) enumerate = nullptr;
    decltype(&::MFCreateSourceReaderFromMediaSource) createReader = nullptr;

private:
    MediaFoundation() {
        decltype(&::MFStartup) start = nullptr;
        const auto found = load(L"mfplat.dll", {{"MFStartup", &start}, {"MFCreateAttributes", &createAttributes}, {"MFCreateMediaType", &createMediaType}})
            && load(L"mf.dll", {{"MFEnumDeviceSources", &enumerate}}) && load(L"mfreadwrite.dll", {{"MFCreateSourceReaderFromMediaSource", &createReader}});
        started = found && SUCCEEDED(start(MF_VERSION, MFSTARTUP_LITE));
    }
    static bool load(const wchar_t* name, std::initializer_list<std::pair<const char*, void*>> functions) {
        // Windows' own only, never one left beside the app.
        const auto library = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (library == nullptr) { return false; }
        for (const auto& [function, into] : functions) {
            const auto address = GetProcAddress(library, function);
            if (address == nullptr) { return false; }
            std::memcpy(into, &address, sizeof(address));
        }
        return true;
    }
    bool started = false;
};

// COM, for as long as a camera's thread uses it.
struct ComThread {
    ComThread() : ready(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~ComThread() { if (ready) { CoUninitialize(); } }
    ComThread(const ComThread&) = delete;
    ComThread& operator=(const ComThread&) = delete;
    const bool ready;
};

State stateFor(HRESULT result) {
    const auto any = [result](std::initializer_list<HRESULT> of) { return std::find(of.begin(), of.end(), result) != of.end(); };
    // Windows' privacy settings, or a security app.
    if (result == E_ACCESSDENIED) { return State::refused; }
    // The third is what Windows' own Camera app gets when another has it.
    if (any({MF_E_VIDEO_RECORDING_DEVICE_PREEMPTED, HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION), MF_E_HW_MFT_FAILED_START_STREAMING, HRESULT_FROM_WIN32(ERROR_BUSY)})) { return State::busy; }
    if (any({MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED, HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)})) { return State::unplugged; }
    return State::failed;
}

struct Found {
    Device device;
    ComPtr<IMFActivate> activate;
};

juce::String text(IMFAttributes* attributes, REFGUID key) {
    wchar_t* value = nullptr;
    UINT32 length = 0;
    if (FAILED(attributes->GetAllocatedString(key, &value, &length))) { return {}; }
    const juce::String result(value, length);
    CoTaskMemFree(value);
    return result;
}

std::vector<Found> find() {
    std::vector<Found> result;
    const auto& media = MediaFoundation::get();
    ComPtr<IMFAttributes> wanted;
    if (!media.working() || FAILED(media.createAttributes(&wanted, 1))) { return result; }
    wanted->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** list = nullptr;
    UINT32 count = 0;
    if (FAILED(media.enumerate(wanted.Get(), &list, &count))) { return result; }
    for (UINT32 index = 0; index < count; ++index) {
        ComPtr<IMFActivate> each;
        each.Attach(list[index]);
        Device device {text(each.Get(), MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME), text(each.Get(), MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK)};
        if (device.id.isNotEmpty()) { result.push_back({std::move(device), std::move(each)}); }
    }
    CoTaskMemFree(list);
    return result;
}

bool plugged(const juce::String& id) {
    const auto all = find();
    return std::any_of(all.begin(), all.end(), [&](const auto& found) { return found.device.id == id; });
}

// The frames a camera hands over, on whatever thread it likes, left for the
// camera's own thread to take.
class Arrivals final : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMFSourceReaderCallback> {
public:
    struct Arrival {
        HRESULT result = S_OK;
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
    };
    explicit Arrivals(std::shared_ptr<Reading> whose) : reading(std::move(whose)) {}

    STDMETHODIMP OnReadSample(HRESULT result, DWORD, DWORD flags, LONGLONG, IMFSample* sample) override {
        {
            const juce::SpinLock::ScopedLockType lock(holding);
            latest = Arrival {result, flags, sample};
        }
        reading->wake.signal();
        return S_OK;
    }
    STDMETHODIMP OnFlush(DWORD) override { return S_OK; }
    STDMETHODIMP OnEvent(DWORD, IMFMediaEvent*) override { return S_OK; }

    std::optional<Arrival> take() {
        const juce::SpinLock::ScopedLockType lock(holding);
        return std::exchange(latest, std::nullopt);
    }

private:
    const std::shared_ptr<Reading> reading;
    juce::SpinLock holding;
    std::optional<Arrival> latest;
};

// How the pictures lie in memory. A pitch below zero is a picture stored
// bottom row first.
struct Layout {
    int width = 0, height = 0;
    LONG pitch = 0;
};

std::optional<Layout> layoutOf(IMFMediaType* type) {
    UINT32 width = 0, height = 0, pitch = 0;
    if (FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height)) || width == 0 || height == 0) { return std::nullopt; }
    Layout result {static_cast<int>(width), static_cast<int>(height), 0};
    // Windows' pictures are bottom first unless they say otherwise.
    result.pitch = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &pitch)) && pitch != 0 ? static_cast<LONG>(pitch) : -static_cast<LONG>(width * 4);
    return result;
}

// The picture as Camera.h has it, from its top row: turned the right way up
// in `turned` if it needs it.
Picture upright(const BYTE* top, const Layout& layout, std::vector<std::uint8_t>& turned) {
    if (layout.pitch > 0) { return {top, layout.width, layout.height, static_cast<std::size_t>(layout.pitch)}; }
    const auto stride = static_cast<std::size_t>(layout.width) * 4;
    turned.resize(stride * static_cast<std::size_t>(layout.height));
    for (int y = 0; y < layout.height; ++y) { std::memcpy(turned.data() + static_cast<std::size_t>(y) * stride, top + static_cast<std::ptrdiff_t>(y) * layout.pitch, stride); }
    return {turned.data(), layout.width, layout.height, stride};
}

template <typename Use>
void withPicture(IMFMediaBuffer* buffer, Layout layout, std::vector<std::uint8_t>& turned, Use&& use) {
    const auto least = static_cast<LONG>(layout.width) * 4;
    ComPtr<IMF2DBuffer> flat;
    BYTE* start = nullptr;
    // It knows its own pitch, whatever its type said.
    if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&flat))) && SUCCEEDED(flat->Lock2D(&start, &layout.pitch))) {
        if (std::abs(layout.pitch) >= least) { use(upright(start, layout, turned)); }
        flat->Unlock2D();
        return;
    }
    DWORD size = 0;
    if (FAILED(buffer->Lock(&start, nullptr, &size))) { return; }
    const auto pitch = static_cast<std::size_t>(std::abs(layout.pitch));
    const auto rows = static_cast<std::size_t>(layout.height);
    if (std::abs(layout.pitch) >= least && size >= pitch * rows) { use(upright(layout.pitch > 0 ? start : start + pitch * (rows - 1), layout, turned)); }
    buffer->Unlock();
}

constexpr auto video = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

// The kind of picture to ask the camera for. Media Foundation reads any of
// these; where two are as large and as smooth, the earlier is less work.
ComPtr<IMFMediaType> choose(IMFSourceReader* reader) {
    const GUID readable[] {MFVideoFormat_RGB32, MFVideoFormat_NV12, MFVideoFormat_YUY2, MFVideoFormat_UYVY, MFVideoFormat_I420, MFVideoFormat_IYUV, MFVideoFormat_YV12, MFVideoFormat_RGB24, MFVideoFormat_MJPG};
    ComPtr<IMFMediaType> best;
    Shape shape;
    auto bestWork = std::size(readable);
    for (DWORD index = 0;; ++index) {
        ComPtr<IMFMediaType> type;
        if (FAILED(reader->GetNativeMediaType(video, index, &type))) { return best; }
        GUID format {};
        UINT32 width = 0, height = 0, frames = 0, seconds = 0;
        if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &format)) || FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height))) { continue; }
        const auto work = static_cast<std::size_t>(std::find(std::begin(readable), std::end(readable), format) - std::begin(readable));
        if (work == std::size(readable) || width == 0 || height == 0) { continue; }
        Shape each {static_cast<int>(width), static_cast<int>(height), 0};
        if (SUCCEEDED(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &frames, &seconds)) && seconds > 0) { each.rate = static_cast<double>(frames) / seconds; }
        if (best == nullptr || each.betterThan(shape) || (!shape.betterThan(each) && work < bestWork)) {
            best = type;
            shape = each;
            bestWork = work;
        }
    }
}

// Sets the reader up to hand over pictures as Camera.h has them.
HRESULT ask(IMFSourceReader* reader) {
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    auto result = reader->SetStreamSelection(video, TRUE);
    if (FAILED(result)) { return result; }
    const auto native = choose(reader);
    if (native == nullptr) { return MF_E_INVALIDMEDIATYPE; }
    ComPtr<IMFSourceReaderEx> camera;
    DWORD changed = 0;
    result = reader->QueryInterface(IID_PPV_ARGS(&camera));
    if (SUCCEEDED(result)) { result = camera->SetNativeMediaType(video, native.Get(), &changed); }
    if (FAILED(result)) { return result; }
    ComPtr<IMFMediaType> wanted;
    result = MediaFoundation::get().createMediaType(&wanted);
    if (FAILED(result)) { return result; }
    wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    return reader->SetCurrentMediaType(video, nullptr, wanted.Get());
}

HRESULT readFrames(IMFMediaSource* source, const std::shared_ptr<Reading>& reading) {
    const auto& media = MediaFoundation::get();
    const auto arrivals = Microsoft::WRL::Make<Arrivals>(reading);
    ComPtr<IMFAttributes> how;
    ComPtr<IMFSourceReader> reader;
    auto result = media.createAttributes(&how, 3);
    if (FAILED(result)) { return result; }
    // Handed over as they come: waiting for one could wait for ever.
    how->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, arrivals.Get());
    how->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
    how->SetUINT32(MF_LOW_LATENCY, TRUE);
    result = media.createReader(source, how.Get(), &reader);
    if (SUCCEEDED(result)) { result = ask(reader.Get()); }
    if (SUCCEEDED(result)) { result = reader->ReadSample(video, 0, nullptr, nullptr, nullptr, nullptr); }
    if (FAILED(result)) { return result; }

    std::optional<Layout> layout;
    std::vector<std::uint8_t> turned;
    while (!reading->gone()) {
        const auto woken = reading->wake.wait(2000);
        const auto arrival = arrivals->take();
        if (!arrival.has_value()) {
            // Not every camera says so when it is pulled out.
            if (!woken && !plugged(reading->id)) { return MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED; }
            continue;
        }
        if (FAILED(arrival->result)) { return arrival->result; }
        if ((arrival->flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM)) != 0) { return E_FAIL; }
        if (!layout.has_value() || (arrival->flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) != 0) {
            ComPtr<IMFMediaType> type;
            result = reader->GetCurrentMediaType(video, &type);
            if (FAILED(result)) { return result; }
            layout = layoutOf(type.Get());
        }
        // The next is on its way while this one is taken in.
        result = reader->ReadSample(video, 0, nullptr, nullptr, nullptr, nullptr);
        ComPtr<IMFMediaBuffer> buffer;
        if (layout.has_value() && arrival->sample != nullptr && SUCCEEDED(arrival->sample->ConvertToContiguousBuffer(&buffer))) {
            withPicture(buffer.Get(), *layout, turned, [&](const Picture& picture) { reading->deliver(picture); });
        }
        if (FAILED(result)) { return result; }
    }
    return S_OK;
}

void read(const std::shared_ptr<Reading>& reading) {
    const ComThread com;
    auto ended = State::unplugged;
    auto all = find();
    const auto found = std::find_if(all.begin(), all.end(), [&](const auto& each) { return each.device.id == reading->id; });
    if (found != all.end()) {
        ComPtr<IMFMediaSource> source;
        auto result = found->activate->ActivateObject(IID_PPV_ARGS(&source));
        if (SUCCEEDED(result)) { result = readFrames(source.Get(), reading); }
        if (source != nullptr) { source->Shutdown(); }
        found->activate->ShutdownObject();
        ended = stateFor(result);
        if (ended == State::failed && !reading->gone()) {
            // A camera pulled out can fail in other ways before it is gone.
            reading->wake.wait(200);
            if (!plugged(reading->id)) { ended = State::unplugged; }
        }
    }
    // Once it is closed: this may be tried again as soon as it is seen.
    reading->become(ended);
}

class WindowsSystem final : public System {
public:
    bool available() const override { return MediaFoundation::get().working(); }
    std::vector<Device> devices() override {
        std::vector<Device> result;
        for (auto& found : find()) { result.push_back(std::move(found.device)); }
        return result;
    }
    std::unique_ptr<Stream> open(const juce::String& id, Receive receive) override { return streams.open(id, std::move(receive), read); }
    void showPermissionSettings() override { juce::Process::openDocument("ms-settings:privacy-webcam", {}); }

private:
    ThreadStreams streams;
};
}

System& System::native() {
    static WindowsSystem system;
    return system;
}
}
#endif
