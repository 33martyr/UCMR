// game_starter.cpp - launcher\native\game_starter.exe: the game starter PLAY runs (launcher-qt/native/play.cpp
// un_play_start), with the same command line tools/probe_uncharted.py takes:
//   game_starter.exe --boot --seconds 0 --executable <eboot.bin | big2-ps4_Shipping.elf | big3-ps4_Shipping.elf>
//                    --game <game folder>
// All of the work is un_start_game in uncharted_native.dll (start.cpp), next to this program; this only hands it the
// launcher's folder (two folders up) and the command line, and ends with its exit code. Without Python.
// On Windows the function is an ordinary import of that DLL (linked with its import library, build.sh), which Windows
// loads from this program's folder before it starts.
// game_starter --apply-update <tools/apply_update's path> <its arguments> runs the update installer instead
// (un_apply_update, apply.cpp); the launcher starts the staged version's game starter that way (updater.cpp
// start_apply).
// game_starter --check-game-files <game folder> compares the folder with the Collection's file list (un_check_game_files,
// gamefiles.cpp: the launcher's "Check game files"). It is RecompLauncher's setup step (recomplauncher.json "prepare"),
// so it prints RecompLauncher's progress lines and puts the verdict last; exit 0 when nothing is missing. A complete
// copy leaves analysis/game-files-checked.txt (recomplauncher.json "prepare.done"); every check removes it first.
// --tlou=<folder> and --tlou-update=<folder> name The Last of Us Remastered and its update 1.11, checked the same way
// (un_check_tlou_files); the Collection's folder may then be left out.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>
#include <vector>

