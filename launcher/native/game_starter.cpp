// game_starter.cpp - launcher\native\game_starter.exe: the game starter PLAY runs (launcher/native/play.cpp
// un_play_start), with the same command line tools/probe_uncharted.py takes:
//   game_starter.exe --boot --seconds 0 --executable <eboot.bin | big2-ps4_Shipping.elf | big3-ps4_Shipping.elf>
//                    --game <game folder>
// All of the work is un_start_game in uncharted_native.dll (start.cpp), next to this program; this only hands it the
// launcher's folder (two folders up) and the command line, and ends with its exit code. Without Python.
// On Windows the function is an ordinary import of that DLL (linked with its import library, build.sh), which Windows
// loads from this program's folder before it starts.
// game_starter --apply-update <tools/apply_update's path> <its arguments> runs the update installer instead
// (un_apply_update, apply.cpp); the staged copy's tools/apply_update (apply_update.cpp) starts it that way.
#ifdef _WIN32
#include <windows.h>

#include <string>
#include <vector>

extern "C" __declspec(dllimport) long long un_start_game(const wchar_t *root, const char *args_json);   // start.cpp
extern "C" __declspec(dllimport) int un_apply_update(int argc, const char *const *argv);              // apply.cpp

namespace {

std::string utf8(const wchar_t *w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}

// a JSON string (the DLL's command line is a JSON array of texts)
std::string quoted(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += (char)c; }
        else if (c < 0x20) {
            char b[8];
            wsprintfA(b, "\\u%04x", c);
            out += b;
        } else out += (char)c;
    }
    return out + "\"";
}

void say(const char *text) {
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, (DWORD)lstrlenA(text), &written, nullptr);
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    if (argc >= 3 && lstrcmpW(argv[1], L"--apply-update") == 0) {
        std::vector<std::string> args;
        for (int i = 2; i < argc; ++i) args.push_back(utf8(argv[i]));
        std::vector<const char *> list;
        for (const std::string &a : args) list.push_back(a.c_str());
        return un_apply_update((int)list.size(), list.data());
    }
    wchar_t self[32768];
    const DWORD n = GetModuleFileNameW(nullptr, self, 32768);
    if (!n || n >= 32768) { say("game_starter: its own path is unknown\n"); return 1; }
    std::wstring folder(self, n);
    folder = folder.substr(0, folder.find_last_of(L"\\/"));          // launcher\native
    const std::wstring launcher = folder.substr(0, folder.find_last_of(L"\\/"));    // launcher
    const std::wstring root = launcher.substr(0, launcher.find_last_of(L"\\/"));    // the launcher's folder
    std::string args = "[";
    for (int i = 1; i < argc; ++i) args += (i > 1 ? "," : "") + quoted(utf8(argv[i]));
    args += "]";
    return (int)un_start_game(root.c_str(), args.c_str());
}
#else
// Linux: the same program as game_starter (no .exe), next to libuncharted_native.so; arguments are UTF-8 already.
#include <dlfcn.h>
#include <unistd.h>
#ifdef __APPLE__
#include <climits>
#include <cstdlib>
#include <mach-o/dyld.h>   // _NSGetExecutablePath
#endif

#include <cstdio>
#include <string>
#include <vector>

namespace {

std::string quoted(const std::string &s) {   // a JSON string, as above
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out += '\\'; out += (char)c; }
        else if (c < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            out += b;
        } else out += (char)c;
    }
    return out + "\"";
}

std::string parent(const std::string &p) { return p.substr(0, p.find_last_of('/')); }

}  // namespace

int main(int argc, char **argv) {
#ifdef __APPLE__
    // macOS: the program's own path from dyld, made absolute and free of links
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> self(size + 1);
    char resolved[PATH_MAX];
    if (_NSGetExecutablePath(self.data(), &size) != 0 || !::realpath(self.data(), resolved)) {
        std::fputs("game_starter: its own path is unknown\n", stderr);
        return 1;
    }
    const std::string folder = parent(resolved);   // launcher/native
    const char *const core = "libuncharted_native.dylib";
#else
    std::vector<char> self(4096);
    const ssize_t n = ::readlink("/proc/self/exe", self.data(), self.size());
    if (n <= 0 || (size_t)n >= self.size()) { std::fputs("game_starter: its own path is unknown\n", stderr); return 1; }
    const std::string folder = parent(std::string(self.data(), (size_t)n));   // launcher/native
    const char *const core = "libuncharted_native.so";
#endif
    const std::string root = parent(parent(folder));                          // the launcher's folder
    void *library = ::dlopen((folder + "/" + core).c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!library) { std::fprintf(stderr, "game_starter: launcher/native/%s could not be loaded\n", core); return 1; }
    if (argc >= 3 && std::string(argv[1]) == "--apply-update") {
        using ApplyFn = int (*)(int, const char *const *);
        auto apply = reinterpret_cast<ApplyFn>(::dlsym(library, "un_apply_update"));
        if (!apply) { std::fprintf(stderr, "game_starter: %s has no un_apply_update\n", core); return 1; }
        return apply(argc - 2, argv + 2);
    }
    using StartFn = long long (*)(const char *, const char *);
    auto start = reinterpret_cast<StartFn>(::dlsym(library, "un_start_game"));
    if (!start) { std::fprintf(stderr, "game_starter: %s has no un_start_game\n", core); return 1; }
    std::string args = "[";
    for (int i = 1; i < argc; ++i) args += (i > 1 ? "," : "") + quoted(argv[i]);
    args += "]";
    return (int)start(root.c_str(), args.c_str());
}
#endif
