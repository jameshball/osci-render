#include "AppSound.h"

#if JUCE_WINDOWS && JUCE_MODULE_AVAILABLE_osci_audio_devices
#include "../../../modules/osci_audio_devices/third_party/miniaudio/miniaudio.h"
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <tlhelp32.h>
#include <map>

// Reads what the computer plays, less osci-motion's own or all but one app's,
// as Windows can from build 20348 (Windows 11 and Server 2022). The library's
// own code is built in osci_audio_devices.
namespace motion::soundinput::apps {
namespace {
template <typename Held>
class Com {
public:
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { if (held != nullptr) { held->Release(); } }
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
    ComHeld() = default;
    ComHeld(const ComHeld&) = delete;
    ComHeld& operator=(const ComHeld&) = delete;
    ~ComHeld() { if (SUCCEEDED(began)) { CoUninitialize(); } }

private:
    const HRESULT began = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
};

struct Process {
    DWORD id = 0, parent = 0;
    juce::String file;
};
std::map<DWORD, Process> processes() {
    std::map<DWORD, Process> result;
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) { return result; }
    PROCESSENTRY32W entry {};
    entry.dwSize = sizeof(entry);
    for (auto more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) { result[entry.th32ProcessID] = {entry.th32ProcessID, entry.th32ParentProcessID, juce::String(entry.szExeFile)}; }
    CloseHandle(snapshot);
    return result;
}
// The first of an app's own processes: a browser plays through others it
// started, which are listened to with it.
DWORD firstOf(const std::map<DWORD, Process>& all, DWORD id) {
    for (int steps = 0; steps < 32; ++steps) {
        const auto here = all.find(id);
        if (here == all.end()) { return id; }
        const auto above = all.find(here->second.parent);
        if (above == all.end() || above->first == id || !above->second.file.equalsIgnoreCase(here->second.file)) { return id; }
        id = above->first;
    }
    return id;
}
// What the app calls itself, or its file's name.
juce::String nameOf(const Process& process) {
    const auto handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process.id);
    juce::String found;
    if (handle != nullptr) {
        std::array<wchar_t, 1024> path {};
        auto length = static_cast<DWORD>(path.size());
        if (QueryFullProcessImageNameW(handle, 0, path.data(), &length)) {
            DWORD ignored = 0;
            const auto size = GetFileVersionInfoSizeW(path.data(), &ignored);
            juce::HeapBlock<char> block(std::max<DWORD>(1, size));
            struct Language { WORD language, page; }* languages = nullptr;
            UINT bytes = 0;
            if (size > 0 && GetFileVersionInfoW(path.data(), 0, size, block.get()) && VerQueryValueW(block.get(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&languages), &bytes) && bytes >= sizeof(Language)) {
                const auto key = "\\StringFileInfo\\" + juce::String::toHexString(languages->language).paddedLeft('0', 4) + juce::String::toHexString(languages->page).paddedLeft('0', 4) + "\\FileDescription";
                wchar_t* text = nullptr;
                if (VerQueryValueW(block.get(), key.toWideCharPointer(), reinterpret_cast<void**>(&text), &bytes) && bytes > 1) { found = juce::String(text).trim(); }
            }
        }
        CloseHandle(handle);
    }
    return found.isNotEmpty() ? found : process.file.upToLastOccurrenceOf(".", false, false);
}

