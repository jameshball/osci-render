#include "AppSound.h"

#if JUCE_WINDOWS
#include "LoopbackCapture_windows.h"
#include <audiopolicy.h>
#include <tlhelp32.h>
#include <map>

// Reads what the computer plays, less osci-motion's own or all but one app's,
// as Windows can from build 20348 (Windows 11 and Server 2022).
namespace motion::soundinput::apps {
namespace {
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
    LoopbackStream(const juce::String& id, Receive receive) {
        auto process = GetCurrentProcessId();
        if (id != everything) {
            const auto file = id.fromFirstOccurrenceOf("|", false, false);
            const auto all = processes();
            const auto found = std::find_if(all.begin(), all.end(), [&](const auto& each) { return each.second.file.equalsIgnoreCase(file); });
            if (found == all.end()) { return; }
            process = firstOf(all, found->first);
        }
        capture.emplace(process, id == everything, [receive = std::move(receive)](const float* const* sides, int frames) { receive(sides, 2, frames, LoopbackCapture::rate); });
    }
    State state() const override {
        // Without one, the app isn't there.
        const auto stage = capture.has_value() ? capture->stage() : LoopbackCapture::Stage::ended;
        switch (stage) {
            case LoopbackCapture::Stage::starting: return State::starting;
            case LoopbackCapture::Stage::running: return State::running;
            case LoopbackCapture::Stage::failed: return State::failed;
            case LoopbackCapture::Stage::ended: break;
        }
        return State::unplugged;
    }

private:
    std::optional<LoopbackCapture> capture;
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
    const ComHeld com(COINIT_APARTMENTTHREADED);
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