namespace {

// the file a complete check leaves, in the launcher's folder
std::filesystem::path checked_mark(const std::filesystem::path &root) { return root / "analysis" / "game-files-checked.txt"; }

// prints the check's report and verdict, and on success leaves the mark; the exit code (un_check_game_files: 0 complete,
// 1 files missing, empty or unreadable, 2 the file list itself unusable, 3 not that game)
int game_files_verdict(int status, const char *report, const std::filesystem::path &root)
{
    if (status == 0) {
        std::error_code ec;
        std::filesystem::create_directories(checked_mark(root).parent_path(), ec);
        std::ofstream(checked_mark(root), std::ios::binary) << report;
    }
    if (status != 2) std::fputs(report, stdout);
    if (status == 0)
        std::puts("progress 1 The game files are complete");
    else if (status == 1)
        std::puts("Game files are missing, empty or unreadable (listed above): this copy of the game is incomplete. "
                  "Dump the game again, or copy the missing files into its folder.");
    else
        std::printf("The game files could not be checked: %s\n", report);
    std::fflush(stdout);
    return status == 0 ? 0 : status == 1 ? 1 : 2;
}

// After a complete game, update 1.02 (the launcher's Multiplayer step 1): in the game folder already (version 01.02 or
// later), or RecompLauncher's update input, which it copies to <install>/update; that one must be version 01.02 with
// every file and archive good (gameupdate.cpp check_update). version(folder): the folder's APP_VER, "" when it has
// none; problems(folder, out): 0 with one problem per line in out ("" when good), else not 0 with why.
int update_verdict(const std::function<std::string(const std::filesystem::path &)> &version,
                   const std::function<int(const std::filesystem::path &, std::string &)> &problems,
                   const std::filesystem::path &root, const std::filesystem::path &game)
{
    std::puts("progress 0 Checking update 1.02");
    const std::string v = version(game);
    int status = 0;
    if (!v.empty() && v >= "01.02") {
        std::printf("Update 1.02 is in the game folder (version %s).\n", v.c_str());
    } else {
        const std::filesystem::path update = root / "update";
        std::error_code ec;
        const bool there = std::filesystem::is_directory(update, ec);
        const std::string uv = there ? version(update) : "";
        std::string out;
        if (!there) {   // RecompLauncher may place its update input only before the start; the campaigns play without it
            std::printf("Note: the game folder is version %s and no update 1.02 is placed yet. Add your own extracted "
                        "update 1.02 folder (the update input) for multiplayer; the campaigns play without it.\n",
                        v.empty() ? "?" : v.c_str());
        } else if (uv != "01.02") {
            std::printf("The update folder is version %s; the port needs update 1.02.\n", uv.empty() ? "?" : uv.c_str());
            status = 1;
        } else if (problems(update, out) != 0 || !out.empty()) {
            std::fputs(out.c_str(), stdout);
            std::puts("\nBad update dump (listed above): extract update 1.02 again.");
            status = 1;
        } else {
            std::puts("Update 1.02 is good.");
        }
    }
    if (status == 0) {   // the step's line: an update that is not placed yet is not "there"
        const bool placed = (!v.empty() && v >= "01.02") || std::filesystem::is_directory(root / "update");
        std::puts(placed ? "progress 1 Update 1.02 is there" : "progress 1 Update 1.02 is not placed yet (multiplayer asks for it)");
    }
    else {   // the setup is not complete: no mark
        std::error_code ec;
        std::filesystem::remove(checked_mark(root), ec);
    }
    std::fflush(stdout);
    return status;
}

// The Last of Us Remastered: its files, then its update 1.11 when one was picked (the game runs as version 1.00 without).
int last_verdict(int status, const char *report, const std::function<std::string(const std::filesystem::path &)> &version,
                 const std::filesystem::path &root, const std::filesystem::path &game, const std::filesystem::path &update)
{
    if (const int files = game_files_verdict(status, report, root); files != 0) return files;
    std::string v = version(game);
    if (!update.empty()) v = version(update);
    const bool good = update.empty() || v == "01.11";
    if (good) {
        std::puts(v == "01.11" ? "progress 1 Update 1.11 is there"
                               : "progress 1 No update 1.11: the game plays as version 1.00, at 1080p");
    } else {
        std::printf("The update folder is version %s; the port needs update 1.11.\n", v.empty() ? "?" : v.c_str());
        std::error_code ec;
        std::filesystem::remove(checked_mark(root), ec);
    }
    std::fflush(stdout);
    return good ? 0 : 1;
}

using CheckCall = std::function<int(const std::filesystem::path &, char *, int)>;

// a file check's exit code, its report in full
int checked(const CheckCall &check, const std::filesystem::path &folder, std::string &report)
{
    report.assign(1 << 16, '\0');
    int status = check(folder, &report[0], (int)report.size());
    if (status < 0) {   // the report needs a bigger buffer
        report.assign((size_t)-status, '\0');
        status = check(folder, &report[0], (int)report.size());
    }
    return status;
}

// --check-game-files' arguments: the Collection's folder, --tlou=<folder>, --tlou-update=<folder>
int check_copies(const std::vector<std::filesystem::path::string_type> &args, const CheckCall &collection, const CheckCall &last,
                 const std::function<std::string(const std::filesystem::path &)> &version,
                 const std::function<int(const std::filesystem::path &, std::string &)> &problems, const std::filesystem::path &root)
{
    std::filesystem::path game, last_game, last_update;
    for (const auto &a : args) {
        auto after = [&a](const std::string &flag, std::filesystem::path &to) {
            if (a.size() < flag.size() || !std::equal(flag.begin(), flag.end(), a.begin())) return false;
            to = a.substr(flag.size());
            return true;
        };
        if (!after("--tlou=", last_game) && !after("--tlou-update=", last_update)) game = a;
    }
    std::puts("progress 0 Checking the game files");
    std::fflush(stdout);
    std::error_code ec;
    std::filesystem::remove(checked_mark(root), ec);
    int status = 2;
    std::string report;
    if (!game.empty()) {
        status = checked(collection, game, report);
        if (const int files = game_files_verdict(status, report.c_str(), root); files != 0) return files;
        status = update_verdict(version, problems, root, game);
        if (status != 0) return status;
    }
    if (!last_game.empty()) {
        status = checked(last, last_game, report);
        return last_verdict(status, report.c_str(), version, root, last_game, last_update);
    }
    if (game.empty()) std::puts("No game folder was given to check.");
    return status;
}

}  // namespace