class LoopbackStream final : public Stream {
public:
    LoopbackStream(const juce::String& id, Receive receiver) : receive(std::move(receiver)) {
        auto wanted = GetCurrentProcessId();
        if (id != everything) {
            const auto file = id.fromFirstOccurrenceOf("|", false, false);
            const auto all = processes();
            const auto found = std::find_if(all.begin(), all.end(), [&](const auto& each) { return each.second.file.equalsIgnoreCase(file); });
            if (found == all.end()) {
                now.store(State::unplugged);
                return;
            }
            wanted = firstOf(all, found->first);
        }
        auto config = ma_device_config_init(ma_device_type_loopback);
        config.capture.format = ma_format_f32;
        config.capture.channels = 2;
        config.sampleRate = 48000;
        config.wasapi.loopbackProcessID = wanted;
        config.wasapi.loopbackProcessExclude = id == everything ? MA_TRUE : MA_FALSE;
        config.pUserData = this;
        config.dataCallback = [](ma_device* from, void*, const void* input, ma_uint32 frames) { static_cast<LoopbackStream*>(from->pUserData)->take(static_cast<const float*>(input), static_cast<int>(frames)); };
        config.notificationCallback = [](const ma_device_notification* what) {
            if (what->type == ma_device_notification_type_stopped) { static_cast<LoopbackStream*>(what->pDevice->pUserData)->stopped(); }
        };
        const ma_backend backends[] = {ma_backend_wasapi};
        if (ma_device_init_ex(backends, 1, nullptr, &config, &device) != MA_SUCCESS) {
            now.store(State::failed);
            return;
        }
        made = true;
        // Nothing comes until something plays, but it is listening.
        now.store(ma_device_start(&device) == MA_SUCCESS ? State::running : State::failed);
    }
    ~LoopbackStream() override {
        closing.store(true);
        if (made) { ma_device_uninit(&device); }
    }
    State state() const override { return now.load(); }

private:
    void stopped() {
        if (!closing.load()) { now.store(State::unplugged); }
    }
    void take(const float* samples, int frames) {
        if (samples == nullptr) { return; }
        for (int from = 0; from < frames; from += most) {
            const auto count = std::min(most, frames - from);
            for (int frame = 0; frame < count; ++frame) {
                for (std::size_t side = 0; side < 2; ++side) { apart[side][static_cast<std::size_t>(frame)] = samples[static_cast<std::size_t>(from + frame) * 2 + side]; }
            }
            const std::array<const float*, 2> sides {apart[0].data(), apart[1].data()};
            receive(sides.data(), 2, count, 48000);
        }
    }

    static constexpr int most = 4096;
    const Receive receive;
    std::array<std::array<float, most>, 2> apart {};
    std::atomic<State> now {State::starting};
    std::atomic<bool> closing {false};
    ma_device device {};
    bool made = false;
};
}

bool available() {
    // Asked of the system itself: what an app is told depends on its manifest.
    static const auto can = [] {
        using Version = LONG(WINAPI*)(OSVERSIONINFOW*);
        OSVERSIONINFOW version {};
        version.dwOSVersionInfoSize = sizeof(version);
        const auto ask = reinterpret_cast<Version>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
        return ask != nullptr && ask(&version) == 0 && version.dwBuildNumber >= 20348;
    }();
    return can;
}
std::vector<Device> playing() {
    std::vector<Device> result;
    if (!available()) { return result; }
    const ComHeld com;
    Com<IMMDeviceEnumerator> outputs;
    Com<IMMDevice> output;
    Com<IAudioSessionManager2> manager;
    Com<IAudioSessionEnumerator> sessions;
    int count = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), outputs.any())) || FAILED(outputs->GetDefaultAudioEndpoint(eRender, eConsole, output.out()))
        || FAILED(output->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, manager.any())) || FAILED(manager->GetSessionEnumerator(sessions.out())) || FAILED(sessions->GetCount(&count))) { return result; }
    const auto all = processes();
    for (int index = 0; index < count; ++index) {
        Com<IAudioSessionControl> session;
        Com<IAudioSessionControl2> more;
        auto state = AudioSessionStateInactive;
        DWORD id = 0;
        if (FAILED(sessions->GetSession(index, session.out())) || FAILED(session->QueryInterface(__uuidof(IAudioSessionControl2), more.any())) || FAILED(more->GetState(&state)) || state != AudioSessionStateActive || more->IsSystemSoundsSession() == S_OK
            || FAILED(more->GetProcessId(&id)) || id == GetCurrentProcessId()) { continue; }
        const auto found = all.find(firstOf(all, id));
        if (found == all.end()) { continue; }
        const auto key = appPrefix + found->second.file.toLowerCase();
        if (std::none_of(result.begin(), result.end(), [&](const auto& each) { return each.id == key; })) { result.push_back({nameOf(found->second), key}); }
    }
    std::sort(result.begin(), result.end(), [](const auto& one, const auto& other) { return one.name.compareNatural(other.name) < 0; });
    return result;
}
std::unique_ptr<Stream> open(const juce::String& id, Receive receive) { return std::make_unique<LoopbackStream>(id, std::move(receive)); }
void showPermissionSettings() {}
}
#elif !JUCE_MAC || !JUCE_MODULE_AVAILABLE_osci_audio_devices
// What plays on Linux is there to be chosen as an input, as its monitor.
namespace motion::soundinput::apps {
bool available() { return false; }
std::vector<Device> playing() { return {}; }
std::unique_ptr<Stream> open(const juce::String&, Receive) { return nullptr; }
void showPermissionSettings() {}
}
#endif
