#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmreg.h>
#include <objbase.h>
#include <propidl.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <thread>
#include <utility>

// What one app plays, with whatever it started, or all but one's: Windows can
// tell from build 20348. Only Windows and the standard library, so that it can
// be tried without the rest of osci-motion.
namespace motion::soundinput::apps {
template <typename Held>
class Com {
public:
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { if (held != nullptr) { held->Release(); } }
    Held* get() const { return held; }
    Held* operator->() const { return held; }
    Held** out() { return &held; }
    void** any() { return reinterpret_cast<void**>(&held); }

private:
    Held* held = nullptr;
};

// COM, for as long as this is held. A thread that has it already, in whichever
// way, goes on with that.
class ComHeld {
public:
    explicit ComHeld(DWORD way) : began(CoInitializeEx(nullptr, way)) {}
    ComHeld(const ComHeld&) = delete;
    ComHeld& operator=(const ComHeld&) = delete;
    ~ComHeld() { if (SUCCEEDED(began)) { CoUninitialize(); } }

private:
    const HRESULT began;
};

class HandleHeld {
public:
    explicit HandleHeld(HANDLE handle) : held(handle) {}
    HandleHeld(const HandleHeld&) = delete;
    HandleHeld& operator=(const HandleHeld&) = delete;
    ~HandleHeld() { if (held != nullptr) { CloseHandle(held); } }
    HANDLE get() const { return held; }

private:
    const HANDLE held;
};

// Windows' own, by its ids: headers from before build 20348 lack some, and not
// all compilers can look the ids up.
namespace loopback {
inline constexpr GUID unknownId {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
inline constexpr GUID agileId {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
inline constexpr GUID handlerId {0x41d949ab, 0x9862, 0x444a, {0x80, 0xf6, 0xc2, 0x61, 0x33, 0x4d, 0xa5, 0xeb}};
inline constexpr GUID clientId {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
inline constexpr GUID captureId {0xc8adbd64, 0xe71e, 0x48a0, {0xa4, 0xde, 0x18, 0x5c, 0x39, 0x5c, 0xd3, 0x17}};

// IActivateAudioInterfaceAsyncOperation and ...CompletionHandler.
struct Activation : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetActivateResult(HRESULT* result, IUnknown** given) = 0;
};
struct ActivationHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE ActivateCompleted(Activation* operation) = 0;
};
using Activate = HRESULT(WINAPI*)(LPCWSTR device, REFIID wanted, PROPVARIANT* how, ActivationHandler* handler, Activation** operation);

// AUDIOCLIENT_ACTIVATION_PARAMS, for a process's loopback.
struct Parameters {
    DWORD kind = 1;
    DWORD process = 0;
    // 0: only it and those it started. 1: all but them.
    DWORD mode = 0;
};
static_assert(sizeof(Parameters) == 12);

// Told on one of Windows' own threads that the answer is there. It can come
// after nobody waits for it any more: whoever lets go of this last ends it, and
// what was asked for is kept until then.
class Answer final : public ActivationHandler {
public:
    Answer(DWORD process, bool allBut) : done(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        parameters.process = process;
        parameters.mode = allBut ? 1 : 0;
        how.vt = VT_BLOB;
        how.blob.cbSize = sizeof(parameters);
        how.blob.pBlobData = reinterpret_cast<BYTE*>(&parameters);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID wanted, void** given) override {
        if (given == nullptr) { return E_POINTER; }
        *given = nullptr;
        // Agile, which has nothing of its own to call: any thread may call it.
        if (!IsEqualGUID(wanted, unknownId) && !IsEqualGUID(wanted, handlerId) && !IsEqualGUID(wanted, agileId)) { return E_NOINTERFACE; }
        *given = static_cast<ActivationHandler*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++holders; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --holders;
        if (left == 0) { delete this; }
        return left;
    }
    HRESULT STDMETHODCALLTYPE ActivateCompleted(Activation*) override {
        SetEvent(done.get());
        return S_OK;
    }

    const HandleHeld done;
    PROPVARIANT how {};

private:
    ~Answer() = default;

    Parameters parameters;
    std::atomic<ULONG> holders {1};
};

// Looked for when first needed: it isn't in every Windows osci-motion opens on.
inline Activate activator() {
    static const auto found = [] {
        const auto library = LoadLibraryExW(L"mmdevapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return library != nullptr ? reinterpret_cast<Activate>(reinterpret_cast<void*>(GetProcAddress(library, "ActivateAudioInterfaceAsync"))) : nullptr;
    }();
    return found;
}
}

// Listens from when it is made until it goes, on a thread of its own.
class LoopbackCapture final {
public:
    enum class Stage {
        starting,
        // Also while nothing plays, when nothing comes.
        running,
        // It couldn't begin.
        failed,
        // The app has closed, or Windows has ended it.
        ended
    };
    // So many samples of the left and of the right, on its own thread. Never
    // called once this has gone.
    using Receive = std::function<void(const float* const* sides, int frames)>;
    static constexpr int rate = 48000;

    LoopbackCapture(DWORD process, bool allBut, Receive receiver) : target(process), others(allBut), receive(std::move(receiver)), stop(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        if (stop.get() == nullptr) {
            now.store(Stage::failed);
            return;
        }
        listening = std::thread([this] { run(); });
    }
    LoopbackCapture(const LoopbackCapture&) = delete;
    LoopbackCapture& operator=(const LoopbackCapture&) = delete;
    ~LoopbackCapture() {
        if (!listening.joinable()) { return; }
        SetEvent(stop.get());
        listening.join();
    }
    Stage stage() const { return now.load(); }

private:
    void run() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        const ComHeld com(COINIT_MULTITHREADED);
        now.store(listen());
    }
    // Until it is stopped or there is no more to come: how it ended.
    Stage listen() {
        // Windows doesn't say when an app it listens to closes: it only goes
        // quiet. One that can't be watched is listened to all the same.
        const HandleHeld app(others ? nullptr : OpenProcess(SYNCHRONIZE, FALSE, target));
        if (!others && app.get() == nullptr && GetLastError() == ERROR_INVALID_PARAMETER) { return Stage::ended; }
        const HandleHeld ready(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        Com<IAudioClient> client;
        Com<IAudioCaptureClient> capture;
        if (ready.get() == nullptr || !activate(client)) { return Stage::failed; }
        // It has no format of its own to ask for, and takes no `cbSize`.
        WAVEFORMATEX format {};
        format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        format.nChannels = 2;
        format.nSamplesPerSec = rate;
        format.wBitsPerSample = 32;
        format.nBlockAlign = 8;
        format.nAvgBytesPerSec = rate * 8;
        // Loopback, by event, converted to that format, and well.
        constexpr DWORD flags = 0x00020000 | 0x00040000 | 0x80000000 | 0x08000000;
        // Room for 30 ms, in tenths of a microsecond.
        constexpr REFERENCE_TIME length = 300000;
        if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, length, 0, &format, nullptr)) || FAILED(client->GetService(loopback::captureId, capture.any()))
            || FAILED(client->SetEventHandle(ready.get())) || FAILED(client->Start())) { return Stage::failed; }
        now.store(Stage::running);
        const std::array<HANDLE, 3> waits {stop.get(), ready.get(), app.get()};
        const DWORD count = app.get() != nullptr ? 3 : 2;
        for (auto more = true; more;) {
            // Looked at twice a second besides: once it's ended, nothing sets
            // the event, but asking for samples says so.
            const auto which = WaitForMultipleObjects(count, waits.data(), FALSE, 500);
            more = (which == WAIT_OBJECT_0 + 1 || which == WAIT_TIMEOUT) && takeAll(*capture.get());
        }
        client->Stop();
        return Stage::ended;
    }
    bool activate(Com<IAudioClient>& client) {
        const auto ask = loopback::activator();
        if (ask == nullptr) { return false; }
        Com<loopback::Answer> answer;
        *answer.out() = new loopback::Answer(target, others);
        Com<loopback::Activation> operation;
        if (answer->done.get() == nullptr || FAILED(ask(L"VAD\\Process_Loopback", loopback::clientId, &answer->how, answer.get(), operation.out())) || operation.get() == nullptr) { return false; }
        const std::array<HANDLE, 2> waits {stop.get(), answer->done.get()};
        if (WaitForMultipleObjects(2, waits.data(), FALSE, 5000) != WAIT_OBJECT_0 + 1) { return false; }
        HRESULT result = E_FAIL;
        Com<IUnknown> given;
        return SUCCEEDED(operation->GetActivateResult(&result, given.out())) && SUCCEEDED(result) && given.get() != nullptr && SUCCEEDED(given->QueryInterface(loopback::clientId, client.any()));
    }
    // What has come in. False once no more will.
    bool takeAll(IAudioCaptureClient& from) {
        while (WaitForSingleObject(stop.get(), 0) != WAIT_OBJECT_0) {
            UINT32 frames = 0;
            if (FAILED(from.GetNextPacketSize(&frames))) { return false; }
            if (frames == 0) { return true; }
            BYTE* data = nullptr;
            DWORD flags = 0;
            const auto got = from.GetBuffer(&data, &frames, &flags, nullptr, nullptr);
            if (FAILED(got)) { return false; }
            // Nothing after all, and nothing to give back.
            if (got != S_OK) { return true; }
            take(data, frames, (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0);
            if (FAILED(from.ReleaseBuffer(frames))) { return false; }
        }
        return false;
    }
    void take(const BYTE* data, UINT32 frames, bool silent) {
        const auto* samples = reinterpret_cast<const float*>(data);
        const std::array<const float*, 2> sides {apart[0].data(), apart[1].data()};
        for (UINT32 from = 0; from < frames; from += most) {
            const auto count = std::min<UINT32>(most, frames - from);
            for (std::size_t side = 0; side < 2; ++side) {
                for (std::size_t frame = 0; frame < count; ++frame) { apart[side][frame] = silent || samples == nullptr ? 0.0f : samples[(from + frame) * 2 + side]; }
            }
            receive(sides.data(), static_cast<int>(count));
        }
    }

    static constexpr UINT32 most = 4096;
    const DWORD target;
    const bool others;
    const Receive receive;
    const HandleHeld stop;
    std::array<std::array<float, most>, 2> apart {};
    std::atomic<Stage> now {Stage::starting};
    std::thread listening;
};
}
