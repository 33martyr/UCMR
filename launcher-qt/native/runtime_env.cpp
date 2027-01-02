// runtime_env.cpp - builds the runtime's option set; lives in uncharted_native.dll. The runtime (Uncharted.exe) is
// configured through GOW3_* environment variables. This file derives them from three inputs: the UNCHARTED_* variables
// the launcher exports, which game is starting, and the render size. Where a comment says so, a value that is already
// present in the environment is left alone ("default" = only filled in when missing); that is what lets test-env.txt
// and hand-set GOW3_* variables take effect. Each value carries a note with the issue or measurement that led to it.
// (This replaces the environment set-up that tools/probe_uncharted.py used to do.)

#include "native.h"
#include "json.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "port.h"
#ifdef _WIN32
#include <windows.h>
#endif

#include <algorithm>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace {

using json::Value;

int give(const std::string &s, char *out, int cap) {
    if ((int)s.size() + 1 > cap) return -(int)(s.size() + 1);
    std::memcpy(out, s.c_str(), s.size() + 1);
    return 0;
}

#ifdef _WIN32
std::wstring widen(const std::string &s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}
#else
namespace fs = std::filesystem;
#endif

std::string strip(const std::string &s) {
    const char *ws = " \t\r\n\v\f";
    size_t a = s.find_first_not_of(ws);
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(ws) - a + 1);
}

std::string lower(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::string upper(std::string s) {
    for (char &c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

bool digits_only(const std::string &s) {
    if (s.empty()) return false;
    for (char c : s) if (!std::isdigit((unsigned char)c)) return false;
    return true;
}

#ifndef _WIN32
// Linux: the same normal form with "/" (a backslash of our own joins becomes "/"), as str(Path(p)) gives on Linux
std::string norm(std::string p) {
    std::replace(p.begin(), p.end(), '\\', '/');
    std::string out;
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '/' && !out.empty() && out.back() == '/') continue;
        out += p[i];
    }
    while (out.size() > 1 && out.back() == '/') out.pop_back();
    return out;
}
#else
// Normalises a Windows path the way Python's str(Path(p)) does: forward slashes turn into backslashes, runs of
// separators collapse to one, and a trailing separator is dropped unless the path is a bare drive root.
std::string norm(std::string p) {
    std::replace(p.begin(), p.end(), '/', '\\');
    std::string out;
    bool unc = p.rfind("\\\\", 0) == 0;
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == '\\' && !out.empty() && out.back() == '\\' && !(unc && i == 1)) continue;
        out += p[i];
    }
    while (out.size() > 1 && out.back() == '\\' && !(out.size() == 3 && out[1] == ':')) out.pop_back();
    if (out == ".") return out;
    return out;
}
#endif

std::string join(const std::string &a, const std::string &b) { return norm(a + "\\" + b); }

