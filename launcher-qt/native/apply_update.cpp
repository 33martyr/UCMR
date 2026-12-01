// apply_update.cpp - tools/apply_update(.exe) in the package: the program a launcher starts to install a downloaded
// update, from the staged copy of the new version (update/staged/tools/apply_update --root <folder> --wait-pid <pid>;
// every launcher since 0.10.74 starts exactly this file, so it keeps its name and arguments). The installer itself is
// un_apply_update in the launcher core library (apply.cpp). This program runs the staged copy's
// launcher/native/game_starter --apply-update <this program's path> <the arguments given>, which calls it, and ends
// with its exit code. Everything used comes from the staged copy, so nothing of the install being replaced is in use.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <string>

namespace {

std::wstring own_path() {
    std::wstring path(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, &path[0], (DWORD)path.size());
    if (n == 0 || n >= path.size()) return L"";
    path.resize(n);
    return path;
}

// the command line's arguments after the program's own name, exactly as they were given
std::wstring arguments_given() {
    const wchar_t *line = GetCommandLineW();
    bool quoted = false;
    while (*line && (quoted || (*line != L' ' && *line != L'\t'))) {
        if (*line == L'"') quoted = !quoted;
        ++line;
    }
    while (*line == L' ' || *line == L'\t') ++line;
    return line;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    const std::wstring self = own_path();
    const std::wstring tools = self.substr(0, self.find_last_of(L"\\/"));
    const std::wstring package = tools.substr(0, tools.find_last_of(L"\\/"));
    const std::wstring starter = package + L"\\launcher\\native\\game_starter.exe";
    if (self.empty() || GetFileAttributesW(starter.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(nullptr, L"The update could not be installed: launcher\\native\\game_starter.exe is missing from the "
                             L"downloaded version. Get the new version from the releases page.",
                    L"UCMR update", MB_OK | MB_ICONERROR);
        return 1;
    }
    const std::wstring given = arguments_given();
    std::wstring line = L"\"" + starter + L"\" --apply-update \"" + self + L"\"" + (given.empty() ? L"" : L" " + given);
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION child{};
    // game_starter is a console program: no console window for it
    if (!CreateProcessW(starter.c_str(), &line[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                        &child)) {
        MessageBoxW(nullptr, L"The update could not be installed: launcher\\native\\game_starter.exe of the downloaded "
                             L"version did not start. Check that your antivirus did not quarantine it.",
                    L"UCMR update", MB_OK | MB_ICONERROR);
        return 1;
    }
    CloseHandle(child.hThread);
    WaitForSingleObject(child.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(child.hProcess, &code);
    CloseHandle(child.hProcess);
    return (int)code;
}
#else
// Linux and macOS: the same, by replacing this program with game_starter (its output is this program's output).
#include "port.h"

#include <cstdio>
#include <string>
#include <vector>

#include <unistd.h>

int main(int argc, char **argv) {
    const std::string self = port::executable_path().string();
    const std::string tools = self.substr(0, self.find_last_of('/'));
    const std::string starter = tools.substr(0, tools.find_last_of('/')) + "/launcher/native/game_starter";
    std::vector<char *> args = {const_cast<char *>(starter.c_str()), const_cast<char *>("--apply-update"),
                                const_cast<char *>(self.c_str())};
    for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
    args.push_back(nullptr);
    if (!self.empty()) ::execv(starter.c_str(), args.data());
    std::fprintf(stderr, "apply_update: %s could not be started\n", starter.c_str());
    return 1;
}
#endif