#ifdef _WIN32
#include <windows.h>

#include <string>
#include <vector>

extern "C" __declspec(dllimport) long long un_start_game(const wchar_t *root, const char *args_json);   // start.cpp
extern "C" __declspec(dllimport) int un_apply_update(int argc, const char *const *argv);              // apply.cpp
extern "C" __declspec(dllimport) int un_check_game_files(const wchar_t *root, const wchar_t *game, char *out, int cap);
extern "C" __declspec(dllimport) int un_check_tlou_files(const wchar_t *root, const wchar_t *game, char *out, int cap);
extern "C" __declspec(dllimport) int un_system(const char *what, const wchar_t *arg, char *out, int cap);   // system.cpp
extern "C" __declspec(dllimport) int un_game_update(const char *what, const wchar_t *root, const char *args_json, char *out,
                                                    int cap);   // gameupdate.cpp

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
    if (argc >= 2 && lstrcmpW(argv[1], L"--check-game-files") == 0) {
        auto version = [](const std::filesystem::path &f) {
            char out[256] = {0};
            return un_system("app_version", f.wstring().c_str(), out, (int)sizeof out) >= 0 ? std::string(out) : std::string();
        };
        auto problems = [&root](const std::filesystem::path &f, std::string &out) {
            const std::string args = "[" + quoted(utf8(f.wstring().c_str())) + "]";
            out.assign(1 << 16, '\0');
            const int s = un_game_update("check_update", root.c_str(), args.c_str(), &out[0], (int)out.size());
            out.resize(std::strlen(out.c_str()));
            return s;
        };
        return check_copies({argv + 2, argv + argc},
                            [&root](const std::filesystem::path &f, char *out, int cap) { return un_check_game_files(root.c_str(), f.c_str(), out, cap); },
                            [&root](const std::filesystem::path &f, char *out, int cap) { return un_check_tlou_files(root.c_str(), f.c_str(), out, cap); },
                            version, problems, std::filesystem::path(root));
    }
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
#include <cstring>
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
    if (argc >= 2 && std::string(argv[1]) == "--check-game-files") {
        using CheckFn = int (*)(const char *, const char *, char *, int);
        auto check = reinterpret_cast<CheckFn>(::dlsym(library, "un_check_game_files"));
        auto last = reinterpret_cast<CheckFn>(::dlsym(library, "un_check_tlou_files"));
        if (!check || !last) { std::fprintf(stderr, "game_starter: %s has no un_check_game_files\n", core); return 2; }
        using SystemFn = int (*)(const char *, const char *, char *, int);
        using UpdateFn = int (*)(const char *, const char *, const char *, char *, int);
        auto sys = reinterpret_cast<SystemFn>(::dlsym(library, "un_system"));
        auto upd = reinterpret_cast<UpdateFn>(::dlsym(library, "un_game_update"));
        if (!sys || !upd) { std::fprintf(stderr, "game_starter: %s has no un_system / un_game_update\n", core); return 2; }
        auto version = [sys](const std::filesystem::path &f) {
            char out[256] = {0};
            return sys("app_version", f.c_str(), out, (int)sizeof out) >= 0 ? std::string(out) : std::string();
        };
        auto problems = [upd, &root](const std::filesystem::path &f, std::string &out) {
            const std::string args = "[" + quoted(f.string()) + "]";
            out.assign(1 << 16, '\0');
            const int s = upd("check_update", root.c_str(), args.c_str(), &out[0], (int)out.size());
            out.resize(std::strlen(out.c_str()));
            return s;
        };
        return check_copies({argv + 2, argv + argc},
                            [check, &root](const std::filesystem::path &f, char *out, int cap) { return check(root.c_str(), f.c_str(), out, cap); },
                            [last, &root](const std::filesystem::path &f, char *out, int cap) { return last(root.c_str(), f.c_str(), out, cap); },
                            version, problems, std::filesystem::path(root));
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