#ifndef _WIN32
bool exists(const std::string &p) {
    std::error_code ec;
    return fs::exists(port::path_utf8(p), ec);
}
bool is_dir(const std::string &p) {
    std::error_code ec;
    return fs::is_directory(port::path_utf8(p), ec);
}
bool read_file(const std::string &path, std::string &data) {
    std::FILE *f = std::fopen(port::path_utf8(path).c_str(), "rb");
    if (!f) return false;
    data.clear();
    char buf[1 << 16];
    size_t got = 0;
    while ((got = std::fread(buf, 1, sizeof buf, f)) > 0) data.append(buf, got);
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}
bool write_file(const std::string &path, const std::string &data) {
    return port::write(port::path_utf8(path), data.data(), data.size());
}
bool make_dirs(const std::string &p) { return port::ensure_dir(port::path_utf8(p)); }
#else
bool exists(const std::string &p) { return GetFileAttributesW(widen(p).c_str()) != INVALID_FILE_ATTRIBUTES; }
bool is_dir(const std::string &p) {
    DWORD a = GetFileAttributesW(widen(p).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool read_file(const std::string &path, std::string &data) {
    HANDLE h = CreateFileW(widen(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    data.clear();
    char buf[1 << 16];
    DWORD got = 0;
    bool ok = true;
    while ((ok = ReadFile(h, buf, sizeof buf, &got, nullptr) != 0) && got) data.append(buf, got);
    CloseHandle(h);
    return ok;
}

bool write_file(const std::string &path, const std::string &data) {
    HANDLE h = CreateFileW(widen(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    bool ok = data.empty() || (WriteFile(h, data.data(), (DWORD)data.size(), &put, nullptr) && put == data.size());
    CloseHandle(h);
    return ok;
}

bool make_dirs(const std::string &p) {
    if (is_dir(p)) return true;
    size_t cut = p.find_last_of('\\');
    if (cut != std::string::npos && cut > 2) make_dirs(p.substr(0, cut));
    return CreateDirectoryW(widen(p).c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}
#endif

#ifndef _WIN32
// what MultiByteToWideChar(MB_ERR_INVALID_CHARS) rejects in a well-formed multi-byte sequence: an overlong form, a
// surrogate or a code point above U+10FFFF
bool valid_sequence(const char *s, int n) {
    const unsigned char *u = (const unsigned char *)s;
    uint32_t cp = n == 2 ? u[0] & 0x1f : n == 3 ? u[0] & 0x0f : u[0] & 0x07;
    for (int k = 1; k < n; ++k) cp = cp << 6 | (u[k] & 0x3f);
    const uint32_t least = n == 2 ? 0x80 : n == 3 ? 0x800 : 0x10000;
    return cp >= least && cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff);
}
#endif

// Returns the text as valid UTF-8, swapping every byte that cannot start a valid sequence for U+FFFD (matching how
// Python's errors="replace" handles single bad bytes).
std::string utf8_replace(const std::string &t) {
    std::string out;
    for (size_t i = 0; i < t.size();) {
        unsigned char c = (unsigned char)t[i];
        int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        bool ok = n > 0 && i + n <= t.size();
        for (int k = 1; ok && k < n; ++k) ok = ((unsigned char)t[i + k] >> 6) == 2;
#ifdef _WIN32
        if (ok && n > 1 && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, t.data() + i, n, nullptr, 0) == 0) ok = false;
#else
        if (ok && n > 1 && !valid_sequence(t.data() + i, n)) ok = false;
#endif
        if (ok) { out.append(t, i, n); i += n; }
        else { out += "\xEF\xBF\xBD"; ++i; }
    }
    return out;
}

// Newline normalisation like Python's universal-newlines reading: every \r\n pair and every lone \r turns into \n.
std::string universal(const std::string &t) {
    std::string out;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i] == '\r') { out += '\n'; if (i + 1 < t.size() && t[i + 1] == '\n') ++i; }
        else out += t[i];
    }
    return out;
}

std::vector<std::string> lines_of(const std::string &t) {   // splits on \n; run universal() on the text first
    std::vector<std::string> out;
    size_t at = 0;
    while (at < t.size()) {
        size_t end = t.find('\n', at);
        if (end == std::string::npos) end = t.size();
        out.push_back(t.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

// Looks up `key` in a key=value settings file such as probe-<game>.ini. `found` stays false if the key is absent.
std::string ini_value(const std::string &path, const std::string &key, bool &found) {
    found = false;
    std::string data;
    if (!read_file(path, data)) return "";
    for (const std::string &line : lines_of(universal(utf8_replace(data)))) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        if (strip(line.substr(0, eq)) == key) { found = true; return strip(line.substr(eq + 1)); }
    }
    return "";
}

// ------------------------------------------------------------------------------------------------ tables

// Cheats page of the launcher: built-in switches of the game that the runtime holds while the live settings file says
// "cheat_<name>=1" (GOW3_LIVE_POKE, core.cpp write_voice_settings), so they go on and off while the game runs. The
// offsets refer to the update 1.02 image. The flags are written as 1 while a switch is on and 0 when it goes off (the
// "=1/0" form: the game sets them only after start-up, so the value found at the first write is not its own); code
// changes get the game's bytes back.
// "debug" is the games' own debug-mode switch (a byte of the engine's settings object, set at start-up and cleared
// again by the retail set-up; Uncharted 1 0x958208 + 0x4844, Uncharted 2 0x1059640 + 0x488c, Uncharted 3 0x17b6368
// + 0x4bfc). With it on, the game's menu code opens its Dev Menu and Quick Menu, its debug text toggles, and the
// player can enter the DebugFly state, as in the PS3 versions with RPCS3's "Debug Menu" patch.
// "ammo" in Uncharted 1 and 2: their settings system writes the Infinite Ammo byte again on every frame, so holding the
// byte does not last. Each reader of the flag (a `cmp byte [flag], 0; jne`) gets its jne turned into a jmp (75 -> eb),
// as though the flag were on. Drake's Fortune's own Infinite Ammo only keeps the reserve full, and every shot still
// takes a round from the magazine: the first four bytes of that `dec dword [r14 + rax + 0x440]` become 0f 1f 84 00,
// which with the four bytes after them is an eight-byte nop. The runtime writes the game's bytes back when it goes off.
const std::map<std::string, std::vector<std::pair<std::string, std::vector<std::string>>>> &cheats() {
    static const std::map<std::string, std::vector<std::pair<std::string, std::vector<std::string>>>> t = {
        {"eboot.bin",
         {{"invincible", {"aa5ff8=1/0"}},
          {"ammo", {"ab9c01=1/0", "28d13c=eb", "73348b=eb", "7340ca=eb", "7399fa=eb", "346469=00841f0f"}},
          {"debug", {"95ca4c=1/0"}}}},
        {"big2-ps4_Shipping.elf",
         {{"invincible", {"104f877=1/0"}},
          {"ammo", {"104f84a=1/0", "956a58=eb", "9584b1=eb", "95b50b=eb", "ae947c=eb", "ae94d9=eb", "ae98ed=eb",
                    "ae9a88=eb"}},
          {"noreload", {"104f84b=1/0"}},
          {"debug", {"105decc=1/0"}}}},
        {"big3-ps4_Shipping.elf",
         {{"invincible", {"*16e2f80+a7=1/0"}}, {"ammo", {"17faa91=1/0"}}, {"grenades", {"17faa92=1/0"}},
          {"noreload", {"17faa93=1/0"}}, {"onehit", {"17fab94=1/0"}}, {"debug", {"17baf64=1/0"}}}}};
    return t;
}
// Cheats -> Debug mode -> Game speed: the game's master clock multiplier (Dev Menu, Clock, "Master Clock
// Multiplier"), a float that only that menu writes and the frame update multiplies the game's frame time by. The
// choices are the menu's own presets (Uncharted 1's menu has a free 0.01 - 10 slider instead, which covers them); each
// is a live switch "game_speed_<value>" that holds its value (a 32-bit poke) like the cheats, and writes Normal (1.0)
// when it goes off.
const std::map<std::string, std::string> &game_speed_offsets() {
    static const std::map<std::string, std::string> t = {{"eboot.bin", "94c47c"},
                                                         {"big2-ps4_Shipping.elf", "104ec38"},
                                                         {"big3-ps4_Shipping.elf", "17b4ab4"}};
    return t;
}
// UNCHARTED_UNLOCK_REWARDS=1: the flags behind the debug-menu entries "Give all Store Items" and "Give All Movies",
// held on the same way as the cheats. As long as they stay set, all rewards and story cutscenes appear unlocked; the
// save file is never touched.
const std::map<std::string, std::vector<std::string>> &reward_pokes() {
    static const std::map<std::string, std::vector<std::string>> t = {
        {"big2-ps4_Shipping.elf", {"1114178", "1114179"}}, {"big3-ps4_Shipping.elf", {"17b2a94", "17b2a95"}}};
    return t;
}
// The Advanced page's extra-quality options: render flags from the debug menu, held like the cheats. The
// high-resolution local shadow buffer cost about 0% and full-resolution textures about 1% FPS (Uncharted 2, 1440p).
// The depth-of-field and motion-blur entries (GitHub #169) work the other way round: they pin a flag to 0. No
// addresses are known for Uncharted 1.
const std::map<std::string, std::vector<std::pair<std::string, std::vector<std::string>>>> &quality_pokes() {
    static const std::map<std::string, std::vector<std::pair<std::string, std::vector<std::string>>>> t = {
        {"big2-ps4_Shipping.elf", {{"hires_shadows", {"1247d04"}}, {"full_res_textures", {"1248300"}},
                                   {"no_dof", {"1247cfd=0"}}, {"no_motion_blur", {"*104ad90+1b9=0", "*104ad90+1ba=0"}}}},
        {"big3-ps4_Shipping.elf", {{"hires_shadows", {"18c6444"}}, {"full_res_textures", {"18c6a40"}},
                                   {"no_dof", {"18c643d=0"}}, {"no_motion_blur", {"*16e3078+1b9=0", "*16e3078+1ba=0"}}}}};
    return t;
}

// Game code fixes held as pokes on every start. Uncharted 3: net event type 60 (vtable 0x16d41f0) writes each entry
// value with the game's 64-bit bit-stream writer (the call at 0x6e1868 to 0x1273330, its only caller) while its reader
// takes 32 bits per value. The 32 extra bits per entry make the receiver misread the rest of the packet: the reliable
// events after it are lost although the packet counts as delivered, so co-op guests miss enemies, box progress,
// checkpoints and cutscenes. The poke points that call at the game's 32-bit writer 0x1272f90 (the value's low half is
// what the reader keeps), so the sender writes what the receiver reads.
const std::map<std::string, std::vector<std::string>> &fix_pokes() {
    static const std::map<std::string, std::vector<std::string>> t = {{"big3-ps4_Shipping.elf", {"6e1869=00b91723"}}};
    return t;
}

// EXPERIMENTAL -> Gameplay: switches the player turns on and off while the game runs (GOW3_LIVE_POKE, gow3_pc
// pokes.cpp). Their values are held only while the live settings file (core.cpp write_voice_settings) says the switch is
// on; the game's own value comes back when it goes off. Uncharted 3, no_camera_shake: the byte behind the debug menu's
// "Enable Camera Shake" (1 from the game's start). The two functions that add the summed camera shakes to the camera's
// place and to its field of view return the unshaken values while it is 0, for every kind of shake (explosions,
// weapons, scripted and animated shakes); the shakes still run and time out as before.
// Uncharted 2: the same "Enable Camera Shake" byte (1 in the game's data); the camera's eleven shake-adding blocks
// return the unshaken place and rotation while it is 0, and every shake list reaches the camera only through them.
// Uncharted 1: its "Enable Camera Shake" byte (1 in the game's data) gates three of the five shake lists the camera
// function runs through; the other two (animated shakes, and the script's camera-shake) never read it, so the jle before
// each of their loops becomes a jmp (7e -> eb), which is what the game does with an empty list. The shakes still start,
// run out and go away (their end is timed); the runtime writes the game's own bytes back when the switch goes off.
const std::map<std::string, std::vector<std::pair<std::string, std::vector<std::string>>>> &live_pokes() {
    static const std::map<std::string, std::vector<std::pair<std::string, std::vector<std::string>>>> t = {
        {"eboot.bin", {{"no_camera_shake", {"94c308=0", "bcfbe=eb", "bd0e1=eb"}}}},
        {"big2-ps4_Shipping.elf", {{"no_camera_shake", {"104eb0c=0"}}}},
        {"big3-ps4_Shipping.elf", {{"no_camera_shake", {"1ae9664=0"}}}}};
    return t;
}

// ------------------------------------------------------------------------------------------------ environment

struct Env {
    std::vector<std::pair<std::string, std::string>> items;   // keeps the order entries were first added
    const std::string *find(const std::string &k) const {
        for (auto &kv : items) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    bool has(const std::string &k) const { return find(k) != nullptr; }
    std::string get(const std::string &k, const std::string &fallback = "") const {
        const std::string *v = find(k);
        return v ? *v : fallback;
    }
    void set(const std::string &k, const std::string &v) {
        for (auto &kv : items) if (kv.first == k) { kv.second = v; return; }
        items.push_back({k, v});
    }
    void setdefault(const std::string &k, const std::string &v) { if (!has(k)) items.push_back({k, v}); }
};

struct Failure { std::string message; };

#ifndef _WIN32
uint64_t time_ns() {
    using namespace std::chrono;
    return (uint64_t)duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
}

// Writes one line straight to the starter's stdout with no buffering, since the cleanup thread below calls it too.
void say(const std::string &line) {
    const std::string text = line + "\n";
    port::write_all(1, text.data(), text.size());
}

// Since 24 Oct 2026 pipeline binaries are not used any more, but older versions left them in
// <cache>/<game>*/pipeline-binaries. A thread clears them out in the background while the game is running.
void remove_pipeline_binaries(const std::string &cache) {
    std::vector<fs::path> folders;
    std::error_code ec;
    for (fs::directory_iterator it(port::path_utf8(cache), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_directory(e2)) continue;
        const fs::path p = it->path() / "pipeline-binaries";
        if (fs::is_directory(p, e2)) folders.push_back(p);
    }
    if (folders.empty()) return;
    std::thread([folders]() {
        long long files = 0;
        unsigned long long size = 0;
        for (const fs::path &folder : folders) {
            std::error_code e;
            for (fs::directory_iterator it(folder, e), end; !e && it != end; it.increment(e)) {
                std::error_code e2;
                const auto n = it->is_regular_file(e2) ? it->file_size(e2) : 0;
                if (fs::remove(it->path(), e2)) {
                    size += e2 ? 0 : n;
                    ++files;
                }
            }
            fs::remove(folder, e);
        }
        char line[160];
        std::snprintf(line, sizeof line, "Pipeline binaries: cleared %lld leftover files (%.1f GB) that are no longer needed",
                      files, size / 1073741824.0);
        say(line);
    }).detach();
}
#else
uint64_t time_ns() {
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    uint64_t t = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (t - 116444736000000000ULL) * 100;
}

// Writes one line straight to the starter's stdout with no buffering, since the cleanup thread below calls it too.
void say(const std::string &line) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) return;
    std::string text = line + "\n";
    DWORD put = 0;
    WriteFile(out, text.data(), (DWORD)text.size(), &put, nullptr);
}

// Since 24 Oct 2026 pipeline binaries are not used any more, but older versions left them in
// <cache>\<game>*\pipeline-binaries (around 2 MB apiece; one tester had 20 GB of them). This thread clears them out in
// the background while the game is running. If the session ends before it is done, the next start picks up the rest.
DWORD WINAPI remove_binaries(void *arg) {
    std::vector<std::wstring> *folders = (std::vector<std::wstring> *)arg;
    long long files = 0;
    unsigned long long size = 0;
    for (const std::wstring &folder : *folders) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((folder + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
                std::wstring p = folder + L"\\" + fd.cFileName;
                if (DeleteFileW(p.c_str())) {
                    size += ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                    ++files;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        RemoveDirectoryW(folder.c_str());
    }
    char line[160];
    std::snprintf(line, sizeof line, "Pipeline binaries: cleared %lld leftover files (%.1f GB) that are no longer needed",
                  files, size / 1073741824.0);
    say(line);
    delete folders;
    return 0;
}

void remove_pipeline_binaries(const std::string &cache) {
    auto *folders = new std::vector<std::wstring>;
    WIN32_FIND_DATAW fd;
    std::wstring base = widen(cache);
    HANDLE h = FindFirstFileW((base + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
                continue;
            std::wstring p = base + L"\\" + fd.cFileName + L"\\pipeline-binaries";
            DWORD a = GetFileAttributesW(p.c_str());
            if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) folders->push_back(p);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (folders->empty()) { delete folders; return; }
    HANDLE t = CreateThread(nullptr, 0, remove_binaries, folders, 0, nullptr);
    if (t) CloseHandle(t);
    else delete folders;
}
#endif

struct Inputs {
    Env original;          // environment the starter process itself was given
    std::string executable, game_key, game, user, out, root, loadexec;
    int render_w = 1920, render_h = 1080, width = 1920, height = 1080;
    long long extra_mib = 0;
    bool capture = false;
};

std::string orig(const Inputs &in, const std::string &k, const std::string &fallback = "") {
    return in.original.get(upper(k), fallback);
}

// Game version as system.cpp's starter_version reports it; empty if it can't be determined.
std::string game_version(const std::string &game) {
    char buf[256];
#ifdef _WIN32
    return un_system("starter_version", widen(game).c_str(), buf, sizeof buf) == 0 ? buf : "";
#else
    return un_system("starter_version", game.c_str(), buf, sizeof buf) == 0 ? buf : "";
#endif
}

// ------------------------------------------------------------------------------------------ settings of every game

// Advanced -> Texture filtering. With GOW3_ANISOTROPY set, sampler.cpp lifts the anisotropy of mipmapped colour
// textures to at least the chosen ratio. Measured cost in Uncharted 2: about 0% FPS.
void texture_filtering(const Inputs &in, Env &env, std::vector<std::string> &prints) {
    std::string aniso = orig(in, "UNCHARTED_ANISOTROPY", "0");
    if (aniso == "2" || aniso == "4" || aniso == "8" || aniso == "16") {
        env.setdefault("GOW3_ANISOTROPY", aniso);
        prints.push_back("Texture filtering set to " + aniso + "x");
    }
}

// The upscalers' files, and "off" for a player who has not picked one
void upscaler_choice(const Inputs &in, Env &env) {
    // Point the runtime at the FSR 4 model files if that folder exists. (AMD's FSR 4 DLLs and DLAA instead rely
    // on their DLLs sitting next to Uncharted.exe.)
    std::string fsr4 = join(in.root, "gow3_pc/fsr4_shaders");
    if (is_dir(fsr4)) env.setdefault("GOW3_FSR4_DIR", fsr4);
    // Left alone, the renderer would choose FSR 3. A settings file without an upscaler entry gets upscaler=off
    // written into it, so nothing is used until the player picks something.
    std::string config = env.get("GOW3_CONFIG");
    bool found = false;
    ini_value(config, "upscaler", found);
    if (found) return;
    std::string data, text;
    bool readable = !exists(config) || read_file(config, data);
    text = universal(utf8_replace(data));
    if (!text.empty() && text.back() != '\n') text += "\n";
    text += "upscaler=off\n";
    std::string crlf;
    for (char c : text) { if (c == '\n') crlf += "\r\n"; else crlf += c; }
    if (!readable || !write_file(config, crlf)) env.setdefault("GOW3_UPSCALER", "off");
}

// Save profiles from the Advanced page (GitHub #66, added 24 Oct 2026). Choosing profile N signs in as PS4 user N,
// which keeps its saves under analysis\uncharted-user\savedata\N. Profile 1 is the folder all earlier versions
// used. A GOW3_USER_ID coming from outside the launcher (for tests) takes priority.
void save_profile(const Inputs &in, Env &env) {
    std::string profile = orig(in, "UNCHARTED_SAVE_PROFILE_" + upper(in.game_key), "1");
    long long profile_n = digits_only(profile) ? std::strtoll(profile.c_str(), nullptr, 10) : 0;
    bool profile_ok = digits_only(profile) && profile_n >= 1 && profile_n <= 16;
    env.setdefault("GOW3_USER_ID", profile_ok ? profile : "1");
}

// analysis/uncharted-user/test-env.txt lets a tester try settings without rebuilding anything. Each KEY=VALUE line
// (lines starting with # are ignored) replaces whatever was set up to this point.
void test_env_file(const Inputs &in, Env &env, std::vector<std::string> &prints) {
    std::string test_env = join(in.user, "test-env.txt");
    if (!exists(test_env)) return;
    std::string data;
    if (!read_file(test_env, data)) throw Failure{"cannot read " + test_env};
#ifdef _WIN32
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data.data(), (int)data.size(), nullptr, 0) == 0 && !data.empty())
        throw Failure{"test-env.txt is not UTF-8"};
#else
    if (utf8_replace(data) != data) throw Failure{"test-env.txt is not UTF-8"};   // a bad byte would have been replaced
#endif
    for (std::string line : lines_of(universal(data))) {
        line = strip(line);
        if (line.empty() || line[0] == '#' || line.find('=') == std::string::npos) continue;
        size_t eq = line.find('=');
        std::string key = strip(line.substr(0, eq)), value = strip(line.substr(eq + 1));
        env.set(key, value);
        prints.push_back("From test-env.txt: " + key + "=" + value);
    }
}

// Frame dumps: at once (a start with --capture), else when a tester creates the trigger file
void frame_dumps(const Inputs &in, Env &env, bool diagnostics, std::string &capture_dir, std::string &trigger) {
    if (in.capture) {
        capture_dir = join(in.out, "captures\\" + std::to_string(time_ns()));
        make_dirs(capture_dir);
        trigger = join(capture_dir, "trigger");
        env.set("GOW3_FRAME_DUMP_TRIGGER", trigger);
        env.set("GOW3_DUMP_DIR", capture_dir);
        write_file(trigger, "");
    } else if (diagnostics) {
        // Image dumps only when requested: no trigger file exists at launch, so nothing is written until someone
        // creates analysis/uncharted/dumps/trigger (and, optionally, guest-images.trigger with a list of addresses).
        std::string dumps = join(in.out, "dumps");
        make_dirs(dumps);
        env.setdefault("GOW3_FRAME_DUMP_TRIGGER", join(dumps, "trigger"));
        env.setdefault("GOW3_DUMP_DIR", dumps);
    }
}

// One switch of GOW3_LIVE_POKE: "<name>:<entry>[,<entry>...]", joined to the list with ';'
void add_switch(std::string &list, const std::string &name, const std::vector<std::string> &entries) {
    list += (list.empty() ? "" : ";") + name + ":";
    for (size_t i = 0; i < entries.size(); ++i) list += (i ? "," : "") + entries[i];
}

// The game speeds as switches; clock: the entry of the game's clock multiplier
void add_speeds(std::string &list, const std::string &clock) {
    for (const char *speed : {"0.2", "0.5", "1.75"}) {   // eight hex digits: the runtime writes the float's 32 bits
        const float factor = std::strtof(speed, nullptr);
        uint32_t bits = 0;
        std::memcpy(&bits, &factor, sizeof bits);
        char value[32];
        std::snprintf(value, sizeof value, "=%08x/3f800000", bits);
        add_switch(list, std::string("game_speed_") + speed, {clock + value});
    }
}

// The Last of Us Remastered: what the runtime needs for it, apart from the Collection's settings below (their shader
// numbers, pokes and readbacks belong to those games). Its switches are rows of the debug menus the game still holds
// (gow3_pc/src/runtime_tlou_settings.cpp), so they work with every version of the game.
Env build_tlou(const Inputs &in, std::vector<std::string> &prints, std::string &capture_dir, std::string &trigger) {
    Env env = in.original;
    const bool diagnostics = env.get("UNCHARTED_DIAGNOSTICS", "1") != "0";
    env.set("UNCHARTED_GAME", in.game_key);   // switches on its functions and fixes (gow3_pc/src/runtime_tlou.cpp)
    std::string version;
    for (const std::string &file : {join(in.root, "VERSION"), join(join(in.root, "tools"), "VERSION")})
        if (version.empty() && exists(file) && read_file(file, version)) version = strip(version.substr(0, version.find('\n')));
    if (!version.empty()) env.setdefault("UNCHARTED_LAUNCHER_VERSION", version);
#ifdef _WIN32   // a development build's libraries, as below
    env.set("PATH", join(norm(env.get("MSYS2_ROOT", "C:/msys64")), "clang64\\bin") + ";" + env.get("PATH", ""));
#endif
    env.set("GOW3_GPU_USER_DIR", in.user);
    env.set("GOW3_CONFIG", join(in.user, "probe-" + in.game_key + ".ini"));
    env.set("GOW3_LOADEXEC_FILE", in.loadexec);
    env.set("GOW3_TOGGLE_FILE", join(in.user, "disabled-optimizations.txt"));
    const std::string pad_file = join(in.user, "probe-pad.txt");
    write_file(pad_file, "");
    env.set("GOW3_PAD_FILE", pad_file);
    // Video -> Render resolution: the game's own size table holds it (update 1.11), and the larger memory of its PS4 Pro
    // mode holds the larger pictures. The window is scaled from it: FSR 1 when the player chose a larger output.
    const std::string render = std::to_string(in.render_w) + "x" + std::to_string(in.render_h);
    if (in.render_w != 1920 || in.render_h != 1080) {
        env.set("UNCHARTED_TLOU_SIZE", render);
        env.setdefault("GOW3_DMEM_MB", "5632");
        env.set("GOW3_MOVIE_SIZE", render);
    }
    if (lower(orig(in, "UNCHARTED_OUTPUT_RES_TLOU")).find('x') != std::string::npos) env.setdefault("GOW3_FSR1", "1");
    // Temporal anti-aliasing at the render resolution, as for the Collection: the game's camera velocity pass, the first
    // step after the lit scene and the full-screen passes that read the depth (versions 1.00 and 1.11 each).
    if (orig(in, "UNCHARTED_TEMPORAL_AA", "1") == "0") {
        env.set("GOW3_UPSCALER", "none");
    } else {
        env.setdefault("GOW3_VELOCITY_PS", "dbdfaf50,2cb3001c");
        env.setdefault("GOW3_VELOCITY_CLIP", "12");
        env.setdefault("GOW3_UPSCALE_BEFORE_CS", "8bfb95d1,6ea3b2d7");
        env.setdefault("GOW3_JITTER_PS", "2c254f07");
        env.set("GOW3_SCENE_SIZE", render);
        upscaler_choice(in, env);
    }
    // Extra quality, held from start to end
    if (!env.has("GOW3_POKE")) {
        const std::string shadows = "@Dev/Rendering.../Optimization.../";
        std::string pokes, names;
        auto extra = [&](const char *name, const std::vector<std::string> &entries) {
            if (orig(in, std::string("UNCHARTED_") + upper(name), "0") != "1") return;
            for (const std::string &e : entries) pokes += (pokes.empty() ? "" : ",") + e;
            names += (names.empty() ? "" : ", ") + std::string(name);
        };
        extra("hires_shadows", {shadows + "Enable Hires Sun Shadow Buffer=1", shadows + "Enable Hires Local Shadow Buffer=1",
                                shadows + "Using Hires Shadow Info From Render Settings=0"});
        extra("full_res_textures", {"@full resolution textures=1"});
        extra("no_dof", {"@depth of field=0"});
        if (!pokes.empty()) {
            env.set("GOW3_POKE", pokes);
            prints.push_back("Extra quality in use: " + names);
        }
    }
    // The cheats, the game speeds and the camera shake: the live settings file decides which are on
    if (!env.has("GOW3_LIVE_POKE")) {
        std::string v;
        add_switch(v, "no_camera_shake", {"@no camera shake=1/0"});
        add_switch(v, "cheat_debug", {"@debug mode=1/0"});
        add_switch(v, "cheat_invincible", {"@Quick/Invincible Player=1/0", "@Quick/  No Hit Reactions When Invincible=1/0"});
        add_switch(v, "cheat_ammo", {"@Quick/Infinite Ammo=1/0"});
        add_switch(v, "cheat_noreload", {"@Quick/No Reload=1/0"});
        add_switch(v, "unlock", {"@Quick/Bonuses.../Give All Chapters=1/0"});
        add_switch(v, "cheat_everything", {"@everything=1/0", "@Quick/Bonuses.../Give All Movies=1/0",
                                           "@Quick/Bonuses.../Give All Menu Features=1/0"});
        add_speeds(v, "@Dev/Clock.../Master Clock Multiplier");
        env.set("GOW3_LIVE_POKE", v);
    }
    texture_filtering(in, env, prints);
    save_profile(in, env);
    const std::string multithreaded = orig(in, "UNCHARTED_MULTITHREADED_TLOU", "1");
    env.setdefault("GOW3_DRAW_PIPE", multithreaded);
    env.setdefault("GOW3_VK_RECORD_THREAD", multithreaded);
    // The game measures its frames by reading the processor's clock itself, so it must be told that clock's real frequency.
    // Without this it is told 1 GHz and runs too fast: 2.7 times on a 2.69 GHz clock.
    env.setdefault("GOW3_NATIVE_TSC", "1");
    for (const auto &[name, value] : std::initializer_list<std::pair<const char *, const char *>>{
             {"GOW3_DMEM_REPORT_MB", "4608"},   // the direct memory the game is told it has
             {"GOW3_MIP_TARGETS", "1"},         // its bloom is drawn into mips 1 and 2 of one texture (without it: a pale haze)
             {"GOW3_VBLANK_HZ", "0"},
             {"GOW3_DIRECT_MEMORY_ACCESS", "1"},
             {"GOW3_DMA_SYNC", "pointers 256"},
             {"GOW3_SYNC_GPU_CONSTANTS", "1"},
             {"GOW3_TINY_IMAGE_READBACK", "1"},
             {"GOW3_PIPELINE_CACHE", "1"},
             {"GOW3_PIPELINE_BINARIES", "0"}})
        env.setdefault(name, value);
    const std::string language = strip(orig(in, "UNCHARTED_LANGUAGE")), speakers = lower(strip(orig(in, "UNCHARTED_SPEAKERS")));
    if (digits_only(language)) env.setdefault("GOW3_LANGUAGE", language);
    if (speakers == "auto" || speakers == "2" || speakers == "6" || speakers == "8") env.setdefault("GOW3_AUDIO_SPEAKERS", speakers);
    if (exists(join(in.user, "precise-readbacks"))) env.setdefault("GOW3_READBACKS", "2");
    if (diagnostics) {
        env.setdefault("GOW3_FRAME_STATS", "1");
        env.setdefault("GOW3_FAULT_STATS", "1");
        env.setdefault("GOW3_CAPTURE_TRIGGER", join(in.user, "capture.trigger"));
        env.setdefault("GOW3_CAPTURE_ALL_BUFFERS", "1");
    }
    if (orig(in, "UNCHARTED_GPU_CHECKPOINTS") == "1") env.setdefault("GOW3_GPU_CHECKPOINTS", "1");
    test_env_file(in, env, prints);
    frame_dumps(in, env, diagnostics, capture_dir, trigger);
    return env;
}

// Produces the full environment for the runtime process. Lines meant for the starter's log are appended to `prints`.
Env build(const Inputs &in, std::vector<std::string> &prints, std::string &capture_dir, std::string &trigger) {
    Env env = in.original;
    const std::string &exe = in.executable, KEY = upper(in.game_key);
    const bool u1 = exe == "eboot.bin", u2 = exe == "big2-ps4_Shipping.elf", u3 = exe == "big3-ps4_Shipping.elf";
    // Reward unlocks and extra-quality flags become GOW3_POKE entries. Their addresses only exist for update 1.02, so
    // older game versions get none of them.
    const bool rewards = orig(in, "UNCHARTED_UNLOCK_REWARDS", "0") == "1";
    std::vector<std::string> quality;
    auto q = quality_pokes().find(exe);
    for (const char *name : {"hires_shadows", "full_res_textures", "no_dof", "no_motion_blur"}) {
        if (orig(in, std::string("UNCHARTED_") + upper(name), "0") != "1" || q == quality_pokes().end()) continue;
        for (auto &kv : q->second) if (kv.first == name) { quality.push_back(name); break; }
    }
    auto fixes = fix_pokes().find(exe);
    if ((rewards || !quality.empty() || fixes != fix_pokes().end()) && !env.has("GOW3_POKE")) {
        if (game_version(in.game) >= "01.02") {
            std::vector<std::string> pokes;
            if (fixes != fix_pokes().end()) pokes = fixes->second;
            auto r = reward_pokes().find(exe);
            if (rewards && r != reward_pokes().end() && !r->second.empty()) {
                pokes.insert(pokes.end(), r->second.begin(), r->second.end());
                prints.push_back("Unlock all rewards: enabled");
            }
            for (const std::string &name : quality)
                for (auto &kv : q->second) if (kv.first == name) pokes.insert(pokes.end(), kv.second.begin(), kv.second.end());
            if (!quality.empty()) {
                std::string line = "Extra quality in use: ";
                for (size_t i = 0; i < quality.size(); ++i) line += (i ? ", " : "") + quality[i];
                prints.push_back(line);
            }
            if (!pokes.empty()) {
                std::string v;
                for (size_t i = 0; i < pokes.size(); ++i) v += (i ? "," : "") + pokes[i];
                env.set("GOW3_POKE", v);
            }
        } else if (rewards || !quality.empty()) {
            prints.push_back("Unlocked rewards and extra quality skipped: they require update 1.02");
        }
    }
    // EXPERIMENTAL -> Gameplay, the cheats and the game speeds: always passed (update 1.02); the live settings file
    // decides which are on (and the runtime holds a cheat in a game with multiplayer only with the cheat password's key)
    if (!env.has("GOW3_LIVE_POKE") && game_version(in.game) >= "01.02") {
        std::string v;
        if (auto lp = live_pokes().find(exe); lp != live_pokes().end())
            for (auto &[name, entries] : lp->second) add_switch(v, name, entries);
        if (auto c = cheats().find(exe); c != cheats().end())
            for (auto &[name, entries] : c->second) add_switch(v, "cheat_" + name, entries);
        if (auto s = game_speed_offsets().find(exe); s != game_speed_offsets().end()) add_speeds(v, s->second);
        if (!v.empty()) env.set("GOW3_LIVE_POKE", v);
    }
    texture_filtering(in, env, prints);
    // Diagnostics switch: covers the performance logging (frame, fault and wait statistics every 5 s, GPU checkpoints)
    // and the trigger files that can be poked while the game runs (capture, readback, DMA). Enabled by default; only
    // UNCHARTED_DIAGNOSTICS=0 from the launcher disables it.
    const bool diagnostics = env.get("UNCHARTED_DIAGNOSTICS", "1") != "0";
    // gow3 10 Dec 2026: the performance log's header (gow3_perf_log.h) names the game and the launcher version.
    env.setdefault("UNCHARTED_GAME", in.game_key);
    {
        std::string version;
        for (const std::string &file : {join(in.root, "VERSION"), join(join(in.root, "tools"), "VERSION")}) {
            if (version.empty() && exists(file) && read_file(file, version)) version = strip(version.substr(0, version.find('\n')));
        }
        if (!version.empty()) env.setdefault("UNCHARTED_LAUNCHER_VERSION", version);
    }
#ifdef _WIN32   // the MSYS2 CLANG64 runtime DLLs of a development build (Linux finds its libraries without this)
    env.set("PATH", join(norm(env.get("MSYS2_ROOT", "C:/msys64")), "clang64\\bin") + ";" + env.get("PATH", ""));
#endif
    // UNCHARTED_TEST_GPU_USER_DIR moves the GPU caches elsewhere, so a test can begin with no shader cache at all.
    std::string gpu_dir = env.get("UNCHARTED_TEST_GPU_USER_DIR");
    env.set("GOW3_GPU_USER_DIR", gpu_dir.empty() ? in.user : gpu_dir);
    std::string settings = join(in.user, "probe-" + in.game_key + ".ini");
    if (!exists(settings) && exists(join(in.user, "probe.ini")))   // one probe.ini used to serve all three games
#ifdef _WIN32
        CopyFileW(widen(join(in.user, "probe.ini")).c_str(), widen(settings).c_str(), FALSE);
#else
    {
        std::error_code ec;
        fs::copy_file(port::path_utf8(join(in.user, "probe.ini")), port::path_utf8(settings), fs::copy_options::overwrite_existing, ec);
    }
#endif
    // UNCHARTED_CONFIG_FILE points the runtime at a different settings file, for tests that must leave the player's
    // own file untouched.
    std::string config_file = orig(in, "UNCHARTED_CONFIG_FILE");
    env.set("GOW3_CONFIG", config_file.empty() ? settings : config_file);
    // An fps_limit of 0 (unlimited) or above 60 only works with the fast vblank, GOW3_VBLANK_HZ=0. A GOW3_VBLANK_HZ
    // that was already set is respected.
    if (!in.original.has("GOW3_VBLANK_HZ")) {
        bool found = false;
        std::string limit = ini_value(env.get("GOW3_CONFIG"), "fps_limit", found);
        if (!found) limit = "60";
        long long n = digits_only(limit) ? std::strtoll(limit.c_str(), nullptr, 10) : -1;   // clamps on overflow
        if (digits_only(limit) && (n == 0 || n > 60))
            env.set("GOW3_VBLANK_HZ", "0");
    }
    save_profile(in, env);
    const std::string *mt_value = in.original.find("UNCHARTED_MULTITHREADED_" + KEY);
    std::string multithreaded = mt_value ? *mt_value : "";
    bool have_mt = mt_value != nullptr;
    // Uncharted 1 follows the launcher's setting like the other two. It was forced to single-threaded rendering from
    // 18 Oct 2026 because some frames drew its guns flat grey with the threaded path (GitHub #23); that no longer
    // happens, and where one processor core is the limit the threaded path is much faster. UNCHARTED_U1_SINGLE_THREAD=1
    // still forces single-threaded rendering for it, should the grey weapons come back.
    if (u1 && have_mt && multithreaded == "1" && orig(in, "UNCHARTED_U1_SINGLE_THREAD") == "1") {
        prints.push_back("Multithreaded rendering off for Drake's Fortune (UNCHARTED_U1_SINGLE_THREAD=1)");
        multithreaded = "0";
    }
    // With threaded rendering a nested command buffer on a compute queue no longer waits for the draw pipe to empty
    // first (each packet in it is checked on its own instead); Uncharted 2 waited there thousands of times a second.
    // GOW3_SKIP_IB_DRAIN=0 turns it off again.
    if (have_mt && multithreaded == "1") env.set("GOW3_SKIP_IB_DRAIN", in.original.get("GOW3_SKIP_IB_DRAIN", "1"));
    // Uncharted 3 used to hang with threaded rendering (GitHub #51); the runtime fix landed 19 Oct 2026 and from
    // 21 Oct the launcher's setting is honoured again. In a demanding Cartagena scene it made the difference between
    // 53.7 FPS with 11 stalls (off) and 60 FPS with 1 (on). If GOW3_DRAW_PIPE or GOW3_VK_RECORD_THREAD is already set
    // (tests sometimes set just one of them), that value beats the launcher's setting.
    if (have_mt) {
        env.set("GOW3_DRAW_PIPE", in.original.get("GOW3_DRAW_PIPE", multithreaded));
        env.set("GOW3_VK_RECORD_THREAD", in.original.get("GOW3_VK_RECORD_THREAD", multithreaded));
    }
    // Per-game input settings from the Controls tab, forwarded unless the matching GOW3_* variable is already set.
    const char *const controls[][2] = {{"KEY_MAP", "GOW3_KEY_MAP"},       {"MOUSE_MAP", "GOW3_MOUSE_MAP"},
                                       {"MOUSE", "GOW3_MOUSE"},           {"MOUSE_SENS", "GOW3_MOUSE_SENS"},
                                       {"MOUSE_INVERT", "GOW3_MOUSE_INVERT"}, {"PROMPTS", "GOW3_PROMPTS"},
                                       {"PAD_MAP", "GOW3_PAD_MAP"}};
    for (auto &c : controls) {
        const std::string *v = in.original.find(std::string("UNCHARTED_") + c[0] + "_" + KEY);
        if (v && !in.original.has(c[1])) env.set(c[1], *v);
    }
    // Readback mode for Uncharted 2 and 3, set on 16 Oct. Mode 2 (asynchronous with no protection, the runtime's own
    // default) made Uncharted 3 crash inside a minute in the Cartagena museum, and in both games characters flew off
    // or NPCs dropped out of the sky. Mode 0 (block on every readback) was correct but cost Uncharted 2 about 20 FPS.
    // Mode 1 keeps readbacks asynchronous but read-protects fresh GPU data until it has arrived.
    if (u2 || u3) env.setdefault("GOW3_ASYNC_READBACK", "1");
    // Output of the 64-wide copy shader (cs 6a6422a9) is fetched at the end-of-pipe fence of the same frame. When it
    // arrived one frame late, NPCs hovered and Nate's feet went into the floor (Uncharted 2 on 16 Oct, Uncharted 3 on
    // 17 Oct), and in Uncharted 1 enemy grenades went off right in front of Drake (GitHub #6, 19 Oct).
    if (u1 || u2 || u3) env.setdefault("GOW3_COPY64_EOP_READBACK", "1");
    // While aiming, Uncharted 2 and 3 take the depth-of-field focus distance from a 1x1 render target written on the
    // GPU. Very small GPU-written images are therefore fetched at the end-of-pipe fence too (16 Oct for Uncharted 2,
    // 19 Oct for Uncharted 3). Uncharted 1 has no need for it and is left out.
    if (u2 || u3) env.setdefault("GOW3_TINY_IMAGE_READBACK", "1");
    // GitHub #140 (24 Oct): sunny areas in Uncharted 3 looked washed out. The game renders its bloom into mips 1 and 2
    // of a texture with 7 levels; GOW3_MIP_TARGETS=1 makes those draws land in the texture's own mip levels.
    // Uncharted 2's .ScreenSpaceSkydome (PS_CalculateSkydomeColor, ps f084b7f7) likewise renders all 7 mip levels (0..6)
    // of its pow2-padded 480x270 RGBA16F skydome reflection chain; without GOW3_MIP_TARGETS=1 mips 1..6 are rejected as
    // separate images and ground water puddles sample raw directional float16 data (purple or orange by viewing angle).
    if (u2 || u3) env.setdefault("GOW3_MIP_TARGETS", "1");
    // GitHub #161/#253 (2 Nov 2026): water in Uncharted 1 showed as flat dark green. Its reflection uses a depth
    // buffer that is cleared solely through HTILE, so clears on depth images that have been freed must survive.
    // Uncharted 2 since 25 Nov 2026: the multiplayer map The Temple (treasure-multi, a retail PS4 pak whose water
    // materials equal the PS3 ones) draws its planar-reflection pools flat black, the same engine and symptom
    // (u2mp/docs/PORT-RENDER.md, "The Temple: black water"). The 2 Nov runs showed no other change in Uncharted 2.
    // GOW3_HTILE_KEEP_CLEARS=0 in test-env.txt turns it off.
    if (u1 || u2) env.setdefault("GOW3_HTILE_KEEP_CLEARS", "1");
    // Console system language, from Advanced -> Language (handled in runtime_services.c). 1 means English (US).
    std::string language = strip(orig(in, "UNCHARTED_LANGUAGE"));
    if (digits_only(language)) env.setdefault("GOW3_LANGUAGE", language);
    // Speaker layout from the Advanced page: 2, 6 or 8 channels, or auto to follow the Windows playback device
    // (stereo, 5.1 or 7.1).
    std::string speakers = lower(strip(orig(in, "UNCHARTED_SPEAKERS")));
    if (speakers == "auto" || speakers == "2" || speakers == "6" || speakers == "8")
        env.setdefault("GOW3_AUDIO_SPEAKERS", speakers);
    const std::string render = std::to_string(in.render_w) + "x" + std::to_string(in.render_h);
    // Temporal anti-aliasing at the render resolution (picked in the in-game Image menu: TAA, FSR 3.1 or FSR 4 Native
    // AA, DLAA). Camera motion is taken from the camera velocity pass used by motion blur (shader f4b18264), and the
    // AA pass is inserted on the lit scene ahead of post processing (compute aec539f0). Setting
    // UNCHARTED_TEMPORAL_AA=0 disables all of this.
    if (orig(in, "UNCHARTED_TEMPORAL_AA", "1") == "0") {
        env.set("GOW3_UPSCALER", "none");
    } else {
        env.setdefault("GOW3_VELOCITY_PS", "f4b18264");
        env.setdefault("GOW3_UPSCALE_BEFORE_CS", "aec539f0");
        // Some full-screen pixel shaders reconstruct positions from the jittered depth, so they must be jittered as
        // well: the sun shadow pass (Supermedo/uncharted_pc #261), boat detail in Uncharted 1 and the London bar
        // surfaces in Uncharted 3.
        env.setdefault("GOW3_JITTER_PS", "f614041e,b2a42acf,1a08df2d");
        env.set("GOW3_SCENE_SIZE", render);
        upscaler_choice(in, env);
    }
    if (in.extra_mib) env.set("GOW3_DMEM_MB", std::to_string(5056 + in.extra_mib + 64));
    // Cutscene videos are 1080p, but the movie player expects frames at the render size. The decoder is told that size
    // and scales to it; without this, videos turn green and tiled at resolutions above 1080p.
    if (in.render_w != 1920 || in.render_h != 1080) env.set("GOW3_MOVIE_SIZE", render);
    // UNCHARTED_OUTPUT_RES (optionally suffixed _U1/_U2/_U3) = WxH, larger than the render size. The upscale happens at
    // the point where the completed frame is copied into the display buffer (pixel shader 749bbec9): first FSR 3.1,
    // FSR 4 or DLSS (or TAA, or no temporal step), then FSR 1 or plain bilinear scaling. The HUD is drawn on top
    // afterwards.
    std::string output = orig(in, "UNCHARTED_OUTPUT_RES_" + KEY);
    if (output.empty()) output = orig(in, "UNCHARTED_OUTPUT_RES");
    output = lower(output);
    if (output.find('x') == std::string::npos && (in.render_w != in.width || in.render_h != in.height)) {
        // The Uncharted 1 case where the chosen size is more than it can render: it renders at the smaller size and
        // the frame is scaled up to the chosen one, using FSR 1 when no temporal upscaler has been selected.
        output = std::to_string(in.width) + "x" + std::to_string(in.height);
        env.setdefault("GOW3_FSR1", "1");
    }
    if (output.find('x') != std::string::npos && orig(in, "UNCHARTED_TEMPORAL_AA", "1") != "0") {
        size_t x = output.find('x');
        std::string a = strip(output.substr(0, x)), b = strip(output.substr(x + 1));
        if (b.find('x') != std::string::npos || !digits_only(a) || !digits_only(b))
            throw Failure{"invalid output resolution: " + output};
        long long out_w = std::strtoll(a.c_str(), nullptr, 10), out_h = std::strtoll(b.c_str(), nullptr, 10);
        if (out_w > in.render_w || out_h > in.render_h) {
            env.set("GOW3_RENDER_RES", render);
            env.set("GOW3_OUTPUT_RES", std::to_string(out_w) + "x" + std::to_string(out_h));
            env.setdefault("GOW3_UI_COMPOSITE_PS", "749bbec9");
            // Last tonemap draw of the frame. Uncharted 3 renders prompts tied to world positions into the same target
            // after that draw, so the upscale is placed at the draw that follows it.
            env.setdefault("GOW3_UI_TONEMAP_PS", "484cdbf5");
            prints.push_back("Output upscaled: " + render + " -> " + std::to_string(out_w) + "x" + std::to_string(out_h));
        }
    }
    std::string pad_file = join(in.user, "probe-pad.txt");
    write_file(pad_file, "");
    env.set("GOW3_PAD_FILE", pad_file);
    // Unless a choice was made earlier, render single-threaded; the upstream runtime would otherwise switch these
    // concurrency features on.
    env.setdefault("GOW3_DRAW_PIPE", "0");
    env.setdefault("GOW3_VK_RECORD_THREAD", "0");
    env.setdefault("GOW3_NATIVE_TSC", "1");
    // Frame capture trigger: put a pass count such as 600 in capture.trigger and a capture is written to
    // analysis/uncharted-user/captures. The capture lists the buffer addresses of every draw and dispatch.
    if (diagnostics) {
        env.setdefault("GOW3_CAPTURE_TRIGGER", join(in.user, "capture.trigger"));
        env.setdefault("GOW3_CAPTURE_ALL_BUFFERS", "1");
    }
    // If a file named precise-readbacks exists in analysis/uncharted-user, the game starts with precise readbacks.
    if (exists(join(in.user, "precise-readbacks"))) {
        env.setdefault("GOW3_READBACKS", "2");
        prints.push_back("Precise readbacks on (found analysis/uncharted-user/precise-readbacks)");
    }
    test_env_file(in, env, prints);
    // readback.trigger controls copying GPU-written constants back into guest memory for the SRT walker. It accepts
    // "auto", "off", or a hex range "<lo> <hi>" for a single copy. GOW3_SYNC_GPU_CONSTANTS=1 has it running from start.
    if (diagnostics) env.setdefault("GOW3_READBACK_TRIGGER", join(in.user, "readback.trigger"));
    // Fix for the grey world, confirmed 14 October 2026: after every submission, constants the GPU wrote are copied
    // back into guest memory.
    env.setdefault("GOW3_SYNC_GPU_CONSTANTS", "1");
    // Since 18 Oct Uncharted 1 compiles shaders in the background like the other two games; compiling synchronously
    // stalled it for 1 to 2.4 s whenever a new area loaded (Ryzen laptop). UNCHARTED_U1_SYNC_SHADERS=1 goes back to
    // synchronous compilation.
    if (u1 && orig(in, "UNCHARTED_U1_SYNC_SHADERS") == "1") env.setdefault("GOW3_ASYNC_SHADERS", "0");
    // Statistics logged every 5 s: how many faults and how long they took, the busiest guest instructions and memory
    // windows, flip rate and frame time spread, GPU-thread compile time, and a breakdown of any frame slower than 40 ms.
    // dma.trigger switches the DMA sync mode while the game runs.
    if (diagnostics) {
        env.setdefault("GOW3_FAULT_STATS", "1");
        env.setdefault("GOW3_FRAME_STATS", "1");
        env.setdefault("GOW3_DMA_TRIGGER", join(in.user, "dma.trigger"));
    }
    // Shaders that read memory directly (tiled lighting, and the shadow cascade loads for hair, cobwebs and
    // characters): only the 256 KiB windows around guest addresses found in their user data are made resident and
    // up to date, rather than uploading every resident range the CPU has dirtied.
    env.setdefault("GOW3_DMA_SYNC", "pointers 256");
    // Adds a per-caller breakdown of scheduler waits on the GPU to the frame statistics.
    if (diagnostics) env.setdefault("GOW3_PERF_DIAG", "1");
    // The tiled lighting compute shader (0x43b8ee5e) indexes per-light records with a value it computes on the GPU,
    // so the GPU fetches those records from guest memory itself.
    env.setdefault("GOW3_DIRECT_MEMORY_ACCESS", "1");
    // GPU checkpoints record which draw was running when the device was lost. They take about 2% of the GPU command
    // thread, so they are only enabled when UNCHARTED_GPU_CHECKPOINTS=1 asks for them.
    if (orig(in, "UNCHARTED_GPU_CHECKPOINTS") == "1") env.setdefault("GOW3_GPU_CHECKPOINTS", "1");
    // The pipeline cache saves recompiling all shaders on every launch. Turn it off with GOW3_PIPELINE_CACHE=0 while
    // testing changes to the shader recompiler.
    env.setdefault("GOW3_PIPELINE_CACHE", "1");
    // Pipeline binaries are off since 24 Oct 2026. With them Uncharted 2 needed 15.5 GB of RAM against 7.0 GB without,
    // and took 40 s rather than 9.6 s to load its pipelines. A test-env.txt line GOW3_PIPELINE_BINARIES=1 brings them
    // back.
    env.setdefault("GOW3_PIPELINE_BINARIES", "0");
    if (env.get("GOW3_PIPELINE_BINARIES") == "0") remove_pipeline_binaries(join(env.get("GOW3_GPU_USER_DIR"), "cache"));
    env.set("GOW3_TOGGLE_FILE", join(in.user, "disabled-optimizations.txt"));
    env.set("GOW3_LOADEXEC_FILE", in.loadexec);
    frame_dumps(in, env, diagnostics, capture_dir, trigger);
    return env;
}

const Value *field(const Value &v, const char *k) { return v.get(k); }
std::string text_of(const Value &v, const char *k) {
    const Value *f = v.get(k);
    return f && f->kind == Value::String ? f->s : "";
}
long long int_of(const Value &v, const char *k) {
    const Value *f = v.get(k);
    return f && f->kind == Value::Int ? f->i : 0;
}

}  // namespace

extern "C" {

// Computes the runtime's environment.
// inputs_json: {env: [[name, value], ...] taken from the starter process, executable, game_key, game (game folder),
//               user, out, root, loadexec, render: [w, h], size: [w, h], extra_mib, capture}
// out on success: {env: [[name, value], ...], print: [log lines], capture: dir, trigger: file}
// Returns 0 on success, 1 on failure (with the reason in out).
UN_API int un_runtime_env(const char *inputs_json, char *out, int cap) {
    Value in_json;
    if (!json::parse(inputs_json ? inputs_json : "", in_json) || !in_json.is_object()) return give("bad inputs", out, cap) < 0 ? -12 : 1;
    Inputs in;
    if (const Value *e = field(in_json, "env"))
        for (const Value &kv : e->items)
            if (kv.items.size() == 2) in.original.items.push_back({kv.items[0].s, kv.items[1].s});
    in.executable = text_of(in_json, "executable");
    in.game_key = text_of(in_json, "game_key");
    in.game = text_of(in_json, "game");
    in.user = text_of(in_json, "user");
    in.out = text_of(in_json, "out");
    in.root = text_of(in_json, "root");
    in.loadexec = text_of(in_json, "loadexec");
    if (const Value *r = field(in_json, "render"); r && r->items.size() == 2) { in.render_w = (int)r->items[0].i; in.render_h = (int)r->items[1].i; }
    if (const Value *s = field(in_json, "size"); s && s->items.size() == 2) { in.width = (int)s->items[0].i; in.height = (int)s->items[1].i; }
    in.extra_mib = int_of(in_json, "extra_mib");
    if (const Value *c = field(in_json, "capture")) in.capture = c->kind == Value::Bool && c->b;
    std::vector<std::string> prints;
    std::string capture_dir, trigger;
    try {
        Env env = in.game_key == "tlou" ? build_tlou(in, prints, capture_dir, trigger) : build(in, prints, capture_dir, trigger);
        Value result = Value::object(), list, lines;
        list.kind = Value::Array;
        lines.kind = Value::Array;
        for (auto &kv : env.items) {
            Value pair;
            pair.kind = Value::Array;
            pair.items = {Value::text(kv.first), Value::text(kv.second)};
            list.items.push_back(pair);
        }
        for (auto &p : prints) lines.items.push_back(Value::text(p));
        result.set("env", list);
        result.set("print", lines);
        result.set("capture", Value::text(capture_dir));
        result.set("trigger", Value::text(trigger));
        return give(json::dump(result), out, cap);
    } catch (const Failure &f) {
        int status = give(f.message, out, cap);
        return status < 0 ? status : 1;
    }
}

}  // extern "C"
