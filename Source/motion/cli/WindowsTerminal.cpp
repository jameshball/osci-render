// osci-motion.com: what a Windows terminal runs for "osci-motion" (it tries
// .com before .exe). A terminal neither waits for a windowed app nor gets its
// output, so for a command this runs osci-motion.exe beside it, with this
// terminal's input and output, and ends as it ended. Without a command it only
// opens the app. Built after osci-motion.exe by the Visual Studio project.

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdio>
#include <string>
#include "CommandNames.h"

namespace {
// Commands are plain ASCII, so anything else is a file to open.
bool isCommand(std::wstring_view argument) {
    std::string plain;
    for (const auto c : argument) { plain += c < 128 ? static_cast<char>(c) : '.'; }
    return motion::cli::meansCommand(plain);
}

// What follows the program's own name, exactly as it was typed.
const wchar_t* argumentsOf(const wchar_t* line) {
    bool quoted = false;
    for (; *line != 0 && (quoted || (*line != L' ' && *line != L'\t')); ++line) {
        if (*line == L'"') { quoted = !quoted; }
    }
    return line;
}
}

int wmain(int argc, wchar_t* argv[]) {
    std::wstring path(32768, 0);
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    path = path.substr(0, path.find_last_of(L'.')) + L".exe";
    const auto waits = argc > 1 && isCommand(argv[1]);
    auto line = L"\"" + path + L"\"" + argumentsOf(GetCommandLineW());

    STARTUPINFOW startup {};
    startup.cb = sizeof(startup);
    if (waits) {
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    }
    PROCESS_INFORMATION process {};
    if (!CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, waits, waits ? CREATE_SUSPENDED : 0, nullptr, nullptr, &startup, &process)) {
        std::fwprintf(stderr, L"Couldn't start %ls.\n", path.c_str());
        return 1;
    }
    DWORD result = 0;
    if (waits) {
        // Ctrl+C here ends the command too.
        const auto job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits {};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
        AssignProcessToJobObject(job, process.hProcess);
        // It writes UTF-8, which this terminal has to be told to show names
        // with accents; what it had is put back.
        const auto shown = GetConsoleOutputCP();
        SetConsoleOutputCP(CP_UTF8);
        ResumeThread(process.hThread);
        WaitForSingleObject(process.hProcess, INFINITE);
        GetExitCodeProcess(process.hProcess, &result);
        if (shown != 0) { SetConsoleOutputCP(shown); }
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(result);
}
