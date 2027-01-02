// core.cpp - the launcher itself, part of uncharted_native.dll: its settings, the window's model (game cards, tabs,
// status line, PLAY, the update banner), every action, PLAY and the running game, the launcher's own updates, the
// online section and the multiplayer imports. The Qt window (launcher-qt) runs it in its own process and talks to it
// with JSON messages:
//
//   un_core_open(root, args_json)        once; args: {"direct": "u1" | "u2" | "u3" | "tlou" | null} (--play: the game starts
//                                        at once and the launcher ends with it)
//   un_core_send(message_json, out, cap) one request ({"op": ...}: model, config, ini, game_setting, ini_all, call, act,
//                                        game, playgame, tab, play, update, answer, close); out: a JSON array of
//                                        the replies and events it caused ({"re": "model", ...}, {"ev": "dialog", ...},
//                                        {"ev": "closed"})
//   un_core_tick(out, cap)               about every 50 ms: the events the timers caused (the game's output, the
//                                        imports, the update, the online section)
//   un_core_close()                      the window is gone: the online library ends (after a linked game)
// Dialogs: an {"ev": "dialog", "dialog": id, "kind", "title", "message", ...} event; the window answers with
// {"op": "answer", "dialog": id, "value"} and the action goes on from there. Slow work (the Uncharted 2 menu overlay, the
// recipe fingerprints, the graphics card) runs in threads and goes on at the next tick. The multiplayer importers are C++
// programs the launcher starts (u3mp\bin\u3import.exe, u2mp\bin\u2import.exe).
#include "native.h"
#include "json.h"
#include "log_history.h"
#include "port.h"
#include "ps3titles.h"   // the PS3 releases' installs in dev_hdd0/game (Uncharted 2 and 3 DLC)
#include "known_builds.h"   // the PS3 programs the multiplayer import reads, by their byte counts
#include "ps3.h"   // EBOOT.BIN decrypted and PS3 packages installed by the launcher itself (keys: RPCS3's key files)
#include "ps3updates.h"   // the PS3 title updates on Sony's update server
#include "sha1.h"   // the update packages' SHA-1
#include "web.h"   // RPCS3's key files and the update packages downloaded
#include "sha256.h"   // the server set id of the DNS (u3_server_list)
#include "../../u3mp/online-source/reloaded_server.h"   // the one community server
#include "cheat_lock.h"   // the cheat password (CHEATS)
#include "trophies.h"   // TROPHIES: the three games' trophies, their pictures and the reset

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#else
#include <cwctype>
#include <filesystem>
extern char **environ;
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern "C" {
UN_API int un_controls(const char *what, const char *in_json, char *out, int cap);
UN_API int un_gpu_recommendation(const un_path_char *logs, char *out, int cap);
UN_API int un_gpu_query(const char *what, const char *name, int integrated, char *out, int cap);
UN_API int un_machine_specs(const un_path_char *logs, char *out, int cap);
UN_API int un_perf_measure(const un_path_char *log, char *out, int cap);
UN_API int un_play_env(const char *config_json, const un_path_char *user_dir, char *out, int cap);
UN_API int un_u3_session_value(const un_path_char *data_dir, const un_path_char *eboots, const un_path_char *image);
UN_API int un_play_start(const char *request_json, char *out, int cap);
UN_API int un_play_poll(char *out, int cap);
UN_API int un_play_stop(void);
UN_API int un_play_questions(const char *state_json, char *out, int cap);
UN_API int un_play_end(const char *state_json, char *out, int cap);
UN_API int un_action(const char *request_json, char *out, int cap);
UN_API int un_action_poll(char *out, int cap);
UN_API int un_updates(const char *request_json, char *out, int cap);
UN_API int un_update_notes(int count, int timeout, char *out, int cap);
UN_API void un_update_cleanup(const un_path_char *root);
UN_API int un_shortcuts(const un_path_char *root, const char *request_json, char *out, int cap);
UN_API int un_check_game_files(const un_path_char *root, const un_path_char *game, char *out, int cap);
UN_API int un_check_tlou_files(const un_path_char *root, const un_path_char *game, char *out, int cap);
UN_API int un_dns_probe(const char *ipv4, int timeout_ms);
UN_API int un_game_update(const char *what, const un_path_char *root, const char *args_json, char *out, int cap);
#ifndef _WIN32
UN_API int un_menu_entry(const un_path_char *root, const un_path_char *user_dir);
UN_API int un_appimage_offer(const char *data, const char *user_dir, char *out, int cap);
UN_API int un_appimage_install(const char *user_dir, int yes, char *out, int cap);
UN_API int un_appimage_takeover(const char *data, const char *folder, char *out, int cap);
#endif
}

namespace {

using json::Value;

const char *const APP_TITLE = "UCMR";
const char *const GAME_KEYS[] = {"u1", "u2", "u3", "tlou"};

// ------------------------------------------------------------------------------------------------ helpers

int give(const std::string &s, char *out, int cap) {
    if ((int)s.size() + 1 > cap) return -(int)(s.size() + 1);
    std::memcpy(out, s.c_str(), s.size() + 1);
    return 0;
}

#ifdef _WIN32
// a started program (the imports, the online program); Linux: a port::Child made by new, freed by close_process
using ProcessHandle = HANDLE;
#else
using ProcessHandle = void *;
#endif

#ifdef _WIN32
std::wstring wide(const std::string &s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
std::string utf8(const std::wstring &w) {
    if (w.empty()) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

long long now_ms() { return (long long)GetTickCount64(); }
double unix_now() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const unsigned long long t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (double)(long long)(t - 116444736000000000ull) / 1e7;
}

bool exists(const std::string &p) { return GetFileAttributesW(wide(p).c_str()) != INVALID_FILE_ATTRIBUTES; }
bool is_file(const std::string &p) {
    const DWORD a = GetFileAttributesW(wide(p).c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
bool is_dir(const std::string &p) {
    const DWORD a = GetFileAttributesW(wide(p).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
long long mtime_of(const std::string &p) {   // -1: none
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(wide(p).c_str(), GetFileExInfoStandard, &a)) return -1;
    return (long long)(((unsigned long long)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime);
}
long long size_of_file(const std::string &p) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(wide(p).c_str(), GetFileExInfoStandard, &a)) return -1;
    return (long long)(((unsigned long long)a.nFileSizeHigh << 32) | a.nFileSizeLow);
}
std::string read_file(const std::string &p, long long from = 0) {
    HANDLE h = CreateFileW(wide(p).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "";
    LARGE_INTEGER at;
    at.QuadPart = from;
    SetFilePointerEx(h, at, nullptr, FILE_BEGIN);
    std::string data;
    char buf[1 << 16];
    DWORD got = 0;
    while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got) data.append(buf, got);
    CloseHandle(h);
    return data;
}
const char *const SEP = "\\";
#else
namespace fs = std::filesystem;
std::wstring wide(const std::string &s) { return port::wide(s); }
std::string utf8(const std::wstring &w) { return port::utf8(w); }

long long now_ms() { return port::now_ms(); }
double unix_now() {
    using namespace std::chrono;
    return (double)duration_cast<microseconds>(system_clock::now().time_since_epoch()).count() / 1e6;
}

bool exists(const std::string &p) {
    std::error_code ec;
    return fs::exists(port::path_utf8(p), ec);
}
bool is_file(const std::string &p) {
    std::error_code ec;
    return fs::exists(port::path_utf8(p), ec) && !fs::is_directory(port::path_utf8(p), ec);
}
bool is_dir(const std::string &p) {
    std::error_code ec;
    return fs::is_directory(port::path_utf8(p), ec);
}
long long mtime_of(const std::string &p) {   // -1: none; only compared with itself
    std::error_code ec;
    const auto t = fs::last_write_time(port::path_utf8(p), ec);
    return ec ? -1 : (long long)t.time_since_epoch().count();
}
long long size_of_file(const std::string &p) {
    std::error_code ec;
    const auto n = fs::file_size(port::path_utf8(p), ec);
    return ec ? -1 : (long long)n;
}
std::string read_file(const std::string &p, long long from = 0) {
    std::string data;
    std::vector<uint8_t> part;
    if (!port::read_part(port::path_utf8(p), from, (long long)1 << 40, part)) return "";
    return std::string(part.begin(), part.end());
}
const char *const SEP = "/";
#endif
std::string join(const std::string &a, const std::string &b) {
    if (a.empty()) return b;
    return a + (a.back() == '\\' || a.back() == '/' ? "" : SEP) + b;
}
std::string parent_of(std::string p) {
    while (p.size() > 3 && (p.back() == '\\' || p.back() == '/')) p.pop_back();
    const size_t cut = p.find_last_of("\\/");
    if (cut == std::string::npos) return p;
    return cut <= 2 && p.size() > 1 && p[1] == ':' ? p.substr(0, cut + 1) : p.substr(0, cut);
}
// Path(text) as Python shows it: the system's separator (Windows "\", Linux and macOS "/"), no trailing separator.
// Linux and macOS: these paths also go to other programs (the imports' arguments, the runtime's overlay folders), which
// take them as they are, so a "\" left in them named a folder that does not exist (Uncharted 2's converted maps were
// not laid over the game).
std::string as_path(std::string p) {
#ifdef _WIN32
    for (auto &c : p) if (c == '/') c = '\\';
    while (p.size() > 3 && p.back() == '\\') p.pop_back();
#else
    for (auto &c : p) if (c == '\\') c = '/';
    while (p.size() > 1 && p.back() == '/') p.pop_back();
#endif
    return p;
}
std::string lower(std::string s) {
    for (auto &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}
std::string strip(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return s.substr(a, b - a);
}
std::vector<std::string> lines_of(const std::string &t) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at < t.size()) {
        size_t end = t.find_first_of("\r\n", at);
        if (end == std::string::npos) end = t.size();
        out.push_back(t.substr(at, end - at));
        at = end + (t.compare(end, 2, "\r\n") == 0 ? 2 : 1);
    }
    return out;
}

std::string text(const Value *v) { return v && v->kind == Value::String ? v->s : ""; }
std::string text(const Value &v, const char *key) { return text(v.get(key)); }
bool truthy(const Value *v) { return v && v->truthy(); }
Value array() { Value a; a.kind = Value::Array; return a; }
Value pair(const std::string &a, const std::string &b) { Value p = array(); p.items = {Value::text(a), Value::text(b)}; return p; }

// a call of the DLL's text convention: (status, text)
template <typename Call> std::pair<int, std::string> text_call(Call call, int room = 1 << 16) {
    std::string out(room, '\0');
    int status = call(&out[0], (int)out.size());
    if (status < 0) {
        out.assign(-status, '\0');
        status = call(&out[0], (int)out.size());
    }
    out.resize(std::strlen(out.c_str()));
    return {status, out};
}
Value json_call(int (*fn)(const char *, char *, int), const Value &request) {
    const std::string r = json::dump(request, false);
    auto t = text_call([&](char *o, int c) { return fn(r.c_str(), o, c); });
    Value v;
    if (t.first != 0 || !json::parse(t.second, v)) return Value::null();
    return v;
}

std::string sys(const char *what, const std::string &arg = "") {
    const port::arg_string a = port::arg(arg);
    auto t = text_call([&](char *o, int c) { return un_system(what, a.c_str(), o, c); }, 1 << 12);
    return t.first == 0 ? t.second : "";
}
bool is_game_dir(const std::string &folder) { return !folder.empty() && sys("is_game_dir", folder) == "1"; }

Value controls(const char *what, const Value &in) {
    const std::string r = json::dump(in, false);
    auto t = text_call([&](char *o, int c) { return un_controls(what, r.c_str(), o, c); });
    Value v;
    json::parse(t.second, v);
    return v;
}

std::string fixed(double v, int digits) {
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", digits, v);
    return b;
}

// ------------------------------------------------------------------------------------------------ processes

#ifdef _WIN32
std::wstring quote_arg(const std::wstring &a) {   // the C runtime's command line rules
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring q = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { ++slashes; continue; }
        if (c == L'"') { q.append(slashes * 2 + 1, L'\\'); q += c; slashes = 0; continue; }
        q.append(slashes, L'\\');
        slashes = 0;
        q += c;
    }
    q.append(slashes * 2, L'\\');
    return q + L"\"";
}
std::wstring command_line(const std::vector<std::string> &args) {
    std::wstring line;
    for (auto &a : args) line += (line.empty() ? L"" : L" ") + quote_arg(wide(a));
    return line;
}

// the process's environment with these changes (value null: removed)
std::vector<wchar_t> environment(const std::vector<std::pair<std::string, Value>> &changes) {
    std::map<std::wstring, std::pair<std::wstring, std::wstring>> vars;   // upper name -> (name, value)
    wchar_t *block = GetEnvironmentStringsW();
    for (wchar_t *p = block; p && *p; p += wcslen(p) + 1) {
        std::wstring entry = p;
        const size_t eq = entry.find(L'=', 1);
        if (eq == std::wstring::npos) continue;
        std::wstring name = entry.substr(0, eq), upper = name;
        for (auto &c : upper) c = (wchar_t)towupper(c);
        vars[upper] = {name, entry.substr(eq + 1)};
    }
    if (block) FreeEnvironmentStringsW(block);
    for (auto &c : changes) {
        std::wstring name = wide(c.first), upper = name;
        for (auto &ch : upper) ch = (wchar_t)towupper(ch);
        if (c.second.kind == Value::Null) vars.erase(upper);
        else vars[upper] = {name, wide(c.second.kind == Value::String ? c.second.s : json::dump(c.second, false))};
    }
    std::vector<wchar_t> out;
    for (auto &v : vars) {
        const std::wstring e = v.second.first + L"=" + v.second.second;
        out.insert(out.end(), e.begin(), e.end());
        out.push_back(0);
    }
    out.push_back(0);
    return out;
}

// runs a program without a window and returns (exit code, its output); -1 when it could not start or timed out
std::pair<int, std::string> run(const std::vector<std::string> &args, int timeout_ms, const std::string &cwd = "",
                                const std::vector<std::pair<std::string, Value>> &env_changes = {}) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE read_end = nullptr, write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &sa, 0)) return {-1, ""};
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_end;
    si.hStdError = write_end;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    std::wstring line = command_line(args);
    std::vector<wchar_t> buf(line.begin(), line.end());
    buf.push_back(0);
    std::vector<wchar_t> env = environment(env_changes);
    const std::wstring dir = wide(cwd);
    const BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                   env.data(), cwd.empty() ? nullptr : dir.c_str(), &si, &pi);
    CloseHandle(write_end);
    if (!ok) {
        CloseHandle(read_end);
        return {-1, ""};
    }
    std::string output;
    std::thread reader([&]() {
        char chunk[4096];
        DWORD got = 0;
        while (ReadFile(read_end, chunk, sizeof chunk, &got, nullptr) && got) output.append(chunk, got);
    });
    const bool done = WaitForSingleObject(pi.hProcess, (DWORD)timeout_ms) == WAIT_OBJECT_0;
    if (!done) TerminateProcess(pi.hProcess, 1);
    reader.join();
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(read_end);
    return {done ? (int)code : -1, output};
}

// a background program whose output goes to a file (the imports); its process handle, or null with the reason
HANDLE spawn_logged(const std::vector<std::string> &args, const std::string &cwd, const std::string &log, bool append,
                    std::string &error) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    if (!append) keep_log_history(std::filesystem::path(wide(log)));   // the earlier runs' logs stay LOG_DAYS days
    HANDLE file = CreateFileW(wide(log).c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              &sa, append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        error = "[WinError " + std::to_string(GetLastError()) + "] could not open " + log;
        return nullptr;
    }
    HANDLE null_in = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = file;
    si.hStdError = file;
    si.hStdInput = null_in;
    PROCESS_INFORMATION pi{};
    std::wstring line = command_line(args);
    std::vector<wchar_t> buf(line.begin(), line.end());
    buf.push_back(0);
    std::vector<wchar_t> env = environment({{"PYTHONIOENCODING", Value::text("utf-8")}});
    const std::wstring dir = wide(cwd);
    // below normal priority: an import never slows a running game down
    const BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | BELOW_NORMAL_PRIORITY_CLASS, env.data(),
                                   dir.c_str(), &si, &pi);
    const DWORD why = GetLastError();
    CloseHandle(file);
    if (null_in != INVALID_HANDLE_VALUE) CloseHandle(null_in);
    if (!ok) {
        error = "[WinError " + std::to_string(why) + "] could not start " + args[0];
        return nullptr;
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

bool process_running(HANDLE h) { return h && WaitForSingleObject(h, 0) == WAIT_TIMEOUT; }
void close_process(HANDLE h) { CloseHandle(h); }
long long process_id(HANDLE h) { return (long long)GetProcessId(h); }
int exit_code_of(HANDLE h) {   // 0 when unknown
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    return (int)code;
}
#else
// the process's environment with these changes (value null: removed), in the Windows body's layout; names are
// case-sensitive here
std::vector<wchar_t> environment(const std::vector<std::pair<std::string, Value>> &changes) {
    std::map<std::string, std::string> vars;
    for (char **p = environ; p && *p; ++p) {
        const std::string entry = *p;
        const size_t eq = entry.find('=', 1);
        if (eq != std::string::npos) vars[entry.substr(0, eq)] = entry.substr(eq + 1);
    }
    for (auto &c : changes) {
        if (c.second.kind == Value::Null) vars.erase(c.first);
        else vars[c.first] = c.second.kind == Value::String ? c.second.s : json::dump(c.second, false);
    }
    std::vector<wchar_t> out;
    for (auto &v : vars) {
        const std::wstring e = port::wide(v.first + "=" + v.second);
        out.insert(out.end(), e.begin(), e.end());
        out.push_back(0);
    }
    out.push_back(0);
    return out;
}

// the environment() block as the "NAME=value" lines port::spawn takes
std::vector<std::string> environment_lines(const std::vector<std::pair<std::string, Value>> &changes) {
    std::vector<std::string> lines;
    const std::vector<wchar_t> block = environment(changes);
    for (const wchar_t *p = block.data(); *p; p += wcslen(p) + 1) lines.push_back(port::utf8(std::wstring(p)));
    return lines;
}

// runs a program and returns (exit code, its output); -1 when it could not start or timed out
std::pair<int, std::string> run(const std::vector<std::string> &args, int timeout_ms, const std::string &cwd = "",
                                const std::vector<std::pair<std::string, Value>> &env_changes = {}) {
    port::Spawn s;
    s.argv = args;
    s.cwd = cwd;
    s.set_env = true;
    s.env = environment_lines(env_changes);
    s.out = port::Spawn::pipe;
    port::Child child;
    std::string error;
    if (!port::spawn(s, child, error)) return {-1, ""};
    std::string output;
    std::thread reader([&]() {
        char chunk[4096];
        long got;
        while ((got = port::read_some(child.out, chunk, sizeof chunk, -1)) > 0) output.append(chunk, (size_t)got);
    });
    const int code = port::wait(child, timeout_ms);
    const bool done = child.done;
    if (!done) port::kill(child);   // its pipe closes with it, which ends the reader
    reader.join();
    port::close(child);
    return {done ? code : -1, output};
}

// a background program whose output goes to a file (the imports); its process, or null with the reason
ProcessHandle spawn_logged(const std::vector<std::string> &args, const std::string &cwd, const std::string &log, bool append,
                           std::string &error) {
    if (!append) keep_log_history(port::path_utf8(log));   // the earlier runs' logs stay LOG_DAYS days
    port::Spawn s;
    s.argv = args;
    s.cwd = cwd;
    s.set_env = true;
    s.env = environment_lines({{"PYTHONIOENCODING", Value::text("utf-8")}});
    s.out = port::Spawn::file;
    s.out_file = port::path_utf8(log).string();
    s.append = append;
    s.low_priority = true;   // an import never slows a running game down
    auto *child = new port::Child;
    if (!port::spawn(s, *child, error)) {
        delete child;
        return nullptr;
    }
    return child;
}

bool process_running(ProcessHandle h) { return h && port::running(*(port::Child *)h); }
void close_process(ProcessHandle h) {   // reaps an ended process; one still running is left alone
    if (!h) return;
    auto *child = (port::Child *)h;
    port::running(*child);
    port::close(*child);
    delete child;
}
long long process_id(ProcessHandle h) { return h ? (long long)((port::Child *)h)->pid : 0; }
int exit_code_of(ProcessHandle h) {   // 0 when unknown
    if (!h) return 0;
    auto *child = (port::Child *)h;
    port::running(*child);
    return child->done && child->code >= 0 ? child->code : 0;
}
#endif
bool pid_alive(const Value *pid, const char *program) {   // program: the importer that wrote the id ("u3import")
    if (!pid) return false;
    long long n = pid->kind == Value::Int ? pid->i : pid->kind == Value::String ? std::atoll(pid->s.c_str()) : 0;
    return n > 0 && un_pid_alive((unsigned long)n, program);
}
void kill_tree(long long pid) {
#ifdef _WIN32
    run({"taskkill", "/PID", std::to_string(pid), "/T", "/F"}, 15000);
#else
    port::kill_tree(pid);
#endif
}

}  // namespace

namespace {

// ------------------------------------------------------------------------------------------------ the launcher's state

struct Import {                       // one multiplayer import (Uncharted 3's or 2's)
    ProcessHandle proc = nullptr;     // started here
    std::string automatic;            // why the launcher started it (an update), else ""
    long long log_pos = 0;
    double n = 0, total = 0;          // the progress bar
    std::string step;                 // the current step's line
    long long steps_n = 1, steps_total = 1;
    bool polled = false;
    // Uncharted 3: the update's preparation before its first step ("prepare" events: linking or copying the current
    // files, deleting an unfinished update), shown as PREPARING THE UPDATE
    std::string prep;
    double prep_n = 0, prep_total = 0;
    // an automatic update that is due but did not start: why ("" when it was not refused, e.g. a launcher update stopped
    // it), and that it is tried again (retry_update)
    std::string wait;
    bool retry = false;
    int retry_in = 0;
};

using Fn = std::function<void()>;
using Answer = std::function<void(const Value &)>;

struct Core {
    bool open = false, closing = false;
    std::string root, data, user_dir, u3mp_dir, u2mp_dir, config_file, prefix_file;   // root: the code; data: written (port.h data_root)
    bool wine = false;
    Value config = Value::object(), ini = Value::object(), games = array(), ini_defaults = Value::object();
    std::string direct;
    std::string tab = "setup";
    std::string status, detail;
    std::string gpu_name, recommended;
    Value screen = Value::object();   // the window's screen: {"w", "h" (pixels), "hz"}
    Value specs = Value::object();    // this PC for Auto setup (detect_specs); empty until looked at
    std::atomic<bool> gpu_looking{false};   // the GPU list runs in the background (start); closing waits for it
    long long ini_seen = -2;
    // the game
    bool playing = false, stopping = false, game_started = false;
    bool preparing = false;   // PLAY was pressed: the game's files are made in the background, then it starts (play)
    double started_at = 0;
    long long last_output = 0;
    int poll_count = 0;
    // the launcher's update, TOOLS' lines
    std::string update_button;
    bool update_shown = false;
    std::string newer;   // a newer launcher release that is out and not installed ("" none): no multiplayer until then
    bool hold_imports = false;   // the launcher's own update goes first (updates.cpp "hold_imports")
    Value update_view;
    Value appimage = Value::object();   // what the AppImage's first start asks (appimage.cpp un_appimage_offer)
    std::string progress_game_dir, progress_update;
    // the imports
    Import u3, u2;
    std::string u3_block, u2_block;
    std::string cheat_typed;   // the cheat password as typed on CHEATS, until Unlock checks it (never saved)
    bool banner = false;
    std::string u3_shipped, u2_shipped;
    bool u3_shipped_known = false, u2_shipped_known = false;
    Value release;
    bool release_read = false;
    // the online library (online/u3_online.dll, when the package has it), loaded into this process
    bool online = false;
    char *(*online_call)(const char *) = nullptr;
    void (*online_free)(char *) = nullptr;
    void (*online_end)(void) = nullptr;
    long long online_next = 0;
    // dialogs, timers, background work
    int next_dialog = 1;
    std::map<int, Answer> waiting;
    std::vector<Value> out;
    std::string last_model;
    struct Timer { long long at; Fn fn; };
    std::vector<Timer> timers;
    std::mutex done_lock;
    std::deque<Fn> done;
};
Core g;

void emit(Value v) { g.out.push_back(std::move(v)); }
void after(long long ms, Fn fn) { g.timers.push_back({now_ms() + ms, std::move(fn)}); }

// work in a thread; `then` runs on the launcher's own thread at the next tick
template <typename Work> void background(Work work, std::function<void()> then) {
    std::thread([work, then]() mutable {
        work();
        std::lock_guard<std::mutex> l(g.done_lock);
        g.done.push_back(then);
    }).detach();
}

// a message box: info | warning | error (answer ignored) or yesno | okcancel | retrycancel (answer: true / false)
void ask(const char *kind, const std::string &message, Answer then = nullptr) {
    const int id = g.next_dialog++;
    Value e = Value::object();
    e.set("ev", Value::text("dialog"));
    e.set("dialog", Value::integer(id));
    e.set("kind", Value::text(kind));
    e.set("title", Value::text(APP_TITLE));
    e.set("message", Value::text(message));
    e.set("detail", Value::text(""));
    emit(std::move(e));
    g.waiting[id] = then ? then : [](const Value &) {};
}
void tell(const char *kind, const std::string &message) { ask(kind, message); }

// a file or folder dialog (kind: directory | open); the answer is the path, "" when cancelled
void ask_path(const char *kind, const std::string &title, const std::string &initialdir, const Value &filetypes, Answer then) {
    const int id = g.next_dialog++;
    std::string filter;
    for (auto &t : filetypes.items)
        if (t.items.size() == 2) filter += (filter.empty() ? "" : ";;") + t.items[0].s + " (" + t.items[1].s + ")";
    Value e = Value::object();
    e.set("ev", Value::text("dialog"));
    e.set("dialog", Value::integer(id));
    e.set("kind", Value::text(kind));
    e.set("title", Value::text(title));
    e.set("initialdir", Value::text(initialdir));
    e.set("initialfile", Value::text(""));
    e.set("filetypes", Value::text(filter));
    emit(std::move(e));
    g.waiting[id] = then;
}

void set_status(const std::string &text, const std::string *detail = nullptr) {
    g.status = text;
    if (detail) g.detail = *detail;
}
void set_status(const std::string &text, const std::string &detail) { set_status(text, &detail); }

// ------------------------------------------------------------------------------------------------ settings

// the settings file all installs shared before GitHub #47; only read once, to seed an install's own file
std::string appdata_file() {
#ifndef _WIN32
    // no install before GitHub #47 ran on Linux: a path that is never there
    std::string base;
    if (!port::env("XDG_CONFIG_HOME", base) || base.empty()) {
        port::env("HOME", base);
        base = join(base.empty() ? "." : base, ".config");
    }
    return join(join(base, "Uncharted Launcher"), "launcher.json");
#else
    wchar_t buf[32768];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, 32768);
    std::string base = n && n < 32768 ? utf8(std::wstring(buf, n)) : "";
    if (base.empty()) {
        n = GetEnvironmentVariableW(L"USERPROFILE", buf, 32768);
        base = n && n < 32768 ? utf8(std::wstring(buf, n)) : ".";
    }
    return join(join(base, "Uncharted Launcher"), "launcher.json");
#endif
}

bool write_text_file(const std::string &path, const std::string &text);

// Multiplayer -> Voice chat of both games, also for a game that already runs: play.cpp passes the file's path as
// UNCHARTED_VOICE_SETTINGS and the start values as environment variables; the game reads the file again whenever it
// changes (gow3_pc u2mp/voice.h SettingsFile). Written when a voice setting changed or the file is missing.
// EXPERIMENTAL -> Gameplay's switches ride along ("no_camera_shake=0/1"): the runtime holds or releases their game values
// as they change (gow3_pc pokes.cpp GOW3_LIVE_POKE).
// CHEATS: anyone can turn on a developer switch or the game speed; multiplayer with one of them on needs the cheat
// password (cheat_lock.h); the two unlocks never do. Once it was given, launcher.json keeps its key (cheat_key).
const char *const LOCKED_CHEATS[] = {"invincible", "ammo", "noreload", "grenades", "onehit", "debug"};
const char *const GAME_SPEEDS[] = {"0.2", "0.5", "1.75"};   // the game speeds other than Normal
bool cheats_unlocked() { return cheat_lock::key_valid(text(g.config, "cheat_key")); }
bool locked_cheats_on() {
    for (const char *name : LOCKED_CHEATS) {
        const Value *v = g.config.get(std::string("cheat_") + name);
        if (v && v->truthy()) return true;
    }
    if (const Value *v = text(g.config, "game") == "tlou" ? g.config.get("cheat_everything") : nullptr; v && v->truthy()) return true;
    const std::string speed = text(g.config, "game_speed");
    return !speed.empty() && speed != "1";
}
// A game started now gets no multiplayer, only the campaign (u3_env, u2_env): a locked cheat is on, and the cheat
// password was never given on this PC. The runtime makes the same check for cheats turned on while a game runs
// (gow3_pc pokes.cpp).
bool cheats_block_mp() { return locked_cheats_on() && !cheats_unlocked(); }

std::string voice_settings_file() { return join(g.user_dir, "voice-settings.txt"); }
void write_voice_settings() {
    static std::string written;
    if (g.user_dir.empty()) return;
    std::string text = "# Settings from the launcher that a running game reads again when they change (voice chat, "
                       "EXPERIMENTAL -> Gameplay, CHEATS).\n";
    for (const char *game : {"u2mp_", "u3mp_", "tlou_"})
        for (const auto &[key, fallback] : {std::pair<const char *, const char *>{"voice", "open"}, {"voice_key", "T"},
                                            {"voice_volume", "1"}}) {
            const Value *v = g.config.get(std::string(game) + key);
            text += std::string(game) + key + "=" + (v && v->kind == Value::String ? v->s : std::string(fallback)) + "\n";
        }
    for (const char *key : {"no_camera_shake", "unlock", "cheat_everything"}) {   // the last two: The Last of Us
        const Value *v = g.config.get(key);
        text += std::string(key) + "=" + (v && v->truthy() ? "1" : "0") + "\n";
    }
    // CHEATS: "cheat_<name>=0/1", the game speed as "game_speed_<value>=1", and the cheat password's key when it was
    // given; the runtime holds a cheat in a game with multiplayer only with that key (gow3_pc pokes.cpp)
    for (const char *name : LOCKED_CHEATS) {
        const Value *v = g.config.get(std::string("cheat_") + name);
        text += std::string("cheat_") + name + "=" + (v && v->truthy() ? "1" : "0") + "\n";
    }
    const Value *speed = g.config.get("game_speed");
    for (const char *s : GAME_SPEEDS)
        text += std::string("game_speed_") + s + "=" + (speed && speed->kind == Value::String && speed->s == s ? "1" : "0") + "\n";
    if (cheats_unlocked()) text += "cheat_key=" + g.config.get("cheat_key")->s + "\n";
    text += "end\n";
    const std::string file = voice_settings_file();
    if (text == written && is_file(file)) return;
    if (write_text_file(file, text)) written = text;
}

void write_config() {
    const std::string j = json::dump(g.config, false);
    un_config_write(port::arg(g.config_file).c_str(), j.c_str());
    write_voice_settings();
}

Value read_ini(const std::string &game) {
    const port::arg_string u = port::arg(g.user_dir);
    auto t = text_call([&](char *o, int c) { return un_ini_read(u.c_str(), game.c_str(), o, c); });
    Value v = Value::object();
    for (auto &line : lines_of(t.second)) {
        const size_t tab = line.find('\t');
        if (tab != std::string::npos) v.set(line.substr(0, tab), Value::text(line.substr(tab + 1)));
    }
    return v;
}
std::string ini_file(const std::string &game) { return join(g.user_dir, "probe-" + game + ".ini"); }
void write_ini(const std::string &game, const Value &updates) {
    std::string lines;
    for (auto &f : updates.fields)
        lines += f.first + "\t" + (f.second.kind == Value::String ? f.second.s : json::dump(f.second, false)) + "\n";
    un_ini_write(port::arg(g.user_dir).c_str(), game.c_str(), lines.c_str());
}

std::string game_key() { return text(g.config, "game"); }
Value &game_settings() {
    Value *games = g.config.get("games");
    if (!games) games = &g.config.set("games", Value::object());
    Value *s = games->get(game_key());
    if (!s) s = &games->set(game_key(), Value::object());
    return *s;
}
const Value *game_entry(const std::string &key) {
    for (auto &game : g.games.items)
        if (text(game, "key") == key) return &game;
    return nullptr;
}
std::string game_name() {
    const Value *e = game_entry(game_key());
    return e ? text(*e, "name") : "";
}

// copies the bindings stored in a game's ini into launcher.json's game block; returns false if the ini has no
// bindings written yet
bool controls_from_ini(const Value &values, Value &settings) {
    Value in = Value::object();
    in.set("values", values);
    in.set("settings", settings);
    const Value r = controls("from_ini", in);
    if (const Value *s = r.get("settings")) settings = *s;
    return truthy(r.get("found"));
}

void save_ini(const Value &updates) {
    write_ini(game_key(), updates);
    g.ini_seen = mtime_of(ini_file(game_key()));
}
void reload_ini() {
    g.ini = read_ini(game_key());
    g.ini_seen = mtime_of(ini_file(game_key()));
    if (controls_from_ini(g.ini, game_settings())) write_config();
}
void save_controls() {
    write_config();
    save_ini(controls("to_ini", game_settings()));
}
void follow_ini() {   // picks up the ini again after the in-game (Insert) menu was closed and wrote to it
    if (mtime_of(ini_file(game_key())) != g.ini_seen) reload_ini();
}

const char *const CONTROL_KEYS[] = {"mouse", "mouse_sens", "mouse_invert", "prompts", "mouse_aim_sens", "mouse_vertical",
                                    "mouse_invert_x", "vibration", "controls", "pad_controls",
                                    "dead_zone_left", "dead_zone_right", "anti_dead_zone_left", "anti_dead_zone_right"};

// A new install runs Auto setup once its look at the PC is done (auto_setup_pending); a setting the player changes
// before that (a Quick Setup card, the Video tab) is theirs, and Auto setup then waits for its button.
void settings_chosen() {
    if (!g.config.get("auto_setup_pending")) return;
    g.config.remove("auto_setup_pending");
    write_config();   // at once: the next start must not run it either
}

void change_ini(const std::string &key, const Value &value) {   // edits from a page switch the preset to Custom
    settings_chosen();
    g.ini.set(key, value);
    Value u = Value::object();
    u.set(key, value);
    save_ini(u);
    if (text(game_settings(), "preset") != "custom") {
        game_settings().set("preset", Value::text("custom"));
        write_config();
    }
}
void change_game_setting(const std::string &key, const Value &value) {
    game_settings().set(key, value);
    for (const char *k : CONTROL_KEYS)
        if (key == k) { save_controls(); return; }
    settings_chosen();
    write_config();
}
void settings_status();
void change_config(const std::string &key, const Value &value) {
    if (key == "low_vram" || key == "anisotropy") settings_chosen();   // the Video tab's settings kept in launcher.json
    g.config.set(key, value);
    write_config();
    if (key.compare(0, 6, "cheat_") == 0 || key == "game_speed") settings_status();   // the ready line's multiplayer note
}
void change_all_games(const std::string &key, const Value &value) {   // written to all three inis, preset untouched
    settings_chosen();
    g.ini.set(key, value);
    Value u = Value::object();
    u.set(key, value);
    for (const char *game : GAME_KEYS)
        if (game != game_key()) write_ini(game, u);
    save_ini(u);
    if (key == "menu_shortcut") settings_status();   // the status line names the shortcut
}

// ------------------------------------------------------------------------------------------------ folders

std::string game_dir() {
    const std::string folder = text(g.config, "game_dir");
    if (folder.empty()) return join(join(join(g.data, "game"), "CUSA02344"), "uroot");
    if (g.wine && !exists(folder)) {   // the path came from a different Wine prefix (e.g. a second Steam shortcut):
                                       // try the stored Linux path mapped into this prefix
        const std::string here = sys("windows_path", text(g.config, "game_dir_unix"));
        if (!here.empty() && exists(here)) return as_path(here);
    }
    return as_path(folder);
}
std::string chosen_update() {   // update_dir from TOOLS (or its uroot), "" once it no longer exists
    const std::string folder = text(g.config, "update_dir");
    if (folder.empty()) return "";
    for (const std::string &candidate : {as_path(folder), join(as_path(folder), "uroot")})
        if (is_game_dir(candidate)) return candidate;
    return "";
}
std::string update_dir() {
    const std::string chosen = chosen_update();
    if (!chosen.empty()) return chosen;
    const std::string found = sys("update_dir", game_dir());
    if (!found.empty()) return as_path(found);
    // RecompLauncher's update input: it copies the player's update 1.02 into the install's "update" folder
    for (const std::string &candidate : {join(g.root, "update"), join(join(g.root, "update"), "uroot")})
        if (is_game_dir(candidate)) return candidate;
    return "";
}

// TOOLS' lines: the game folder, the game update and the settings file (an install shows its step instead)
std::string update_text() {
    const std::string update = update_dir();
    if (!update.empty()) {
        const std::string v = sys("app_version", update);
        return "Using game update " + (v.empty() ? std::string("?") : v) + ": " + update;
    }
    const std::string version = sys("app_version", game_dir());
    if (!version.empty() && version >= "01.02")
        return "The game folder is version " + version + " and already includes the update.";
    return "The game folder is version " + (version.empty() ? std::string("?") : version) +
           ", and no update was found. Multiplayer needs update 1.02: choose your update 1.02 folder here (the "
           "campaigns play without it).";
}
// ------------------------------------------------------------------------------------------------ setup checks
// Two steps are checked, not only found: SETUP's game dump (any region: every file of the retail listing is there and
// whole, gamefiles.cpp) and the Multiplayer tabs' first step, update 1.02 (in the game folder already, or a chosen /
// found update folder: its version and title, then its files and archives, gameupdate.cpp; the campaigns play without
// it, the multiplayer import and multiplayer starts need it). A step is "ok" (a green check),
// "bad" (a red X with the reason and what to do) or "none" (nothing chosen yet). The result is kept until a folder
// changes or the player asks to check again: the file check looks at every game file.


struct StepCheck { std::string state = "none", reason, detail; bool absent = false; };   // absent: optional files that are not there
struct SetupCheck {
    std::string game_dir, update_dir;
    bool valid = false;
    StepCheck game, update;
    std::string title, version;
};
SetupCheck g_check;
// the dump's full check (every file: seconds on a slow drive) runs in a thread, never in the window's
// own; its step shows "checking" until the result is there
struct DumpCompare {
    std::string dir, title;
    long long gen = 0;
    bool running = false, have = false;
    std::pair<int, std::string> result;
};
DumpCompare g_compare;
bool migrate_setup();
bool setup_complete();
void ready_status();
void game_status();   // ready, or the multiplayer update that keeps PLAY off
void show_tab(std::string name, bool save);
Value u3_state();
Value u2_state();

std::string sfo_text(const std::string &folder, const char *key) {
    Value sfo;
    const std::string t = sys("sfo", folder);
    if (t.empty() || !json::parse(t, sfo)) return "";
    return text(sfo, key);
}

StepCheck check_game(const std::string &dir, std::string &title, bool full) {
    StepCheck c;
    if (dir.empty() || !exists(dir)) {
        c.reason = dir.empty() || text(g.config, "game_dir").empty()
                       ? "Choose the folder of your own PS4 or PS5 dump of the Collection: the one that holds eboot.bin and sce_sys."
                       : "This folder is not there any more: " + dir + ". Choose your game folder again.";
        c.state = text(g.config, "game_dir").empty() ? "none" : "bad";
        return c;
    }
    c.state = "bad";
    if (!is_file(join(dir, "eboot.bin")) && !is_dir(join(dir, "uroot"))) {
        c.reason = "There is no eboot.bin in this folder. Choose the dump's folder that holds eboot.bin and sce_sys "
                   "(any region, or the uroot folder inside it).";
        return c;
    }
    const std::string root = is_file(join(dir, "eboot.bin")) ? dir : join(dir, "uroot");
    if (!is_file(join(root, "big2-ps4_Shipping.elf")) || !is_file(join(root, "big3-ps4_Shipping.elf"))) {
        c.reason = "This is not Uncharted: The Nathan Drake Collection: the programs of Uncharted 2 and Uncharted 3 "
                   "(big2-ps4_Shipping.elf, big3-ps4_Shipping.elf) are not beside eboot.bin. Choose the folder of your own "
                   "dump of the Collection.";
        return c;
    }
    title = sfo_text(root, "TITLE_ID");
    if (title.empty()) {
        c.reason = "sce_sys/param.sfo is missing or unreadable, so this dump is incomplete. Dump the game again.";
        return c;
    }
    if (!is_game_dir(dir)) {
        c.reason = "The starter does not accept this folder as a game (" + title + "): eboot.bin or sce_sys is damaged.";
        return c;
    }
    // the full check (every file, a few seconds on a slow drive) only for a folder not checked before, or
    // when the player asks (Check again); launcher.json remembers the folder and title that passed (setup_verified)
    const Value *seen = g.config.get("setup_verified");
    if (!full && seen && text(*seen, "game_dir") == dir && text(*seen, "title") == title) {
        c.state = "ok";
        c.reason = "Good dump: " + title + ", every file checks out.";
        return c;
    }
    const bool same = g_compare.dir == dir && g_compare.title == title;
    if (!(same && (g_compare.running || (g_compare.have && !full)))) {   // a new comparison for this folder
        g_compare.dir = dir;
        g_compare.title = title;
        g_compare.running = true;
        g_compare.have = false;
        const long long gen = ++g_compare.gen;
        auto out = std::make_shared<std::pair<int, std::string>>();
        background(
            [out, r = port::arg_string(port::arg(g.root)), d = port::arg_string(port::arg(dir))]() {
                *out = text_call([&](char *o, int cap) { return un_check_game_files(r.c_str(), d.c_str(), o, cap); });
            },
            [out, gen]() {
                if (gen != g_compare.gen) return;   // a newer comparison replaced it
                g_compare.running = false;
                g_compare.have = true;
                g_compare.result = *out;
                g_check.valid = false;   // the next look takes the result
                if (migrate_setup() && g.tab == "setup") show_tab("overview", false);
                if (!g.playing) game_status();
            });
    }
    if (g_compare.running) {
        c.state = "now";
        c.reason = "Checking every file of " + title + "...";
        return c;
    }
    const auto &t = g_compare.result;
    const std::string first = t.second.substr(0, t.second.find('\n'));
    if (t.first == 3) {
        c.reason = "This is not Uncharted: The Nathan Drake Collection (" + title + "), or most of the game is missing. "
                   "Choose the folder of your own dump of the Collection.";
        return c;
    }
    if (t.first == 1) {
        // "<folder>: N files checked, M not found, K empty, P unreadable", then a line per file
        const size_t colon = first.rfind(": ");
        c.reason = "Bad dump: " + (colon == std::string::npos ? first : first.substr(colon + 2)) +
                   ". The game would stop where one of these files is needed. Dump the game again from your console.";
        size_t at = t.second.find('\n');
        int lines = 0;
        while (at != std::string::npos && lines < 6) {
            const size_t next = t.second.find('\n', at + 1);
            const std::string line = t.second.substr(at + 1, next == std::string::npos ? std::string::npos : next - at - 1);
            if (!line.empty()) { c.detail += (lines ? "\n" : "") + line; lines++; }
            at = next;
        }
        return c;
    }
    c.state = "ok";
    if (t.first == 0) {
        Value v = Value::object();
        v.set("game_dir", Value::text(dir));
        v.set("title", Value::text(title));
        change_config("setup_verified", v);
    }
    c.reason = t.first == 0 ? "Good dump: " + title + ", every file checks out."
                            : "Good dump: " + title + " (the file list could not be compared: " + first + ").";
    return c;
}

StepCheck check_update(const std::string &dir, const std::string &update, const std::string &title, std::string &version) {
    StepCheck c;
    version = dir.empty() ? "" : sys("app_version", dir);
    if (!version.empty() && version >= "01.02") {
        c.state = "ok";
        c.reason = "Already in your game folder (version " + version + ").";
        return c;
    }
    if (update.empty()) {
        c.reason = "Your game folder is version " + (version.empty() ? std::string("?") : version) +
                   ". Choose the folder of your own extracted update 1.02 (it holds eboot.bin and sce_sys).";
        return c;
    }
    c.state = "bad";
    if (!exists(update)) {
        c.reason = "The update folder is not there any more: " + update + ". Choose it again.";
        return c;
    }
    const std::string v = sys("app_version", update), id = sfo_text(update, "TITLE_ID");
    if (v.empty()) {
        c.reason = "This folder has no readable sce_sys/param.sfo, so it is not an extracted update. Choose the folder "
                   "that holds eboot.bin and sce_sys of update 1.02.";
        return c;
    }
    if (v != "01.02") {
        c.reason = "This update is version " + v + "; the port needs update 1.02.";
        return c;
    }
    if (!id.empty() && !title.empty() && id != title) {
        c.reason = "This update is for " + id + " but your game is " + title + ": use the update of the same region.";
        return c;
    }
    Value list = array();
    list.items.push_back(Value::text(update));
    const std::string args = json::dump(list, false);
    const port::arg_string r = port::arg(g.root);
    auto t = text_call([&](char *o, int cap) { return un_game_update("check_update", r.c_str(), args.c_str(), o, cap); });
    if (t.first != 0 || !t.second.empty()) {
        const std::string first = t.second.substr(0, t.second.find('\n'));
        c.reason = "Bad update dump: " + (first.empty() ? std::string("it could not be read") : first) +
                   ". Extract update 1.02 again.";
        c.detail = t.second.size() > first.size() ? t.second.substr(first.size() + 1, 600) : "";
        return c;
    }
    c.state = "ok";
    c.reason = "Good update: 1.02" + (id.empty() ? std::string() : " (" + id + ")") + ".";
    return c;
}

const SetupCheck &setup_check(bool again = false) {
    static long long probed = 0;
    static std::string config_key;
    const std::string key = text(g.config, "game_dir") + "\n" + text(g.config, "update_dir");
    if (!again && g_check.valid && key == config_key && now_ms() - probed < 2000) return g_check;
    probed = now_ms();
    config_key = key;
    const std::string dir = game_dir(), update = update_dir();
    if (again || !g_check.valid || g_check.game_dir != dir || g_check.update_dir != update) {
        g_check = SetupCheck();
        g_check.game_dir = dir;
        g_check.update_dir = update;
        g_check.game = check_game(dir, g_check.title, again);
        if (g_check.game.state == "ok") g_check.update = check_update(dir, update, g_check.title, g_check.version);
        else g_check.update.reason = "First the game dump (SETUP, step 1).";
        g_check.valid = true;
    }
    return g_check;
}

// the game is good (the other tabs open only then; the campaigns need no update)
bool setup_ready() { return setup_check().game.state == "ok"; }
// update 1.02 is good: the Multiplayer tabs' first step, needed by the multiplayer imports and multiplayer starts
bool update_ok() { return setup_check().update.state == "ok"; }
const char *const UPDATE_FIRST = "First add update 1.02: step 1 on this Multiplayer tab (Choose update folder). The "
                                 "multiplayer is made from it.";
// An install from before the step-by-step setup (a game folder chosen, the steps never opened: no setup_step) counts
// as set up once its game checks out; its multiplayer once either game's import was made (a pending update of
// it does not matter). True when it marked the setup done now.
bool migrate_setup() {
    if (text(g.config, "mp_setup").empty()) {
        auto made = [](const Value &s) { const std::string st = text(s, "status"); return st == "imported" || st == "partial"; };
        if (made(u3_state()) || made(u2_state())) change_config("mp_setup", Value::text("done"));
    }
    if (g.config.get("setup_done") || g.config.get("setup_step") || text(g.config, "game_dir").empty() || !setup_ready()) return false;
    change_config("setup_done", Value::boolean(true));
    return true;
}
// the whole first-run setup is done: the game's check good, and the player finished the steps (an install from before the
// steps gets setup_done at start, see start_setup_state)
bool collection_complete() { return setup_ready() && truthy(g.config.get("setup_done")); }

// ------------------------------------------------------------------------------------------------ The Last of Us Remastered
// A game of its own beside the Collection: its folder and its update (launcher.json tlou_dir, tlou_update_dir) are chosen
// and checked in a section of their own on SETUP, and either game plays without the other one.

bool tlou() { return game_key() == "tlou"; }

std::string tlou_dir() {
    const std::string folder = text(g.config, "tlou_dir");
    if (folder.empty()) return "";
    if (g.wine && !exists(folder)) {   // as game_dir(): the path came from a different Wine prefix
        const std::string here = sys("windows_path", text(g.config, "tlou_dir_unix"));
        if (!here.empty() && exists(here)) return as_path(here);
    }
    return as_path(folder);
}
std::string tlou_update() {   // the chosen update folder, else one beside the game (<name>-update, <name>-patch)
    const std::string chosen = text(g.config, "tlou_update_dir"), dir = tlou_dir();
    if (!chosen.empty() && is_game_dir(as_path(chosen))) return as_path(chosen);
    const std::string found = dir.empty() ? "" : sys("update_dir", dir);
    return found.empty() ? "" : as_path(found);
}
// the selected game's folder and update
std::string play_dir() { return tlou() ? tlou_dir() : game_dir(); }
std::string play_update() { return tlou() ? tlou_update() : update_dir(); }

const char *const TLOU_ONLY_HERE = "build/ps4/main/world-bills.psarc";   // a file no other game has (any region)
bool is_tlou_dir(const std::string &dir) { return is_game_dir(dir) && is_file(join(dir, TLOU_ONLY_HERE)); }

struct TlouSetup {
    StepCheck game, update;
    StepCheck dlc;
    std::string dir, title, progress_game, progress_update, progress_dlc;   // progress_*: a package install's line
    long long at = 0, gen = 0;       // when it was looked at; the running file check
    bool running = false, have = false, tell_result = false;   // tell_result: Check game files was pressed
    std::pair<int, std::string> result;
} g_tlou;


// The Last of Us's DLCs: the player's own dumped add-on folders (launcher.json tlou_dlc; each one, or the folders in it,
// holds sce_sys/param.sfo). The runtime shows them to the game as installed (gow3_pc/src/runtime_content.cpp).
struct TlouDlc { std::string folder, name, label; bool files = true; };   // files: false = it only unlocks something
bool tlou_dlc_of(const std::string &folder, TlouDlc &d) {
    if (!is_file(join(join(folder, "sce_sys"), "param.sfo"))) return false;
    const std::string id = sfo_text(folder, "CONTENT_ID"), game = g_tlou.title;
    if (sfo_text(folder, "CATEGORY").compare(0, 1, "a") != 0 || id.size() != 36 || id.compare(7, 9, game) != 0 || game.empty()) return false;
    d = {folder, sfo_text(folder, "TITLE"), id.substr(20), sfo_text(folder, "CATEGORY") != "al"};   // UP9000-CUSA00552_00-<16 characters: the DLC's label>
    return true;
}
std::vector<TlouDlc> tlou_dlcs_in(const std::string &folder) {
    std::vector<TlouDlc> found;
    TlouDlc d;
    if (tlou_dlc_of(folder, d)) return {d};
    std::error_code ec;
    for (const auto &e : std::filesystem::directory_iterator(port::path_utf8(folder), ec))
        if (e.is_directory(ec) && tlou_dlc_of(port::utf8(e.path()), d)) found.push_back(d);
    return found;
}
Value list_of(const Value *v);
std::vector<TlouDlc> tlou_dlcs() {
    std::vector<TlouDlc> all;
    for (auto &f : list_of(g.config.get("tlou_dlc")).items)
        for (auto &d : tlou_dlcs_in(as_path(text(&f))))
            if (std::none_of(all.begin(), all.end(), [&](const TlouDlc &x) { return x.label == d.label; })) all.push_back(d);
    return all;
}
StepCheck tlou_dlc_look() {
    StepCheck c;
    std::string names;
    int n = 0;
    for (auto &d : tlou_dlcs()) { names += (n ? "\n" : "") + (d.name.empty() ? d.label : d.name); ++n; }
    if (!n) {
        const bool chosen = !list_of(g.config.get("tlou_dlc")).items.empty();
        c.state = chosen ? "bad" : "none";
        c.reason = chosen ? "The DLC folders you added are not there any more, or are for another region of the game."
                          : "No DLC added: the game plays without.";
        c.absent = !chosen;
        return c;
    }
    c.state = "ok";
    c.reason = std::to_string(n) + (n == 1 ? " DLC" : " DLCs") + " added.";
    c.detail = names;
    return c;
}
void tlou_dlc_add(const std::string &folder) {
    Value list = array();
    for (auto &f : list_of(g.config.get("tlou_dlc")).items) if (text(&f) != folder) list.items.push_back(f);
    list.items.push_back(Value::text(folder));
    change_config("tlou_dlc", list);
    g_tlou.at = 0;
}
void tlou_compare(const std::string &dir) {   // every file of the list, in a thread
    g_tlou.running = true;
    g_tlou.have = false;
    const long long gen = ++g_tlou.gen;
    auto out = std::make_shared<std::pair<int, std::string>>();
    background([out, r = port::arg_string(port::arg(g.root)), d = port::arg_string(port::arg(dir))]() {
        *out = text_call([&](char *o, int cap) { return un_check_tlou_files(r.c_str(), d.c_str(), o, cap); });
    }, [out, gen]() {
        if (gen != g_tlou.gen) return;   // a newer check replaced it
        g_tlou.running = false;
        g_tlou.have = true;
        g_tlou.result = *out;
        g_tlou.at = 0;
        if (g_tlou.tell_result) {
            g_tlou.tell_result = false;
            tell(out->first == 0 ? "info" : "error", (out->first == 0 ? "All game files are present.\n\n"
                                                                      : "Some game files are missing or damaged. Unpack or "
                                                                        "dump the game again.\n\n") + out->second.substr(0, 1500));
        }
        if (!g.playing) game_status();
    });
}

void tlou_look() {
    StepCheck c, u;
    const std::string dir = g_tlou.dir;
    if (dir.empty()) {
        c.reason = "Choose the folder of your own PS4 or PS5 dump of The Last of Us Remastered: the one that holds eboot.bin and sce_sys.";
    } else if (c.state = "bad"; !exists(dir)) {
        c.reason = "This folder is not there any more: " + dir + ". Choose your game folder again.";
    } else if (!is_tlou_dir(dir)) {
        c.reason = "This is not The Last of Us Remastered, or its dump is incomplete. Choose the folder of your own dump.";
    } else if (g_tlou.title = sfo_text(dir, "TITLE_ID"); g_tlou.title.empty()) {
        c.reason = "sce_sys/param.sfo is unreadable, so this dump is incomplete. Dump the game again.";
    } else {
        const Value *seen = g.config.get("tlou_verified");
        const bool known = seen && text(*seen, "game_dir") == dir && text(*seen, "title") == g_tlou.title;
        if (!known && !g_tlou.running && !g_tlou.have) tlou_compare(dir);
        const std::string first = g_tlou.result.second.substr(0, g_tlou.result.second.find('\n'));
        if (g_tlou.running) {
            c.state = "now";
            c.reason = "Checking the files of " + g_tlou.title + "...";
        } else if (g_tlou.have && (g_tlou.result.first == 1 || g_tlou.result.first == 3)) {
            const size_t colon = first.rfind(": ");
            c.reason = "Bad dump: " + (colon == std::string::npos ? first : first.substr(colon + 2)) +
                       ". The game would stop where one of these files is needed. Dump the game again from your console.";
            c.detail = first.size() < g_tlou.result.second.size() ? g_tlou.result.second.substr(first.size() + 1, 400) : "";
            if (known) change_config("tlou_verified", Value::object());
        } else {
            c.state = "ok";
            c.reason = "Good dump: " + g_tlou.title + ", every file checks out.";
            if (!known && g_tlou.have && g_tlou.result.first == 0) {
                Value v = Value::object();
                v.set("game_dir", Value::text(dir));
                v.set("title", Value::text(g_tlou.title));
                change_config("tlou_verified", v);
            }
        }
        const std::string own = sys("app_version", dir), folder = tlou_update();
        if (!own.empty() && own >= "01.11") {
            u.state = "ok";
            u.reason = "Already in your game folder (version " + own + ").";
        } else if (folder.empty()) {
            u.reason = "No update: the game starts as version " + (own.empty() ? std::string("?") : own) + ". Update 1.11 is optional.";
        } else {
            const std::string v = sys("app_version", folder), id = sfo_text(folder, "TITLE_ID");
            u.state = v == "01.11" && id == g_tlou.title ? "ok" : "bad";
            u.reason = u.state == "ok" ? "Good update: 1.11 (" + id + ")."
                       : id != g_tlou.title ? "This update is for " + id + " but your game is " + g_tlou.title + ": use the update of the same region."
                                            : "This update is version " + v + "; the launcher knows update 1.11. The game starts without it.";
            u.detail = folder;
        }
    }
    g_tlou.game = c;
    g_tlou.update = u;
    g_tlou.dlc = tlou_dlc_look();
}
const TlouSetup &tlou_check(bool again = false) {
    const std::string dir = tlou_dir();
    const bool moved = dir != g_tlou.dir;
    if (moved || again) {
        ++g_tlou.gen;   // a check of the old folder that still runs is not this one's
        g_tlou.running = g_tlou.have = false;
        g_tlou.dir = dir;
        if (again && is_tlou_dir(dir)) tlou_compare(dir);
    }
    if (moved || again || !g_tlou.at || now_ms() - g_tlou.at >= 2000) {
        g_tlou.at = now_ms();
        tlou_look();
    }
    return g_tlou;
}

// the selected game can be played: the other tabs open and PLAY is on
bool setup_complete() { return tlou() ? tlou_check().game.state == "ok" : collection_complete(); }

Value step_value(const StepCheck &c) {
    Value v = Value::object();
    v.set("state", Value::text(c.state));
    v.set("reason", Value::text(c.reason));
    v.set("detail", Value::text(c.detail));
    if (c.absent) v.set("absent", Value::boolean(true));
    return v;
}

Value setup_steps() {
    const SetupCheck &c = setup_check();
    Value s = Value::object();
    s.set("game", Value::boolean(c.game.state == "ok"));
    s.set("update", Value::boolean(c.update.state == "ok"));
    s.set("game_check", step_value(c.game));
    s.set("update_check", step_value(c.update));
    s.set("ready", Value::boolean(setup_ready()));
    s.set("complete", Value::boolean(collection_complete()));
    return s;
}
Value tlou_lines() {   // SETUP's section of The Last of Us
    const TlouSetup &s = tlou_check();
    Value t = Value::object();
    t.set("game_dir", Value::text(!s.progress_game.empty() ? s.progress_game : s.dir.empty() ? "" : "Game folder: " + s.dir));
    t.set("update", Value::text(!s.progress_update.empty() ? s.progress_update : ""));
    t.set("game_check", step_value(s.game));
    t.set("update_check", step_value(s.update));
    t.set("dlc", Value::text(s.progress_dlc));
    t.set("dlc_check", step_value(s.dlc));
    const Value ini = tlou() ? g.ini : read_ini("tlou");
    t.set("fps", Value::text(text(ini, "fps_limit") == "30" ? "30" : "60"));
    return t;
}
Value tools_lines() {
    Value t = Value::object();
    t.set("game_dir", Value::text(!g.progress_game_dir.empty() ? g.progress_game_dir : "Game folder: " + game_dir()));
    t.set("update", Value::text(!g.progress_update.empty() ? g.progress_update : update_text()));
    t.set("ini", Value::text("Settings file: " + ini_file(game_key())));
    t.set("steps", setup_steps());
    t.set("tlou", tlou_lines());
    return t;
}

// ------------------------------------------------------------------------------------------------ titles

// the launcher's and the Uncharted 3 recipe's versions, read once (a launcher update restarts the launcher)
const std::pair<std::string, std::string> &shipped_versions() {
    static const std::pair<std::string, std::string> v{sys("launcher_version", g.root), sys("recipe_version", g.u3mp_dir)};
    return v;
}

std::string version_suffix(const std::string &imported) {
    const auto &[launcher, recipe] = shipped_versions();
    return " - Launcher Version: " + launcher + " - Recipe Version: " + recipe +
           (imported.empty() ? "" : " - Imported v" + imported);
}

}  // namespace

namespace {

// ------------------------------------------------------------------------------------------------ Python for the importers

// the package's python\python.exe (the importers are Python programs), else one on PATH
std::string python_exe() {
    const std::string own = join(join(g.root, "python"), "python.exe");
    if (is_file(own)) return own;
#ifdef _WIN32
    wchar_t found[MAX_PATH];
    if (SearchPathW(nullptr, L"python.exe", nullptr, MAX_PATH, found, nullptr)) return utf8(found);
#endif
    return "python.exe";
}

// ------------------------------------------------------------------------------------------------ Uncharted 3 multiplayer

std::string u3_data() {
    const std::string chosen = text(g.config, "u3mp_data");
    return as_path(!chosen.empty() ? chosen : sys("u3mp_default_data", g.data));
}
// A JSON file read again only when it changed (its size or time): the imports' state.json files are read many times
// for each model (Uncharted 2's is about 1 MB), five models a second.
Value read_json(const std::string &path) {
    struct Entry { std::filesystem::file_time_type time; std::uintmax_t size = 0; Value value; };
    static std::mutex lock;
    static std::map<std::string, Entry> cache;
    std::error_code ec;
    const std::filesystem::path p = port::path_utf8(path);
    const auto time = std::filesystem::last_write_time(p, ec);
    const std::uintmax_t size = ec ? 0 : std::filesystem::file_size(p, ec);
    if (!ec) {
        std::lock_guard<std::mutex> hold(lock);
        auto it = cache.find(path);
        if (it != cache.end() && it->second.time == time && it->second.size == size) return it->second.value;
    }
    Value v;
    if (!json::parse(read_file(path), v) || !v.is_object()) v = Value::object();
    std::lock_guard<std::mutex> hold(lock);
    if (ec) cache.erase(path);
    else cache[path] = Entry{time, size, v};
    return v;
}
// A staged update cut off (closed, killed, the PC switched off, a launcher update stopping it) leaves "running" in
// state.json, but it built only in <data>/recipe-next: the import itself is as its last finished run left it
// ("last_status"), and the next run starts the update again from there (u3import, old_status). The launcher reads it
// the same way, so the update is due again instead of the import looking unfinished.
Value u3_state() {
    Value s = read_json(join(u3_data(), "state.json"));
    if (text(s, "status") == "running" && truthy(s.get("staging")) && !text(s, "last_status").empty() &&
        !process_running(g.u3.proc) && !pid_alive(s.get("pid"), "u3import"))
        s.set("status", Value::text(text(s, "last_status")));
    return s;
}
bool u3_running() {
    if (process_running(g.u3.proc)) return true;
    const Value s = u3_state();
    return text(s, "status") == "running" && pid_alive(s.get("pid"), "u3import");
}
const Value &u3_release() {
    if (!g.release_read) {
        g.release_read = true;
        g.release = Value::null();
        const std::string t = sys("u3mp_release", g.u3mp_dir);
        if (!t.empty()) json::parse(t, g.release);
    }
    return g.release;
}
// the small line over the selected game's title: what this copy of the launcher ships
std::string versions_line() {
    const auto &[launcher, recipe] = shipped_versions();
    const Value *helper = u3_release().get("version");
    const std::string h = !helper ? "?" : helper->kind == Value::String ? helper->s : json::dump(*helper, false);
    return "Launcher " + launcher + "  \xc2\xb7  Recipe " + recipe + "  \xc2\xb7  Helper " + (h.empty() ? "?" : h);
}
bool u3_on() {
    const std::string s = text(u3_state(), "status");
    return s == "imported" || s == "partial";
}
std::string u3_imported_version() {
    const Value s = u3_state();
    const std::string status = text(s, "status");
    if (status != "imported" && status != "partial") return "";
    const Value *image = s.get("image");
    const Value *v = image ? image->get("version") : nullptr;
    if (!v || !v->truthy()) return "";
    return v->kind == Value::String ? v->s : json::dump(*v, false);
}
std::string title() { return std::string(APP_TITLE) + version_suffix(u3_imported_version()); }

// whether an imported image is the shipped helper build's: by the image's hash, or, for a build made without the game
// (u3_helper_build relink: its build.json has no image_sha256), by the hash of the link.json it was linked with, which
// with the checked menu shell fixes the image just as well
bool u3_image_is_release(const Value *image, const Value &release) {
    if (!image || !image->is_object() || !release.is_object()) return false;
    const std::string want = text(release, "image_sha256");
    if (!want.empty()) return text(*image, "sha256") == want;
    const Value *files = release.get("files");
    const std::string link = files && files->is_object() ? text(*files, "link.json") : "";
    return !link.empty() && text(*image, "link_sha256") == link;
}

// (ready, why not): an imported multiplayer image of the shipped build, and its overlays
std::pair<bool, std::string> u3_ready(const Value &s) {
    const std::string status = text(s, "status");
    if (status != "imported" && status != "partial") return {false, "not imported"};
    std::string broken;   // dc1 modules without their modules.bin stop Uncharted 3 at boot
    if (const Value *failed = s.get("failed"))
        for (const char *step : {"convert-dc1", "dc-recipes"})
            for (auto &f : failed->items)
                if (f.kind == Value::String && f.s == step) broken += (broken.empty() ? "" : ", ") + std::string(step);
    if (!broken.empty()) return {false, "the import step " + broken + " failed: press RE-IMPORT / UPDATE"};
    const Value &release = u3_release();
    const Value *image = s.get("image");
    if (!u3_image_is_release(image, release)) return {false, "imported for another multiplayer build: import again"};
    if (!is_file(image ? text(*image, "path") : "")) return {false, "the multiplayer image is missing: import again"};
    bool any = false;
    if (const Value *o = s.get("overlays"))
        for (auto &p : o->items) any = any || (p.kind == Value::String && is_dir(p.s));
    if (!any) return {false, "the overlays are missing: import again"};
    return {true, ""};
}

// the Uncharted 3 import (u3mp/patcher/importer, C++): u3mp/bin/u3import.exe of the package
std::string u3import_exe() { return join(join(join(g.root, "u3mp"), "bin"), port::program_name("u3import.exe")); }

std::string u3_shipped_id() {   // the shipped recipe's fingerprint (recipe/CONTENT_ID, else computed), worked out once
    if (!g.u3_shipped_known) {
        auto r = run({u3import_exe(), "--shipped-id"}, 120000, g.u3mp_dir);
        g.u3_shipped = r.first == 0 ? strip(r.second) : "";
        g.u3_shipped_known = true;
    }
    return g.u3_shipped;
}
std::string u3_recipe_version() { return strip(read_file(join(join(g.u3mp_dir, "recipe"), "VERSION"))); }

// what a launcher update changed in an existing import: "image", "recipe", "image+recipe" or ""
std::string u3_pending(const Value &s) {
    const std::string status = text(s, "status");
    if (status != "imported" && status != "partial") return "";
    std::vector<std::string> parts;
    const Value &release = u3_release();
    const Value *image = s.get("image");
    if (release.is_object() && !u3_image_is_release(image, release)) parts.push_back("image");
    const std::string shipped = u3_shipped_id();
    const std::string recorded = text(s, "recipe_id");
    if (!shipped.empty() && (!recorded.empty() ? recorded != shipped : text(s, "recipe_version") != u3_recipe_version())) {
        const Value *next = s.get("next");
        if (text(s, "update_failed_for") != shipped || (next && text(*next, "recipe_id") == shipped)) parts.push_back("recipe");
    }
    std::string out;
    for (auto &p : parts) out += (out.empty() ? "" : "+") + p;
    return out;
}

// The Community DNS of both games: Reloaded's server, no other one can be set (reloaded_server.h)
std::string server_dns() { return RELOADED_SERVER_IP; }

// ------------------------------------------------------------------------------------------------ server sets
// The imports keep the files made from the community server's game data once per server (<data>/servers/<id>,
// u3mp/patcher/importer/servers.hpp), so switching the DNS back and forth downloads nothing and imports nothing. The
// games put the set of the server the DNS names in place themselves (--server-only; a set that is missing is made then):
// Uncharted 3 when the player picks Play Online, Uncharted 2 when the player picks Multiplayer, as PS3 downloads the
// server's live data there (u3_env / u2_env hand them the command; gow3_pc runtime_level_sync.cpp). Before the game
// starts, PLAY puts the set of the DNS set now in place, else the import's own (server_place_commands): no game runs with
// another server's files, whatever number of servers the player switches between. The id is the
// importer's ("s" + 10 hex digits of the SHA-256 of the DNS text, "local" without a DNS); no address is written
// anywhere.
// the Multiplayer tab's line: whose set the import holds
std::string server_line(const std::string &folder) {
    const Value a = read_json(join(join(folder, "servers"), "active.json"));
    const std::string id = text(a, "id");
    if (id.empty()) return "";
    // "base": the import's own files (u3import / u2import make it from the player's copies alone)
    if (id == "base") return "Server data: none yet (the game downloads and converts it when you play online).";
    return "Server data: set " + id + (text(a, "state") == "active" ? " in place." : " being put in place.");
}
void u3_import(bool silent, bool image_only = false, const std::string &reason = "", const std::string &keep = "");

// the gold banner and PLAY follow the multiplayer updates (every second, and when the game changes)
std::string u3_block_reason();
std::string u2_block_reason();
bool blocked() {
    const std::string game = game_key();
    return !g.playing && ((game == "u3" && !g.u3_block.empty()) || (game == "u2" && !g.u2_block.empty()));
}
// the line under the game while nothing runs: ready, or the setup steps still to do (PLAY stays off until then)
// The in-game menu's keys as GAME -> In-game menu shortcut sets them, or as the in-game menu itself sets them (gow3_pc
// gpu/shim/gow3_settings.cpp: menu_shortcut lt_r3 (also when never chosen) / view_menu / keyboard / custom, the
// custom controller combo menu_pad as SDL button names joined by "+", the keyboard key menu_key, Insert by default).
std::string menu_keys() {
    std::string key = text(g.ini, "menu_key");
    if (key.empty()) key = "Insert";
    const std::string shortcut = text(g.ini, "menu_shortcut");
    if (shortcut == "view_menu") return key + " or Select + Start";
    if (shortcut == "keyboard") return key;
    if (shortcut == "custom") {
        static const std::pair<const char *, const char *> names[] = {
            {"a", "Cross"}, {"b", "Circle"}, {"x", "Square"}, {"y", "Triangle"}, {"back", "Select"}, {"guide", "PS"},
            {"start", "Start"}, {"leftstick", "L3"}, {"rightstick", "R3"}, {"leftshoulder", "L1"},
            {"rightshoulder", "R1"}, {"lefttrigger", "L2"}, {"righttrigger", "R2"}, {"dpup", "D-pad up"},
            {"dpdown", "D-pad down"}, {"dpleft", "D-pad left"}, {"dpright", "D-pad right"}, {"touchpad", "Touchpad"}};
        const std::string combo = text(g.ini, "menu_pad");
        std::string shown;
        for (size_t at = 0; at < combo.size();) {
            const size_t end = std::min(combo.find('+', at), combo.size());
            std::string part = combo.substr(at, end - at);
            for (auto &n : names)
                if (part == n.first) part = n.second;
            if (!part.empty()) shown += (shown.empty() ? "" : " + ") + part;
            at = end + 1;
        }
        return shown.empty() ? key : key + " or " + shown;
    }
    return key + " or L2 + R3";
}
// the line under "ready to play": the menu's keys, and for a game with multiplayer whether cheats keep multiplayer off
std::string ready_detail() {
    std::string d = "During play, " + menu_keys() + " shows the in-game menu.";
    if (game_key() != "u1" && cheats_block_mp())
        d += " Cheats are on without the cheat password: no multiplayer, only the campaign.";
    return d;
}
std::string playing_detail() { return "In-game menu: " + menu_keys() + ". Press STOP to quit the game."; }
void ready_status() {
    if (setup_complete()) set_status(game_name() + " is ready to play.", ready_detail());
    else set_status("Finish the setup steps to play " + game_name() + ".", "SETUP checks your game dump step by step.");
}
// the line under the game while its multiplayer update keeps PLAY off: the update runs, or why it cannot start yet
void updating_status() {
    const bool two = game_key() == "u2";
    const std::string &wait = two ? g.u2.wait : g.u3.wait;
    const std::string game = std::string("Uncharted ") + (two ? "2" : "3");
    if (!wait.empty()) set_status(game + "'s multiplayer update can't start yet.", wait + " It starts by itself then.");
    else set_status(game + " is updating its multiplayer files.", "PLAY unlocks when the update finishes.");
}
// the status line of the selected game: updating, or ready
void game_status() {
    if (blocked()) updating_status();
    else ready_status();
}
void gate() {
    static std::string shown_wait;
    const std::string r3 = u3_block_reason(), r2 = u2_block_reason();
    const std::string wait = g.u3.wait + "\n" + g.u2.wait;
    const bool changed = r3 != g.u3_block || r2 != g.u2_block || wait != shown_wait;
    g.u3_block = r3;
    g.u2_block = r2;
    shown_wait = wait;
    g.banner = !r3.empty() || !r2.empty();
    if (changed && !g.playing) game_status();
}

std::string u3_block_reason() {
    if (!update_ok()) return "";   // without update 1.02 the game starts without multiplayer (u3_env): nothing to wait for
    const Value s = u3_state();
    if (u3_running()) return s.get("image") && s.get("image")->truthy() ? "running" : "";
    const std::string status = text(s, "status");
    if ((status == "imported" || status == "partial") && !u3_pending(s).empty()) return "pending";
    // a server whose set is not in place yet: the game puts it in place itself at Play Online (UNCHARTED_U3MP_SYNC)
    return "";
}

void u2_auto_update();
void u3_auto_update();

// The imports' automatic updates wait for the launcher's own update: while its check runs, or (Automatic mode) while a
// newer launcher waits to install or installs, nothing starts; that launcher restarts with its own recipe and runs the
// import once, instead of an import for the old recipe and then another one. Checked again every second (at most
// about 2 minutes, in case the check never answers).
void auto_updates_after_launcher() {
    static int waited = 0;
    if (g.hold_imports && waited < 120) {
        ++waited;
        after(1000, auto_updates_after_launcher);
        return;
    }
    u3_auto_update();
    after(500, u2_auto_update);
}

void u3_auto_update() {   // after a launcher update: an existing import brought up to date in the background
    if (u3_running()) return;
    const std::string pending = u3_pending(u3_state());
    if (!pending.empty())
        u3_import(true, pending == "image",
                  "the launcher update brought a new multiplayer " + std::string(pending == "image" ? "build" : "version"));
}

// An automatic update that is due but did not start (u3_import / u2_import refused it: Import::wait says why), or that
// a launcher update stopped and that launcher did not install after all, is tried again every 30 seconds while it is
// still due and the launcher's own update does not hold it back. An update that ran and failed is not repeated: the
// import records that (update_failed_for) and it is no longer due. Called every second.
void retry_update(Import &imp, bool running, bool due, void (*start)()) {
    if (!due) {
        imp.wait.clear();
        imp.retry = false;
        return;
    }
    if (running || !imp.retry || g.hold_imports || ++imp.retry_in < 30) return;
    imp.retry_in = 0;
    start();
}

// The PS3 folders the import gets, Game of the Year disc first (2026-11-12). The import's scan (recipe_lib
// Inputs.add_ps3_u3) takes the first folder of each kind and falls back to the GOTY disc's goty-dlc.psarc for the DLC
// map packs only when no separately installed pack (dlc-map1..4.psarc) is found. When the player's folders hold a GOTY
// disc with goty-dlc.psarc, its DLC is used: the import then gets the exact game folders found under the player's
// folders (USRDIR level, as the import's scan names them: disc, update 1.19, game data) without the DLC map pack
// folders, so it never reads them. Without a GOTY disc the player's folders go to the import unchanged, and the DLC map
// packs (RPCS3's dev_hdd0/game) are still needed. Same scan as the import: 4 levels, the same folders skipped.
namespace {
bool ps3_has(const std::string &dir, std::initializer_list<const char *> rels) {
    for (const char *r : rels)
        if (exists(join(dir, r))) return true;
    return false;
}
void ps3_scan(const std::string &dir, int depth, std::vector<std::string> &out) {
    out.push_back(dir);
    if (depth >= 4) return;
#ifndef _WIN32
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(port::path_utf8(dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        if (it->is_directory(e) && !it->is_symlink(e)) names.push_back(it->path().filename().string());
    }
    std::sort(names.begin(), names.end());   // NTFS lists names sorted; Linux in no order
    for (const std::string &n : names) {
        std::string l = n;
        for (auto &c : l) c = (char)tolower((unsigned char)c);
        if (l == "movie1" || l == "gallery1" || l == "cinema23" || l == "cinema5" || l == "users" || l == "http-cache")
            continue;
        ps3_scan(join(dir, n), depth + 1, out);
    }
#else
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wide(join(dir, "*")).c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const std::string n = utf8(fd.cFileName);
        std::string l = n;
        for (auto &c : l) c = (char)tolower((unsigned char)c);
        if (n == "." || n == ".." || l == "movie1" || l == "gallery1" || l == "cinema23" || l == "cinema5" || l == "users" ||
            l == "http-cache")
            continue;
        ps3_scan(join(dir, n), depth + 1, out);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#endif
}
}  // namespace

std::vector<std::string> u3_import_folders(const std::vector<std::string> &roots) {
    std::vector<std::string> keep;
    bool goty = false;
    for (const auto &root : roots) {
        std::vector<std::string> dirs;
        ps3_scan(root, 0, dirs);
        for (const auto &d : dirs) {
            std::string base = d.substr(d.find_last_of("\\/") + 1);
            for (auto &c : base) c = (char)toupper((unsigned char)c);
            if (base != "USRDIR" && !ps3_has(d, {"build/main", "dlc-patch18.psarc", "net18.bin"})) continue;
            const bool disc = ps3_has(d, {"build/main/pak23.psarc", "build/main/actor33.psarc"});
            const bool other = disc || ps3_has(d, {"dlc-patch18.psarc", "dlc-patch13.psarc", "net18.bin",
                                                   "build/main/actor-parts-7.psarc"});
            if (disc && exists(join(d, "goty-dlc.psarc"))) goty = true;
            if (other && std::find(keep.begin(), keep.end(), d) == keep.end()) keep.push_back(d);
        }
    }
    return goty ? keep : roots;
}

// u3import's arguments for a game folder, the player's PS3 folders and the data folder (the import, and with server the
// server phase Uncharted 3 runs itself). Only the server phase gets the community server DNS: the import (first import,
// update, repair, image) contacts no server and reads only the player's own copies; whatever comes from the server is
// downloaded and converted in the game when the player plays online.
std::string ps3_data(const std::string &game);
std::string ps3_games(const std::string &game);
void settings_export();   // LAUNCHER: Settings (below)
void settings_import();
void settings_pending();
bool ps3_preparing(const std::string &game);
std::string ps3_prep_status(const std::string &game);
void ps3_prepare(const std::string &game, std::function<void()> then, bool package = false,
                 std::function<void(const std::string &)> fail = nullptr);
std::vector<std::string> ps3_found_installs(const std::vector<std::string> &chosen);
std::string u3_elf_path(const std::string &chosen, const std::vector<std::string> &folders);
// an EBOOT.elf named in launcher.json (chosen by hand before 0.86.039) or in an import's state; "" once that file is
// gone, so the launcher looks for one in the game folder again or decrypts it at Import
std::string elf_named(const Value &from, const char *key) {
    const std::string path = text(from, key);
    return !path.empty() && is_file(path) ? path : std::string();
}
std::string u2_elf_path(const std::string &chosen, const std::string &ps3);
std::vector<std::string> u3_import_args(const std::string &game, const std::vector<std::string> &folders, const std::string &data,
                                        bool server = false) {
    std::vector<std::string> cmd = {u3import_exe(), "--ps4", game, "--data", data, "--port", g.root};
    const std::string update = update_dir();
    if (!update.empty()) { cmd.push_back("--ps4-update"); cmd.push_back(update); }
    std::vector<std::string> all = folders;   // and the update the launcher installed at Import (ps3_prepare)
    if (is_dir(ps3_games("u3")) && std::find(all.begin(), all.end(), ps3_games("u3")) == all.end()) all.push_back(ps3_games("u3"));
    for (const std::string &t : ps3_found_installs(folders))   // an update installed inside the game folder's dump
        if (is_file(join(join(t, "USRDIR"), "dlc-patch18.psarc")) && std::find(all.begin(), all.end(), t) == all.end())
            all.push_back(t);
    for (auto &f : u3_import_folders(all)) { cmd.push_back("--ps3-u3"); cmd.push_back(f); }   // GOTY disc first
    if (!text(g.config, "u3mp_ps3_u2").empty()) { cmd.push_back("--ps3-u2"); cmd.push_back(text(g.config, "u3mp_ps3_u2")); }
    std::string elf = elf_named(g.config, "u3mp_ps3_elf");
    if (elf.empty()) {   // else one the launcher decrypted itself (the import finds the player's own EBOOT.elf by itself)
        const std::string own = u3_elf_path("", folders);
        if (known_builds::bytes_of(port::path_utf8(own)) == known_builds::U3_PS3_119_ELF) elf = own;
    }
    if (!elf.empty()) { cmd.push_back("--ps3-elf"); cmd.push_back(elf); }
    if (server) { cmd.push_back("--dns"); cmd.push_back(server_dns()); }
    return cmd;
}

// The server phase (u3import --server-only) as Uncharted 3 runs it itself when the player picks Play Online
// (UNCHARTED_U3MP_SYNC, gow3_pc runtime_level_sync.cpp): the server's game data checked and downloaded, then converted
// while the Connecting page says "Syncing Level Data...", as PS3 downloads its live data there. Empty without a game
// folder.
std::vector<std::string> u3_server_command() {
    const std::string game = game_dir();
    if (!is_game_dir(game)) return {};
    std::vector<std::string> folders;
    if (const Value *f = g.config.get("u3mp_ps3_u3"))
        for (auto &x : f->items) if (x.kind == Value::String && is_dir(x.s)) folders.push_back(x.s);
    std::vector<std::string> cmd = u3_import_args(game, folders, u3_data(), true);
    cmd.push_back("--server-only");
    return cmd;
}

void u3_import(bool silent, bool image_only, const std::string &reason, const std::string &keep) {
    if (u3_running() || ps3_preparing("u3")) {
        if (!silent) tell("info", "The import is already running.");
        return;
    }
    // an automatic update (silent) that cannot start tells nobody: the reason goes to the status line, and it is tried
    // again (retry_update)
    const auto refuse = [silent](const std::string &why) {
        if (!silent) return;
        g.u3.wait = why;
        g.u3.retry = true;
    };
    const std::string game = game_dir();
    if (!is_game_dir(game)) {
        if (!silent) tell("info", "Choose your PS4 Uncharted: The Nathan Drake Collection folder first (SETUP -> Change game folder).");
        refuse("The PS4 game folder is not found: check SETUP -> Change game folder (or connect its drive).");
        return;
    }
    if (!update_ok()) {   // the multiplayer image is made from update 1.02
        if (!silent) tell("info", UPDATE_FIRST);
        return;
    }
    std::vector<std::string> folders;
    if (const Value *f = g.config.get("u3mp_ps3_u3"))
        for (auto &x : f->items) if (x.kind == Value::String && is_dir(x.s)) folders.push_back(x.s);
    const Value s = u3_state();
    const Value *kept_v = s.get("ps3_kept");
    const bool kept = kept_v && truthy(kept_v->get("complete"));
    if (folders.empty() && !image_only && !kept && keep != "off") {
        if (!silent) tell("info", "Add your PS3 Uncharted 3 folder(s) first: the game disc's folder and RPCS3's dev_hdd0/game.");
        refuse("Your PS3 Uncharted 3 folders are not found: connect their drive, or add them again on the Multiplayer tab.");
        return;
    }
    const std::string data = u3_data();
#ifdef _WIN32
    SHCreateDirectoryExW(nullptr, wide(data).c_str(), nullptr);
    ULARGE_INTEGER free_bytes{};
    if (!GetDiskFreeSpaceExW(wide(data).c_str(), &free_bytes, nullptr, nullptr)) {
        if (!silent) tell("error", "The multiplayer data folder can't be used:\n" + data);
        refuse("The multiplayer data folder can't be used: " + data + ".");
        return;
    }
#else
    struct { unsigned long long QuadPart; } free_bytes{};   // the field of the Windows body's ULARGE_INTEGER
    {
        std::error_code ec;
        fs::create_directories(port::path_utf8(data), ec);
        const fs::space_info room = fs::space(port::path_utf8(data), ec);
        if (ec) {
            if (!silent) tell("error", "The multiplayer data folder can't be used:\n" + data);
            refuse("The multiplayer data folder can't be used: " + data + ".");
            return;
        }
        free_bytes.QuadPart = (unsigned long long)room.available;
    }
#endif
    auto start = [silent, image_only, reason, keep, game, folders, data, refuse]() {
        std::vector<std::string> cmd = u3_import_args(game, folders, data);
        if (image_only) cmd.push_back("--image-only");
        if (!keep.empty()) cmd.push_back("--keep-ps3-" + keep);
        else if (truthy(g.config.get("u3mp_keep_ps3"))) cmd.push_back("--keep-ps3");
        const std::string log = join(data, "import.log");
        const bool append = !keep.empty();
        const long long log_start = append && is_file(log) ? size_of_file(log) : 0;
        std::string error;
        ProcessHandle proc = spawn_logged(cmd, g.u3mp_dir, log, append, error);
        if (!proc) {
            if (!silent) tell("error", "Could not start the import:\n" + error);
            refuse("The import could not start: " + error + ".");
            return;
        }
        if (g.u3.proc) close_process(g.u3.proc);
        g.u3.proc = proc;
        g.u3.automatic = silent ? reason : "";
        g.u3.log_pos = log_start;   // a keep run appends to the import log: only its lines
        g.u3.n = g.u3.total = 0;
        g.u3.prep.clear();
        g.u3.prep_n = g.u3.prep_total = 0;
        g.u3.wait.clear();
        g.u3.retry = false;
        g.u3.step = silent ? "Updating the multiplayer files: " + reason + "..."
                           : keep == "only" ? "Keeping the PS3 files..." : !keep.empty() ? "Removing the kept PS3 files..."
                                                                                       : "Starting the import...";
    };
    // the player's Import: first the PS3 update from Sony and the EBOOT (ps3_prepare), then the import
    const std::function<void()> go = !silent && !image_only && keep.empty() ? std::function<void()>([start] { ps3_prepare("u3", start); })
                                                                          : std::function<void()>(start);
    const double free_gb = (double)free_bytes.QuadPart / (1024.0 * 1024.0 * 1024.0);
    if (free_gb < 12 && !image_only && keep.empty()) {
        const std::string anchor = data.size() >= 3 && data[1] == ':' ? data.substr(0, 3) : data;
        if (silent) {   // an update never starts without the room
            refuse(anchor + " has " + fixed(free_gb, 0) + " GB free; the update needs about 12 GB. Free up space there.");
            return;
        }
        ask("yesno", anchor + " has " + fixed(free_gb, 0) + " GB free; the import needs about 12 GB. Start anyway?",
            [go](const Value &yes) { if (yes.truthy()) go(); });
        return;
    }
    go();
}

// A game's multiplayer folder moves to a newly picked place: the import there (state.json) is moved along on the same
// drive (one rename, instant), so no old copy stays behind. On another drive it is not copied (about 9 GB): it stays
// where it is and the player is told, and the import runs in the new place. Returns false when the folder should not
// change (the move failed, for example while the game has files of it open).
bool move_import(const std::string &from, const std::string &to) {
    if (lower(as_path(from)) == lower(as_path(to)) || !is_file(join(from, "state.json"))) return true;
    if (is_file(join(to, "state.json"))) {
        tell("info", "The new folder already holds an import, which is used from now on. The one in " + from +
                         " is not used any more: delete it there when you no longer need it.");
        return true;
    }
#ifdef _WIN32
    RemoveDirectoryW(wide(to).c_str());   // an empty folder of that name is in the way of the rename (others are kept)
    const bool moved = MoveFileExW(wide(from).c_str(), wide(to).c_str(), 0) != 0;
#else
    std::error_code moving;
    fs::remove(port::path_utf8(to), moving);   // only an empty folder goes
    fs::rename(port::path_utf8(from), port::path_utf8(to), moving);
    const bool moved = !moving;
#endif
    if (moved) {
        // state.json names its files by full path (the image, the overlays): they now start with the new folder
        const std::string state = join(to, "state.json"), old_low = lower(as_path(from));
        Value s;
        if (json::parse(read_file(state), s) && s.is_object()) {
            std::function<void(Value &)> rebase = [&](Value &v) {
                if (v.kind == Value::String) {
                    const std::string low = lower(v.s);
                    if (low.compare(0, old_low.size(), old_low) == 0 &&
                        (low.size() == old_low.size() || low[old_low.size()] == '\\' || low[old_low.size()] == '/'))
                        v.s = as_path(to) + v.s.substr(old_low.size());
                }
                for (auto &x : v.items) rebase(x);
                for (auto &f : v.fields) rebase(f.second);
            };
            rebase(s);
            const std::string body = json::dump(s, false), tmp = state + ".tmp";
#ifdef _WIN32
            HANDLE f = CreateFileW(wide(tmp).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            DWORD n = 0;
            const bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, body.data(), (DWORD)body.size(), &n, nullptr) && n == body.size();
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
            if (!ok || !MoveFileExW(wide(tmp).c_str(), wide(state).c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(wide(tmp).c_str());
#else
            port::write_atomic(port::path_utf8(state), body.data(), body.size());
#endif
        }
        return true;
    }
#ifdef _WIN32
    const DWORD code = GetLastError();
    const bool other_drive = code == ERROR_NOT_SAME_DEVICE;
#else
    const int code = moving.value();
    const bool other_drive = moving == std::errc::cross_device_link;
#endif
    if (other_drive) {
        tell("info", "The new folder is on another drive, so the import is made there again. The old files stay in " +
                         from + ": delete them there when the new import has finished.");
        return true;
    }
#ifdef _WIN32
    const char *const error_kind = " (Windows error ";
#else
    const char *const error_kind = " (error ";
#endif
    tell("info", "The multiplayer files could not be moved from " + from + error_kind + std::to_string(code) +
                     "). Close the game and anything that has the folder open, then pick the folder again.");
    return false;
}

// marks <data>/recipe-next as stopped: the importer deletes that copy at its next run (u3import.exe discard_next)
static void u3_mark_next_stopped(const char *why) {
    const std::string next = join(u3_data(), "recipe-next");
    if (!is_dir(next)) return;
#ifdef _WIN32
    HANDLE f = CreateFileW(wide(join(next, ".stopped")).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD n = 0;
        WriteFile(f, why, (DWORD)strlen(why), &n, nullptr);
        CloseHandle(f);
    }
#else
    port::write(port::path_utf8(join(next, ".stopped")), why, std::strlen(why));
#endif
}

// Automatic updates: a newer launcher goes first (updates.cpp asks with "stop_staged_imports"). An Uncharted 3 import
// update builds in its own copy (<data>/recipe-next, state "staging") while the current files stay as they are, so it
// is stopped and marked; the importer then deletes that copy (u3import.exe) and the new launcher runs the update again.
// A first import, or an update made in place (too little disk space), writes the import itself: it is left to finish.
void u3_stop_staged() {
    if (!u3_running()) return;
    const Value s = u3_state();
    if (!truthy(s.get("staging"))) return;
    long long pid = 0;
    if (process_running(g.u3.proc)) pid = process_id(g.u3.proc);
    else if (const Value *p = s.get("pid")) pid = p->kind == Value::Int ? p->i : 0;
    if (!pid) return;
    kill_tree(pid);
    u3_mark_next_stopped("launcher update\n");
    g.u3.step = "Import update stopped: the launcher updates first, then runs it again.";
    g.u3.retry = true;   // if that launcher does not install after all, this one starts the update again
}

void u3_cancel() {
    long long pid = 0;
    if (process_running(g.u3.proc)) pid = process_id(g.u3.proc);
    else if (const Value *p = u3_state().get("pid")) pid = p->kind == Value::Int ? p->i : 0;
    if (!pid) return;
    ask("yesno", "Stop the import? Finished steps are kept; Import continues it.", [pid](const Value &yes) {
        if (!yes.truthy()) return;
        const bool staging = truthy(u3_state().get("staging"));
        kill_tree(pid);
        // an update built in its own copy: that copy is dropped at the next run (which makes a new one); the current
        // files stay as they are
        if (staging) u3_mark_next_stopped("stopped by the player\n");
        g.u3.step = "Import stopped.";
    });
}

void u3_keep_ps3(bool on) {   // keep only the PS3 files updates need (u3import.exe --keep-ps3-only / --keep-ps3-off does the work)
    const Value s = u3_state();
    const Value *kept_v = s.get("ps3_kept");
    const bool kept = kept_v && truthy(kept_v->get("complete"));
    bool any_folder = false;
    if (const Value *f = g.config.get("u3mp_ps3_u3"))
        for (auto &x : f->items) any_folder = any_folder || (x.kind == Value::String && is_dir(x.s));
    auto apply = [on]() {
        if (u3_running()) {
            tell("info", "The import is running. Change this when it has finished.");
            return;
        }
        change_config("u3mp_keep_ps3", Value::boolean(on));
        const std::string status = text(u3_state(), "status");
        if (on && (status == "imported" || status == "partial")) u3_import(false, false, "", "only");
        else if (!on && exists(join(u3_data(), "ps3-kept"))) u3_import(false, false, "", "off");
    };
    if (!on && kept && !any_folder) {
        ask("yesno", "Your PS3 Uncharted 3 folders are not there any more, so the kept PS3 files are the only copy the "
                     "import can use. Turning this off deletes them, and updates then need your PS3 game again.\n\n"
                     "Turn it off anyway?",
            [apply](const Value &yes) { if (yes.truthy()) apply(); });
        return;
    }
    apply();
}

// the import's output: its progress events (@U3MP / @U2MP lines) since the last read
template <typename OnEvent> void read_events(Import &imp, const std::string &log, const char *marker, OnEvent on_event) {
    if (!is_file(log)) return;
    const long long size = size_of_file(log);
    if (size < imp.log_pos) imp.log_pos = 0;   // a new run rewrote the file
    const std::string chunk = read_file(log, imp.log_pos);
    const size_t cut = chunk.rfind('\n');
    if (cut == std::string::npos) return;
    imp.log_pos += (long long)cut + 1;
    for (auto &line : lines_of(chunk.substr(0, cut + 1))) {
        if (line.compare(0, std::strlen(marker), marker) != 0) continue;
        Value ev;
        if (json::parse(line.substr(std::strlen(marker)), ev) && ev.is_object()) on_event(ev);
    }
}
double num(const Value *v) { return !v ? 0 : v->kind == Value::Float ? v->f : (double)v->i; }

void u3_poll() {
    read_events(g.u3, join(u3_data(), "import.log"), "@U3MP ", [](const Value &ev) {
        const std::string phase = text(ev, "phase");
        if (phase == "image") {   // a run's first event: nothing prepared yet
            g.u3.step = "Multiplayer image: " + text(ev, "status");
            g.u3.prep.clear();
            g.u3.prep_n = g.u3.prep_total = 0;
        } else if (phase == "prepare") {   // an update's work before its first step (u3import prepare_event)
            g.u3.prep = text(ev, "note");
            g.u3.prep_n = num(ev.get("n"));
            g.u3.prep_total = num(ev.get("total"));
            g.u3.step = g.u3.prep + (g.u3.prep_total > 0 ? " (" + std::to_string((long long)g.u3.prep_n) + "/" +
                                                               std::to_string((long long)g.u3.prep_total) + ")" : std::string("..."));
        } else if (phase == "recipe" && ev.get("step")) {
            g.u3.n = num(ev.get("step")) - (text(ev, "status") != "running" ? 0 : 1);
            g.u3.total = num(ev.get("total"));
            g.u3.step = "Step " + std::to_string((long long)num(ev.get("step"))) + "/" + std::to_string((long long)num(ev.get("total"))) +
                        ": " + text(ev, "title").substr(0, 90);
        } else if (phase == "ps3keep" || (phase == "data2" && !text(ev, "note").empty())) {
            g.u3.step = text(ev, "note");   // data2: the game-data download through the community server DNS
        } else if (phase == "server") {   // the server phase the game ran (its lines are added to the import log)
            g.u3.step = "Server data: " + text(ev, "note");
        } else if (phase == "done") {
            g.u3.n = g.u3.total;
            const std::string status = text(ev, "status");
            g.u3.step = status == "imported" || status == "partial" ? "Import finished." : "Import failed: " + text(ev, "error");
        }
    });
    if (g.u3.proc && !process_running(g.u3.proc)) {
        close_process(g.u3.proc);
        g.u3.proc = nullptr;
        g.u3.automatic.clear();
    }
    const bool running = u3_running();
    retry_update(g.u3, running, !running && !u3_pending(u3_state()).empty(), u3_auto_update);
    gate();
}

bool u3_confirm_play();
bool u2_confirm_play();

// ------------------------------------------------------------------------------------------------ Uncharted 2 multiplayer

// the "U2 Multiplayer" folder (laid out like "U3 Multiplayer": state.json, import.log, image, recipe, tools): as for
// Uncharted 3, the one the player picked in the launcher, else "U2 Multiplayer" in the launcher's folder (portable,
// GitHub #66). An import made where earlier versions put it keeps being used: next to a picked U3 folder (before
// 0.10.123 U2 followed it) or in the old AppData place. The player's own U2 files (progression, cinema) stay in the
// user folder.
std::string u2_dir() {
    const std::string chosen = text(g.config, "u2mp_data");
    if (!chosen.empty()) return as_path(chosen);
    if (!text(g.config, "u3mp_data").empty()) {
        const std::string beside = join(parent_of(u3_data()), "U2 Multiplayer");
        if (is_file(join(beside, "state.json"))) return as_path(beside);
    }
    return as_path(sys("u2mp_default_data", g.data));
}
// the converted files the game lays over its own (recipe/work/u2data/...)
std::string u2_files() { return join(join(u2_dir(), "recipe"), "work"); }
Value u2_state() { return read_json(join(u2_dir(), "state.json")); }
bool u2_running() {
    if (process_running(g.u2.proc)) return true;
    const Value s = u2_state();
    return text(s, "status") == "running" && pid_alive(s.get("pid"), "u2import");
}
std::string u2_shipped_id() {
    if (!g.u2_shipped_known) {
        // the installed import's fingerprint (u2mp/bin/u2import.exe --shipped-id), compared with state.json recipe_id
        auto r = run({join(join(join(g.root, "u2mp"), "bin"), port::program_name("u2import.exe")), "--shipped-id"}, 120000, join(join(g.root, "u2mp"), "bin"));
        g.u2_shipped = r.first == 0 ? strip(r.second) : "";
        g.u2_shipped_known = true;
    }
    return g.u2_shipped;
}
bool u2_pending(const Value &s) {
    const std::string status = text(s, "status");
    if (status != "imported" && status != "partial") return false;
    if (!is_file(join(u2_dir(), "import.log"))) return false;   // a state.json copied in is not an import of this PC
    const std::string shipped = u2_shipped_id();
    return !shipped.empty() && text(s, "recipe_id") != shipped && text(s, "update_failed_for") != shipped;
}
std::string u2_block_reason() {
    if (!update_ok()) return "";   // without update 1.02 the game starts without multiplayer (play): nothing to wait for
    const Value s = u2_state();
    if (u2_running()) return truthy(s.get("recipe_id")) || truthy(s.get("updating")) ? "running" : "";
    if (u2_pending(s)) return "pending";
    return "";   // the server's data: the game syncs it when the player picks Multiplayer (u2_server_command)
}

// a folder that holds a game-data folder (<title id>DATA2, e.g. NPUA80698DATA2)
bool has_data2(const std::string &folder) {
    std::error_code ec;
    for (std::filesystem::directory_iterator it(port::path_utf8(folder), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string n = port::utf8(it->path().filename());
        std::error_code e;
        if (it->is_directory(e) && n.size() >= 5 && lower(n.substr(n.size() - 5)) == "data2") return true;
    }
    return false;
}
// the PS3 game-data folder: the RPCS3 row's folder when it holds <id>DATA2 folders, else a folder holding them above
// the chosen game folders, else ""
std::string u2_data_folder() {
    const std::string chosen = text(g.config, "u2mp_ps3_data");
    if (!chosen.empty() && is_dir(chosen) && has_data2(chosen)) return chosen;
    std::vector<std::string> candidates = {text(g.config, "u2mp_ps3")};
    if (const Value *f = g.config.get("u3mp_ps3_u3")) for (auto &x : f->items) candidates.push_back(text(&x));
    for (auto &folder : candidates) {
        if (folder.empty()) continue;
        std::string q = as_path(folder);
        for (int up = 0; up <= 5; ++up) {
            if (is_dir(q) && has_data2(q)) return q;
            const std::string p = parent_of(q);
            if (p == q) break;
            q = p;
        }
    }
    return "";
}

// The Uncharted 2 map packs the GOTY copy lacks (u2import --ps3-dlc): RPCS3 installs every Uncharted 2 release's DLC in
// dev_hdd0/game/<title id>/USRDIR/build/main (dlc-map1.psarc, dlc-map2.psarc, as archives or unpacked folders; a store
// copy's "All DLC" package installs both as all-dlc.psarc). The game
// folder first (the player's Uncharted 2 game folder, then its own title's install), then every release's install
// (ps3titles.h: the player's PS3 folders, up to five levels above them, and their dev_hdd0/game; title ids in the fixed
// U2 order, US first). The map pack archives are byte-identical in every region's install; the import checks every file
// it takes by the import list's SHA-1 and reads only the map packs from that folder (never its region's title updates).
// A folder with both packs wins; else the first with one of them (that pack is imported, the other one's maps stay off).
struct U2Dlc { std::string id, folder; int packs = 0; };   // empty when none is found; packs: 1, 2 or 3 = both
U2Dlc u2_dlc_source() {
    const std::string game = text(g.config, "u2mp_ps3");
    std::vector<port::fs::path> roots;
    for (const std::string &r : {text(g.config, "u2mp_ps3_data"), game, text(g.config, "u3mp_ps3_u2")})
        if (!r.empty()) roots.push_back(port::path_utf8(as_path(r)));
    if (const Value *f = g.config.get("u3mp_ps3_u3"))
        for (auto &x : f->items)
            if (!text(&x).empty()) roots.push_back(port::path_utf8(as_path(text(&x))));
    roots.push_back(port::path_utf8(ps3_games("u2")));   // the packages the launcher installed (ps3_install)
    auto packs = [](const std::string &folder) {   // 0 none, 1 or 2 = one of them, 3 = both
        const std::string main = join(join(join(folder, "USRDIR"), "build"), "main");
        int n = 0;
        for (int k = 1; k <= 2; ++k) {
            const std::string part = "dlc-map" + std::to_string(k);
            if (is_file(join(main, part + ".psarc")) || is_dir(join(main, part))) n |= k;
        }
        return is_file(join(main, "all-dlc.psarc")) ? 3 : n;   // a store copy's "All DLC" archive: both packs
    };
    // the game folder's own title id: the folder's name, or its [BCUS98123]-style tag
    std::string own;
    if (!game.empty()) {
        const std::string name = port::utf8(port::path_utf8(as_path(game)).filename());
        const std::string k = ps3titles::key(name);
        for (const std::string &id : ps3titles::u2_ids())
            if (k == id || k.find("[" + id + "]") != std::string::npos) own = id;
    }
    std::vector<std::pair<std::string, std::string>> cands;   // (title id, folder), in the order they are taken
    if (!game.empty()) cands.push_back({own, as_path(game)});
    std::vector<std::string> ids;
    if (!own.empty()) ids.push_back(own);
    for (const std::string &id : ps3titles::u2_ids())
        if (id != own) ids.push_back(id);
    for (const auto &[id, folder] : ps3titles::find(roots, ids)) cands.push_back({id, port::utf8(folder)});
    for (int want : {3, 1, 2})   // both packs first, then any folder with one of them
        for (const auto &[id, folder] : cands)
            if ((packs(folder) & want) == want) return {id, folder, packs(folder)};
    return {};
}

// the Uncharted 2 import (u2mp/patcher/importer, C++): u2mp/bin/u2import.exe of the package
std::string u2import_exe() { return join(join(join(g.root, "u2mp"), "bin"), port::program_name("u2import.exe")); }

// the PS3 Uncharted 2 folder the imports read ("" none chosen): its own, else the one chosen for Uncharted 3's import
// (the page shows it)
std::string u2_ps3_folder() {
    const std::string ps3 = text(g.config, "u2mp_ps3");
    return ps3.empty() ? text(g.config, "u3mp_ps3_u2") : ps3;
}

// u2import's arguments for the player's folders (the import, and with server the server phase Uncharted 2 runs itself).
// Only the server phase gets the community server DNS: the import contacts no server (u3_import_args).
std::vector<std::string> u2_import_args(const std::string &ps3, bool server = false) {
    std::vector<std::string> cmd = {u2import_exe(), "--ps4", game_dir(), "--ps3", ps3, "--out", u2_dir()};
    const std::string data = u2_data_folder();   // the game data folder (net-patch9 and the spawn paks: GOTY's first)
    if (!data.empty()) { cmd.push_back("--ps3-data"); cmd.push_back(data); }
    // the map packs GOTY lacks, from any release's RPCS3 install (the import logs the folder: "PS3 map packs: from ...");
    // none found: a GOTY-only import as before
    const U2Dlc dlc = u2_dlc_source();
    if (!dlc.folder.empty()) { cmd.push_back("--ps3-dlc"); cmd.push_back(dlc.folder); }
    // the server phase only: the Uncharted 2 community server DNS the game data (NPUA80698DATA2) is downloaded through
    if (server) { cmd.push_back("--dns"); cmd.push_back(server_dns()); }
    std::string elf = elf_named(g.config, "u2mp_ps3_elf");   // else the import looks for USRDIR/EBOOT.elf
    if (elf.empty()) {   // or the one the launcher decrypted itself
        const std::string own = u2_elf_path("", ps3);
        const uint64_t n = known_builds::bytes_of(port::path_utf8(own));
        if (n == known_builds::U2_PS3_110_ELF || n == known_builds::U2_PS3_109_ELF) elf = own;
    }
    if (!elf.empty()) { cmd.push_back("--ps3-elf"); cmd.push_back(elf); }
    return cmd;
}

// The server phase (u2import --server-only) as Uncharted 2 runs it itself when the player picks Multiplayer
// (UNCHARTED_U2MP_SYNC, gow3_pc runtime_level_sync.cpp): the server's game data (net-patch9.bin, the maps' spawn
// packages) checked and downloaded, then converted on the Connecting page, as PS3 GOTY downloads them when it goes
// online. Empty without a PS3 folder or the importer.
std::vector<std::string> u2_server_command() {
    const std::string ps3 = u2_ps3_folder();
    if (ps3.empty() || !is_file(u2import_exe())) return {};
    std::vector<std::string> cmd = u2_import_args(ps3, true);
    cmd.push_back("--server-only");
    // the player's NP ticket for the server's ticket check: the online library keeps this file while Uncharted 2 runs
    // and its account is signed in (none otherwise: the download then goes without it)
    cmd.push_back("--ticket");
    cmd.push_back(join(g.user_dir, "u2-ticket.bin"));
    return cmd;
}

// an automatic update (silent) that cannot start tells nobody: the reason goes to the status line, and it is tried
// again (retry_update)
void u2_refuse(bool silent, const std::string &why) {
    if (!silent) return;
    g.u2.wait = why;
    g.u2.retry = true;
}
void u2_start(bool silent, const std::string &reason, const std::string &keep);
// keep: "" (an import or update; with u2mp_keep_ps3 on it also keeps the PS3 files), "only" (just keep them now),
// "off" (delete the kept copies): u2import.exe --keep-ps3 / --keep-ps3-only / --keep-ps3-off, as for Uncharted 3
void u2_import(bool silent, const std::string &reason = "", const std::string &keep = "") {
    if (u2_running() || ps3_preparing("u2")) {
        if (!silent) tell("info", "The import is already running.");
        return;
    }
    if (!update_ok()) {   // Uncharted 2's multiplayer runs on update 1.02, as Uncharted 3's
        if (!silent) tell("info", UPDATE_FIRST);
        return;
    }
    const std::string ps3 = u2_ps3_folder();
    if (ps3.empty()) {
        if (!silent) tell("info", "Choose your PS3 Uncharted 2 folder first.");
        u2_refuse(silent, "Your PS3 Uncharted 2 folder is not found: connect its drive, or choose it again on the Multiplayer tab.");
        return;
    }
    if (!is_file(u2import_exe())) {
        if (!silent) tell("error", "The Uncharted 2 importer (u2mp\\bin\\u2import.exe) is missing from the launcher folder.");
        u2_refuse(silent, "The Uncharted 2 importer is missing from the launcher folder: install the launcher again.");
        return;
    }
    if (!silent && keep.empty()) {   // the player's Import: first the PS3 update from Sony and the EBOOT (ps3_prepare)
        ps3_prepare("u2", [reason] { u2_start(false, reason, ""); });
        return;
    }
    u2_start(silent, reason, keep);
}
// u2_import's second part: the import itself
void u2_start(bool silent, const std::string &reason, const std::string &keep) {
    const std::string ps3 = u2_ps3_folder();
    const std::string out = u2_dir();
#ifdef _WIN32
    SHCreateDirectoryExW(nullptr, wide(out).c_str(), nullptr);
#else
    port::ensure_dir(port::path_utf8(out));
#endif
    std::vector<std::string> cmd = u2_import_args(ps3);
    if (silent) cmd.push_back("--update");
    if (!keep.empty()) cmd.push_back("--keep-ps3-" + keep);
    else if (truthy(g.config.get("u2mp_keep_ps3"))) cmd.push_back("--keep-ps3");
    const std::string run_log = join(out, "launcher-run.log");
    std::string error;
    ProcessHandle proc = spawn_logged(cmd, join(join(g.root, "u2mp"), "bin"), run_log, false, error);
    if (!proc) {
        if (!silent) tell("error", "Could not start the import:\n" + error);
        u2_refuse(silent, "The import could not start: " + error + ".");
        return;
    }
    if (g.u2.proc) close_process(g.u2.proc);
    g.u2.proc = proc;
    g.u2.wait.clear();
    g.u2.retry = false;
    g.u2.automatic = silent ? reason : "";
    g.u2.log_pos = 0;
    g.u2.n = g.u2.total = 0;
    g.u2.step = silent ? "Updating the multiplayer files: " + reason + "..."
                : keep == "only" ? "Keeping the PS3 files..." : !keep.empty() ? "Removing the kept PS3 files..."
                                                                : "Starting the import...";
}
// the Uncharted 2 Storage option: keep only the PS3 files updates need (the import does the work)
void u2_keep_ps3(bool on) {
    const Value s = u2_state();
    const Value *kept_v = s.get("ps3_kept");
    const bool kept = kept_v && truthy(kept_v->get("complete"));
    std::string ps3 = text(g.config, "u2mp_ps3");
    if (ps3.empty()) ps3 = text(g.config, "u3mp_ps3_u2");
    const bool folder = !ps3.empty() && is_dir(ps3);
    auto apply = [on]() {
        if (u2_running()) {
            tell("info", "The import is running. Change this when it has finished.");
            return;
        }
        change_config("u2mp_keep_ps3", Value::boolean(on));
        const std::string status = text(u2_state(), "status");
        if (on && (status == "imported" || status == "partial")) u2_import(false, "", "only");
        else if (!on && exists(join(u2_dir(), "ps3-kept"))) u2_import(false, "", "off");
    };
    if (!on && kept && !folder) {
        ask("yesno", "Your PS3 Uncharted 2 folder is not there any more, so the kept PS3 files are the only copy the "
                     "import has. Turning this off deletes them, and the next update will need your PS3 folder again. "
                     "Turn it off?",
            [apply](const Value &yes) { if (yes.truthy()) apply(); });
        return;
    }
    apply();
}

void u2_cancel() {
    long long pid = 0;
    if (process_running(g.u2.proc)) pid = process_id(g.u2.proc);
    else if (const Value *p = u2_state().get("pid")) pid = p->kind == Value::Int ? p->i : 0;
    if (!pid) return;
    ask("yesno", "Stop the import? Finished files are kept; Import continues it.", [pid](const Value &yes) {
        if (!yes.truthy()) return;
        kill_tree(pid);
        g.u2.step = "Import stopped.";
    });
}

void u2_auto_update() {
    if (!u2_running() && u2_pending(u2_state())) u2_import(true, "the launcher update changed the Uncharted 2 multiplayer files");
}

void u2_poll() {
    read_events(g.u2, join(u2_dir(), "launcher-run.log"), "@U2MP ", [](const Value &ev) {
        const std::string phase = text(ev, "phase");
        if (phase == "recipe" && ev.get("step")) {
            g.u2.steps_n = (long long)num(ev.get("step"));
            g.u2.steps_total = (long long)num(ev.get("total"));
            g.u2.n = num(ev.get("step")) - 1;
            g.u2.total = num(ev.get("total"));
            g.u2.step = "Step " + std::to_string(g.u2.steps_n) + "/" + std::to_string(g.u2.steps_total) + ": " +
                        text(ev, "title").substr(0, 90);
        } else if (phase == "item" && num(ev.get("total"))) {
            g.u2.n = (double)(g.u2.steps_n - 1) + num(ev.get("n")) / num(ev.get("total"));
            g.u2.total = (double)g.u2.steps_total;
            g.u2.step = "Step " + std::to_string(g.u2.steps_n) + "/" + std::to_string(g.u2.steps_total) + ": file " +
                        std::to_string((long long)num(ev.get("n"))) + "/" + std::to_string((long long)num(ev.get("total"))) +
                        ": " + text(ev, "key").substr(0, 80);
        } else if (phase == "data2" && !text(ev, "note").empty()) {
            g.u2.step = text(ev, "note");   // the game-data download through the U2 community server DNS
        } else if (phase == "server") {   // the server phase the game ran (its lines are added to the run log)
            if (!text(ev, "note").empty()) g.u2.step = "Server data: " + text(ev, "note");
        } else if (phase == "done") {
            g.u2.n = g.u2.total = 1;
            const std::string status = text(ev, "status");
            g.u2.step = status == "imported" || status == "partial" ? "Import finished." : "Import failed: " + text(ev, "error");
        }
    });
    if (g.u2.proc && !process_running(g.u2.proc)) {
        const int code = exit_code_of(g.u2.proc);
        close_process(g.u2.proc);
        g.u2.proc = nullptr;
        g.u2.automatic.clear();
        if (code != 0 && g.u2.step.compare(0, 14, "Import stopped") != 0 && g.u2.step.compare(0, 13, "Import failed") != 0)
            g.u2.step = "Import failed: see the import log.";
    }
    const bool running = u2_running();
    retry_update(g.u2, running, !running && u2_pending(u2_state()), u2_auto_update);
}

// PLAY: Uncharted 3 / 2 do not start while their multiplayer update is pending or running (a pending one starts now)
bool u3_confirm_play() {
    if (game_key() == "u2") return u2_confirm_play();
    if (game_key() != "u3") return true;
    if (u3_block_reason().empty()) return true;
    const std::string pending = u3_pending(u3_state());
    if (!pending.empty() && !u3_running())
        u3_import(true, pending == "image",
                  "the launcher update brought a new multiplayer " + std::string(pending == "image" ? "build" : "version"));
    gate();
    if (!g.u3.wait.empty())
        tell("info", "Uncharted 3's multiplayer update after the launcher update can't start yet.\n\n" + g.u3.wait +
                         " It starts by itself then. Uncharted 1 and 2 can be played meanwhile.");
    else
        tell("info", "Uncharted 3 is updating its multiplayer files after the launcher update.\n\nIt can be played as soon as the "
                     "update finishes (progress at the top of the launcher). Uncharted 1 and 2 can be played meanwhile.");
    return false;
}
bool u2_confirm_play() {
    if (u2_block_reason().empty()) return true;
    if (!u2_running() && u2_pending(u2_state())) u2_import(true, "the launcher update changed the Uncharted 2 multiplayer files");
    gate();
    if (!g.u2.wait.empty())
        tell("info", "Uncharted 2's multiplayer update after the launcher update can't start yet.\n\n" + g.u2.wait +
                         " It starts by itself then. Uncharted 1 and 3 can be played meanwhile.");
    else
        tell("info", "Uncharted 2 is updating its multiplayer files after the launcher update.\n\nIt can be played as soon as the "
                     "update finishes (progress at the top of the launcher). Uncharted 1 and 3 can be played meanwhile.");
    return false;
}

// ------------------------------------------------------------------------------------------------ the online section

Value online_host() {
    Value h = Value::object();
    h.set("game_alive", Value::boolean(g.playing));
    h.set("game", Value::text(game_key()));
    h.set("dns", Value::text(server_dns()));
    h.set("dns_u2", Value::text(server_dns()));
    return h;
}
// the game OVERVIEW's multiplayer box shows: the one picked at the top (Uncharted 1: Uncharted 3's)
std::string overview_online_game() { return tlou() ? "tlou" : game_key() == "u2" ? "u2" : "u3"; }
// each game's MULTIPLAYER tab, and the game a tab's online part belongs to ("": no such tab)
const char *mp_tab() { return tlou() ? "tlou_mp" : game_key() == "u2" ? "multiplayer" : "u3mp"; }
std::string mp_tab_game(const std::string &tab) {
    return tab == "tlou_mp" ? "tlou" : tab == "multiplayer" ? "u2" : tab == "u3mp" ? "u3" : "";
}
void online_apply(const Value &r) {
    if (const Value *c = r.get("config"))
        for (auto &f : c->fields)
            if (!g.config.get(f.first) || json::dump(*g.config.get(f.first), false) != json::dump(f.second, false))
                change_config(f.first, f.second);
}
// The online library (online/u3_online.dll, .so on Linux, .dylib on macOS; private, it ships separately) runs in the
// launcher's own process. One function takes a request (a JSON object, {"op": ...}) and returns its reply; replies to
// a hand-off carry secrets, so every buffer that held one is wiped (the library wipes its own when it frees them).
void wipe(std::string &s) {
    if (!s.empty()) port::zero(&s[0], s.size());
    s.clear();
}

// One request and its reply (null when the library is not loaded or the reply is no JSON)
Value online_request(const Value &request) {
    if (!g.online_call) return Value::null();
    std::string in = json::dump(request, false);
    char *raw = g.online_call(in.c_str());
    wipe(in);
    if (!raw) return Value::null();
    std::string line(raw);
    g.online_free(raw);
    Value reply;
    json::parse(line, reply);
    wipe(line);
    return reply;
}
Value online_op(const char *op, const std::string &game = std::string()) {
    Value r = Value::object();
    r.set("op", Value::text(op));
    if (!game.empty()) r.set("game", Value::text(game));
    return r;
}
// what an "out" reply holds (null when there is none)
Value online_out(const Value &reply) {
    const Value *out = reply.get("out");
    return out ? *out : Value::null();
}

void online_open() {
    const std::string path = join(join(g.u3mp_dir, "online"), port::library_name("u3_online"));
    if (!is_file(path)) return;
    void *lib = port::load_library(port::path_utf8(path));
    if (!lib) return;
    g.online_call = (char *(*)(const char *))port::symbol(lib, "u3_online_call");
    g.online_free = (void (*)(char *))port::symbol(lib, "u3_online_free");
    g.online_end = (void (*)(void))port::symbol(lib, "u3_online_end");
    if (!g.online_call || !g.online_free || !g.online_end) { g.online_call = nullptr; return; }
    if (num(online_request(online_op("hello")).get("abi")) < 1) { g.online_call = nullptr; return; }
    Value open = online_op("open"), state = Value::object();
    open.set("user_dir", Value::text(g.user_dir));
    state.set("dns", Value::text(server_dns()));
    state.set("dns_u2", Value::text(server_dns()));
    state.set("direct", Value::boolean(!g.direct.empty()));
    open.set("state", state);
    if (!truthy(online_request(open).get("ok"))) { g.online_call = nullptr; return; }
    g.online = true;
}
// The end of the launcher (its window is gone): a game still linked through a session's relay keeps it, so the
// library ticks on until no link is left (the launcher's process stays, without a window), then ends every session.
void online_close() {
    if (!g.online) return;
    g.online = false;
    g.online_end();
    g.online_call = nullptr;
}
void online_tick() {
    if (!g.online) return;
    Value tick = online_op("tick");
    tick.set("host", online_host());
    online_apply(online_out(online_request(tick)));
}
Value online_page(const std::string &game) {
    if (!g.online) return array();
    Value v = online_out(online_request(online_op("page", game)));
    return v.kind == Value::Array ? v : array();
}
// an online control on a MULTIPLAYER page (the page says which game's DNS, account and server it belongs to) or on
// OVERVIEW (the game picked at the top)
void online_act(const std::string &id, const std::string &kind, const Value &value) {
    if (!g.online) return;
    Value act = online_op("act", !mp_tab_game(g.tab).empty() ? mp_tab_game(g.tab) : overview_online_game());
    act.set("id", Value::text(id));
    act.set("kind", Value::text(kind));
    act.set("value", value);
    act.set("host", online_host());
    online_apply(online_out(online_request(act)));
}
void online_env(std::vector<std::pair<std::string, Value>> &env, const char *game) {
    if (!g.online) return;
    Value handoff = online_op("handoff", game);
    handoff.set("host", online_host());
    Value r = online_out(online_request(handoff));
    if (const Value *unset = r.get("unset")) for (auto &n : unset->items) env.push_back({text(&n), Value::null()});
    if (const Value *set = r.get("set")) for (auto &f : set->fields) env.push_back({f.first, f.second});
    for (auto &f : r.fields)   // the reply held the hand-off's secrets
        if (f.second.kind == Value::Object)
            for (auto &v : f.second.fields) if (v.second.kind == Value::String) wipe(v.second.s);
}

}  // namespace

namespace {

// ------------------------------------------------------------------------------------------------ presets and resets

Value page_act(const char *page, const std::string &id, const Value &state) {
    const std::string s = json::dump(state, false);
    auto t = text_call([&](char *o, int c) { return un_page_act(page, id.c_str(), "click", "null", s.c_str(), o, c); });
    Value v;
    json::parse(t.second, v);
    return v;
}

Value gpu_state() {
    Value gpu = Value::object();
    gpu.set("name", Value::text(g.gpu_name));
    gpu.set("recommended", Value::text(g.recommended));
    return gpu;
}

// a Quick Setup card's changes, saved the way a click on the card saves them
void apply_preset(const std::string &name) {
    Value state = Value::object();
    state.set("config", g.config);
    state.set("ini", g.ini);
    state.set("root", Value::text(g.root));
    state.set("gpu", gpu_state());
    const Value changes = page_act("setup", "native:setup:preset:" + name, state);
    if (const Value *ini = changes.get("ini")) for (auto &f : ini->fields) change_ini(f.first, f.second);
    if (const Value *game = changes.get("game")) for (auto &f : game->fields) change_game_setting(f.first, f.second);
}

// ------------------------------------------------------------------------------------------------ auto setup
// The Setup tab's Auto setup (GitHub #281). This PC as display.cpp un_machine_specs finds it (the card the game will
// use, video memory, RAM, processor threads, Arm or not) plus the window's screen; slow on some PCs, so start() runs it
// in the background.
std::string game_logs() {   // the games' logs, one per line: the newest one naming a graphics card decides
    std::string logs;
    for (const char *folder : {"uncharted", "big2-ps4_Shipping", "big3-ps4_Shipping", "tlou"})
        logs += (logs.empty() ? "" : "\n") + join(join(join(g.data, "analysis"), folder), "boot.log");
    return logs;
}
Value detect_specs(const std::string &logs) {
    Value specs;
    if (!json::parse(text_call([&](char *o, int c) { return un_machine_specs(port::arg(logs).c_str(), o, c); }).second, specs) ||
        !specs.is_object())
        specs = Value::object();
    return specs;
}
// how the game's settings held up in its last run (display.cpp un_perf_measure on its boot.log); {} without a log
Value measure_last_run(const std::string &game) {
    const char *folder = game == "u1" ? "uncharted" : game == "u2" ? "big2-ps4_Shipping" : game == "tlou" ? "tlou" : "big3-ps4_Shipping";
    const std::string log = join(join(join(g.data, "analysis"), folder), "boot.log");
    Value measured;
    if (!json::parse(text_call([&](char *o, int c) { return un_perf_measure(port::arg(log).c_str(), o, c); }).second, measured) ||
        !measured.is_object())
        measured = Value::object();
    return measured;
}
void add_screen(Value &specs) {
    for (const char *key : {"w", "h", "hz"}) {
        const Value *v = g.screen.get(key);
        specs.set(std::string("screen_") + key, Value::integer(v && v->kind == Value::Int ? v->i : 0));
    }
}

// Auto setup's settings (pages.cpp auto_setup) for all three games, each written as its Video tab writes them. Runs
// when the player presses the button, and once by itself on a new install (auto_setup_pending) when nothing was set.
void auto_setup_all() {
    if (g.specs.fields.empty()) {   // pressed before the look at the PC in the background ended
        g.specs = detect_specs(game_logs());
        add_screen(g.specs);
    }
    Value config_changes = Value::object();
    Value *games = g.config.get("games");
    for (const char *game : GAME_KEYS) {
        if (std::string(game) == "tlou") continue;   // these settings are the Collection's
        Value *entry = games ? games->get(game) : nullptr;
        if (!entry || !entry->is_object()) continue;
        Value config = g.config;
        config.set("game", Value::text(game));
        Value state = Value::object();
        state.set("config", config);
        state.set("ini", game == game_key() ? g.ini : read_ini(game));
        state.set("root", Value::text(g.root));
        state.set("specs", g.specs);
        state.set("measured", measure_last_run(game));
        const Value changes = page_act("setup", "native:setup:auto_apply", state);
        if (const Value *ini = changes.get("ini"))
            if (!ini->fields.empty()) {
                if (game == game_key()) {
                    for (auto &f : ini->fields) g.ini.set(f.first, f.second);
                    save_ini(*ini);
                } else
                    write_ini(game, *ini);
            }
        if (const Value *s = changes.get("game")) for (auto &f : s->fields) entry->set(f.first, f.second);
        if (const Value *c = changes.get("config")) config_changes = *c;
    }
    for (auto &f : config_changes.fields) g.config.set(f.first, f.second);
    if (!text(g.specs, "gpu").empty()) settings_chosen();   // a new install without a card found yet tries at the next start
    write_config();
}

Value default_game_settings() {
    Value d = Value::object();
    d.set("preset", Value::text("medium"));
    d.set("resolution", Value::text("1920x1080"));
    d.set("aspect", Value::text("16:9"));
    d.set("multithreaded", Value::boolean(tlou()));   // The Last of Us needs it for its frame rate
    d.set("save_profile", Value::text("1"));
    d.set("async_readback", Value::boolean(false));
    return d;
}
Value default_controls() {
    Value d = Value::object();
    d.set("controls", Value::null());
    d.set("mouse", Value::boolean(true));
    d.set("mouse_sens", Value::text("1.0"));
    d.set("mouse_invert", Value::boolean(false));
    d.set("prompts", Value::text("auto"));
    d.set("pad_controls", Value::null());
    d.set("mouse_aim_sens", Value::text("1.0"));
    d.set("mouse_vertical", Value::text("1.0"));
    d.set("mouse_invert_x", Value::boolean(false));
    d.set("vibration", Value::boolean(true));
    for (const char *zone : {"dead_zone_left", "dead_zone_right", "anti_dead_zone_left", "anti_dead_zone_right"})
        d.set(zone, Value::text("0"));
    return d;
}

void reset_settings() {
    ask("yesno", "Put " + game_name() + "'s settings back to " + (tlou() ? "their defaults?" : "the Medium preset?"), [](const Value &yes) {
        if (!yes.truthy()) return;
        if (tlou()) {   // no presets: they are the Collection's
            for (auto &f : default_controls().fields) game_settings().set(f.first, f.second);
            for (auto &f : g.ini_defaults.fields) g.ini.set(f.first, f.second);
            save_ini(g.ini);
            save_controls();
            return;
        }
        for (auto &f : default_game_settings().fields) game_settings().set(f.first, f.second);
        for (auto &f : default_controls().fields) game_settings().set(f.first, f.second);
        for (auto &f : g.ini_defaults.fields) g.ini.set(f.first, f.second);
        apply_preset("medium");
    });
}
void reset_controls() {
    ask("yesno", "Restore " + game_name() + "'s default keyboard, mouse and controller bindings?", [](const Value &yes) {
        if (!yes.truthy()) return;
        for (auto &f : default_controls().fields) game_settings().set(f.first, f.second);
        save_controls();
    });
}

// ------------------------------------------------------------------------------------------------ TOOLS' actions

std::string launcher_script() { return join(join(g.root, "launcher"), "uncharted_launcher.pyw"); }

Value games_list() {
    Value list = array();
    for (auto &game : g.games.items) {
        const bool last = text(game, "key") == "tlou";   // The Last of Us: with its own folder set, and its own pictures
        if (last && !is_tlou_dir(tlou_dir())) continue;
        Value e = Value::object();
        e.set("key", Value::text(text(game, "key")));
        e.set("name", Value::text(text(game, "name")));
        if (last) e.set("dir", Value::text(tlou_dir()));
        list.items.push_back(std::move(e));
    }
    return list;
}

// one action step after another (actions.cpp): its dialogs, settings, TOOLS' lines and its install's progress
void run_action(const std::string &name, const Value &value, long long step, const Value &data, const Value &answer,
                std::function<void(const Value &)> finished) {
    Value request = Value::object();
    request.set("name", Value::text(name));
    request.set("value", value);
    request.set("step", Value::integer(step));
    request.set("data", data);
    request.set("answer", answer);
    Value state = Value::object();
    state.set("root", Value::text(g.root));
    state.set("data", Value::text(g.data));
    // The Last of Us keeps its saves in a folder of its own (start.cpp, --user)
    const bool own = tlou() && (name == "open_saves" || name == "import_ps4_save");
    state.set("user_dir", Value::text(own ? join(g.user_dir, "tlou") : g.user_dir));
    state.set("game_dir", Value::text(own ? tlou_dir() : game_dir()));
    state.set("game_running", Value::boolean(g.playing));
    state.set("wine", Value::boolean(g.wine));
    state.set("python", Value::text(python_exe()));
    state.set("script", Value::text(launcher_script()));
    state.set("games", games_list());
    request.set("state", state);
    const Value reply = json_call(un_action, request);
    if (const Value *c = reply.get("config")) {
        for (auto &f : c->fields) g.config.set(f.first, f.second);
        if (!c->fields.empty()) write_config();
    }
    if (const Value *p = reply.get("progress")) {
        if (const Value *t = p->get("game_dir")) g.progress_game_dir = text(t);
        if (const Value *t = p->get("update")) g.progress_update = text(t);
    }
    const Value result = reply.get("result") ? *reply.get("result") : Value::null();
    const long long next = reply.get("step") ? reply.get("step")->i : 0;
    const Value next_data = reply.get("data") ? *reply.get("data") : Value::object();
    if (truthy(reply.get("work"))) {   // an install: its step on TOOLS' line until it ends
        const bool update_line = reply.get("progress") && reply.get("progress")->get("update");
        std::shared_ptr<std::function<void()>> watch = std::make_shared<std::function<void()>>();
        *watch = [name, value, next, next_data, finished, update_line, watch]() {
            Value state;
            json::parse(text_call([](char *o, int c) { return un_action_poll(o, c); }).second, state);
            if (truthy(state.get("running"))) {
                const std::string step_text = text(state, "text");
                if (!step_text.empty()) (update_line ? g.progress_update : g.progress_game_dir) = step_text;
                after(200, *watch);
            } else {
                run_action(name, value, next, next_data, Value::null(), finished);
            }
        };
        after(200, *watch);
        return;
    }
    if (const Value *d = reply.get("dialog")) {
        const std::string kind = text(*d, "kind");
        Answer go_on = [name, value, next, next_data, finished](const Value &a) { run_action(name, value, next, next_data, a, finished); };
        if (kind == "directory" || kind == "open")
            ask_path(kind.c_str(), text(*d, "title"), text(*d, "initialdir"), d->get("filetypes") ? *d->get("filetypes") : array(),
                     [go_on](const Value &a) { go_on(Value::text(text(&a))); });
        else
            ask(kind.c_str(), text(*d, "text"), [go_on, kind](const Value &a) {
                go_on(kind == "yesno" || kind == "okcancel" || kind == "retrycancel" ? Value::boolean(a.truthy()) : Value::null());
            });
        return;
    }
    if (finished) finished(result);
}
void action(const std::string &name, const Value &value = Value::null(), std::function<void(const Value &)> finished = nullptr) {
    run_action(name, value, 0, Value::object(), Value::null(), finished);
}

void make_shortcuts(const char *which) {
    Value request = Value::object();
    request.set("which", Value::text(which));
    request.set("games", games_list());
    request.set("python", Value::text(python_exe()));
    request.set("script", Value::text(launcher_script()));
    const std::string r = json::dump(request, false);
    auto t = text_call([&](char *o, int c) { return un_shortcuts(port::arg(g.root).c_str(), r.c_str(), o, c); });
    Value reply;
    json::parse(t.second, reply);
    tell(text(reply, "kind") == "error" ? "error" : "info", text(reply, "text"));
}

// ------------------------------------------------------------------------------------------------ the launcher's update

bool import_running() { return u3_running() || u2_running(); }

void close_launcher();

void update_op(const char *op, Value fields = Value::object()) {
    fields.set("op", Value::text(op));
    Value state = Value::object();
    state.set("root", Value::text(g.root));
    state.set("data", Value::text(g.data));
    state.set("mode", g.config.get("update_mode") ? *g.config.get("update_mode") : Value::null());
    state.set("game_running", Value::boolean(g.playing));
    state.set("import_running", Value::boolean(import_running()));
    fields.set("state", state);
    const Value reply = json_call(un_updates, fields);
    if (const Value *s = reply.get("status"))
        if (s->items.size() == 2) set_status(text(&s->items[0]), text(&s->items[1]));
    if (const Value *b = reply.get("button")) {
        g.update_button = text(b);
        g.update_shown = !g.update_button.empty();
    }
    if (const Value *u = reply.get("updating")) g.update_view = *u;
    if (const Value *n = reply.get("newer")) g.newer = text(n);
    if (const Value *h = reply.get("hold_imports")) g.hold_imports = h->truthy();
    if (truthy(reply.get("stop_staged_imports"))) u3_stop_staged();
    if (const Value *d = reply.get("dialog")) {
        const std::string kind = text(*d, "kind");
        if (kind == "yesno")
            ask("yesno", text(*d, "text"), [](const Value &yes) {
                Value f = Value::object();
                f.set("answer", Value::boolean(yes.truthy()));
                update_op("confirmed", f);
            });
        else
            tell(kind == "error" ? "error" : "info", text(*d, "text"));
    }
    if (truthy(reply.get("exit"))) close_launcher();   // the installer holds off until we have quit
}

// ------------------------------------------------------------------------------------------------ the game

const Value *game_by_exe(const std::string &exe) {
    for (auto &game : g.games.items)
        if (text(game, "exe") == exe) return &game;
    return nullptr;
}

// The helper's session value (session_value.cpp): kept in the game's data folder (<user dir>\data, the game's /data),
// taken from the player's own EBOOT.elf, or from the multiplayer image an earlier release linked on this PC. Called at
// start (before an update can replace that image) and before every game start.
void u3_session_value() {
    const Value s = u3_state();
    const std::string eboots = elf_named(g.config, "u3mp_ps3_elf") + "\n" + text(s, "ps3_elf") + "\n" +
                               join(join(join(u3_data(), "ps3-kept"), "elf"), "EBOOT.elf");
    const Value *image = s.get("image");
    un_u3_session_value(port::arg(join(g.user_dir, "data")).c_str(), port::arg(eboots).c_str(),
                        port::arg(image && image->is_object() ? text(*image, "path") : "").c_str());
}

// The helper's PS3-only values (the import's recipe step ps3-values, u3mp/patcher/importer/ps3values.cpp): the file
// <data>\recipe\work\ps3-values\u3-ps3-values.bin goes into the game's data folder (<user dir>\data, the game's /data),
// where the helper reads it at start. They are made from a server's game data (its playlists, net game pairing), so
// they are taken only from the set of the server the DNS names now, or from the import's own set ("base", made from
// the player's copies alone); in every other case (another server's set in place, a set being switched, no file) the
// data folder keeps none, so no game starts with another server's values. Called before every game start.
std::string server_id();
std::string u3_ps3_values_of_server() {
    const Value a = read_json(join(join(u3_data(), "servers"), "active.json"));
    const std::string active = text(a, "id"), id = server_id();
    if (text(a, "state") != "active" || (active != "base" && active != id)) return "";
    return read_file(join(join(join(join(u3_data(), "recipe"), "work"), "ps3-values"), "u3-ps3-values.bin"));
}
bool write_text_file(const std::string &path, const std::string &text);
void u3_ps3_values() {
    const std::string from = u3_ps3_values_of_server();
    const std::string dir = join(g.user_dir, "data"), to = join(dir, "u3-ps3-values.bin");
    if (from.empty()) {
        std::error_code gone;
        std::filesystem::remove(port::path_utf8(to), gone);
        return;
    }
    if (read_file(to) == from) return;
#ifdef _WIN32
    CreateDirectoryW(wide(dir).c_str(), nullptr);   // a player who never started the multiplayer has no data folder yet
#else
    std::error_code made;
    fs::create_directory(port::path_utf8(dir), made);
#endif
    write_text_file(to, from);
}

// The server's own list of its services (ticket-server, report-server, session manager, invite-server: net18.bin's
// server list, as PS3 1.19 reads it at NetInit): the helper reads <user dir>\data\net18.bin once per run and connects
// to the hosts and ports it names; without the file it uses the DNS address with the default ports. A server may run
// these services on another machine than its DNS address, and its session manager is only reachable there. So the
// net18.bin of the set in place goes into the game's data folder when that set is the one of the DNS set now (PLAY
// put it in place just before, server_place_commands); in every other case (no DNS, no set of this server yet, the
// import's own files) the folder keeps no net18.bin, so no game connects to another server's machines. Called before
// every game start.
// the set id of our server: the importers' name for its set (servers.cpp id_of)
std::string server_id() {
    const std::string dns = server_dns();
    sha256::Hash h;
    h.update(dns.data(), dns.size());
    return "s" + h.hex().substr(0, 10);
}
// The game's own RPCN settings (<user dir>\data\u3-rpcn.cfg, the in-game R2 RPCN menu) hold a DNS too, which the
// game uses whenever the launcher hands it no sign-in (no login saved for that server). The server's files are put in
// place for our server's DNS, so that line is set to it before every start (its other lines stay as they are):
// the game never connects to another server than the one whose files it runs.
void u3_game_dns() {
    const std::string dns = server_dns();
    const std::string dir = join(g.user_dir, "data"), path = join(dir, "u3-rpcn.cfg"), was = read_file(path);
    std::string now;
    bool put = false;
    for (size_t a = 0; a < was.size();) {
        const size_t e = was.find_first_of("\r\n", a);
        const std::string line = was.substr(a, e == std::string::npos ? std::string::npos : e - a);
        a = e == std::string::npos ? was.size() : was.find_first_not_of("\r\n", e);
        if (a == std::string::npos) a = was.size();
        if (line.empty()) continue;
        if (line.compare(0, 4, "dns=") != 0) now += line + "\n";
        else if (!put) now += "dns=" + dns + "\n", put = true;   // in its own place; a second dns= line goes
    }
    if (!put) now = "dns=" + dns + "\n" + now;
    if (now == was) return;
    std::error_code made;
    std::filesystem::create_directories(port::path_utf8(dir), made);
    write_text_file(path, now);
}
void u3_server_list() {
    const std::string to = join(join(g.user_dir, "data"), "net18.bin");
    const std::string id = server_id();
    std::string from;
    const std::string folder = join(u3_data(), "servers");
    const Value a = read_json(join(folder, "active.json"));
    if (text(a, "id") == id && text(a, "state") == "active")
        from = read_file(join(join(join(join(join(folder, id), "data2"), "BCES01670DATA2"), "USRDIR"), "net18.bin"));
    if (from.empty()) {
        std::error_code gone;
        std::filesystem::remove(port::path_utf8(to), gone);
        return;
    }
    if (read_file(to) == from) return;
    std::error_code made;
    std::filesystem::create_directories(port::path_utf8(join(g.user_dir, "data")), made);
    write_text_file(to, from);
}

// the game's environment beyond the launcher's settings: Uncharted 3's multiplayer image and overlays
void u3_env(std::vector<std::pair<std::string, Value>> &env) {
    for (const char *k : {"UNCHARTED_U3MP_IMAGE", "UNCHARTED_U3MP_IMAGE_SHA256", "UNCHARTED_U3MP_OVERLAYS", "UNCHARTED_U3MP_VERSION",
                          "UNCHARTED_U3MP_SYNC", "UNCHARTED_U3MP_SYNC_DIR", "UNCHARTED_U3MP_SYNC_LOG", "UNCHARTED_U3MP_SERVER"})
        env.push_back({k, Value::null()});
    if (!u3_on() || !update_ok()) return;   // multiplayer only with update 1.02, which its image is made from
    if (cheats_block_mp()) return;   // a cheat on without the cheat password: the campaign only
    if (!g.newer.empty()) return;   // and only with the newest launcher: every player in a match runs the same version
    u3_session_value();
    u3_ps3_values();
    const Value s = u3_state();
    if (u3_running() && !truthy(s.get("staging"))) return;   // the files are being made: Uncharted 3 starts without them
    if (!u3_ready(s).first) return;
    u3_server_list();
    u3_game_dns();
    // the Cinema keeps each server's films apart (runtime_file.cpp): a film names its map by the server's own list
    env.push_back({"UNCHARTED_U3MP_SERVER", Value::text(server_id())});
    const Value &image = *s.get("image");
    env.push_back({"UNCHARTED_U3MP_IMAGE", Value::text(text(image, "path"))});
    const std::string file_sha = text(image, "file_sha256");
    env.push_back({"UNCHARTED_U3MP_IMAGE_SHA256", Value::text(!file_sha.empty() ? file_sha : text(image, "sha256"))});
    const Value *version = image.get("version");
    env.push_back({"UNCHARTED_U3MP_VERSION", Value::text(version && version->kind == Value::String ? version->s : "")});
    std::string overlays;
    if (const Value *o = s.get("overlays"))
        for (auto &p : o->items)
            if (p.kind == Value::String && is_dir(p.s)) overlays += (overlays.empty() ? "" : ";") + p.s;
    env.push_back({"UNCHARTED_U3MP_OVERLAYS", Value::text(overlays)});
    // Play Online: the game checks the server's game data, downloads it and converts it itself ("Syncing Level
    // Data..."), with the server phase's command (its arguments one per line); not while an import runs here
    if (!u3_running()) {
        std::string sync;
        for (const std::string &a : u3_server_command()) sync += (sync.empty() ? "" : "\n") + a;
        if (!sync.empty()) {
            env.push_back({"UNCHARTED_U3MP_SYNC", Value::text(sync)});
            env.push_back({"UNCHARTED_U3MP_SYNC_DIR", Value::text(join(u3_data(), "recipe"))});
            env.push_back({"UNCHARTED_U3MP_SYNC_LOG", Value::text(join(u3_data(), "import.log"))});
        }
    }
    online_env(env, "u3");
}

// Uncharted 2's multiplayer: its menu overlay (made by u2import --overlay) and the imported files; set for
// every start, since the Collection menu can switch to Uncharted 2 from any game. `overlay`: the overlay folder made
// in the background before ("" none).
void u2_env(std::vector<std::pair<std::string, Value>> &env, const std::string &overlay) {
    for (const char *k : {"UNCHARTED_U2MP_OVERLAY", "UNCHARTED_U2MP", "UNCHARTED_U2MP_NAME", "UNCHARTED_U2MP_JOIN",
                          "UNCHARTED_U2MP_RELAY", "UNCHARTED_U2MP_ONLINE_DLL", "UNCHARTED_U2MP_ONLINE_EXE", "UNCHARTED_U2MP_ONLINE_LIB",
                          "UNCHARTED_U2MP_SYNC", "UNCHARTED_U2MP_SYNC_DIR", "UNCHARTED_U2MP_SYNC_LOG", "UNCHARTED_U2MP_SERVER"})
        env.push_back({k, Value::null()});
    if (overlay.empty() || cheats_block_mp()) return;   // no overlay, or a cheat on without the cheat password
    env.push_back({"UNCHARTED_U2MP_OVERLAY", Value::text(overlay + ";" + u2_files())});
    env.push_back({"UNCHARTED_U2MP", Value::text("1")});
    env.push_back({"UNCHARTED_U2MP_NAME", Value::text("Drake")});
    // the server's set id: each server keeps its own Cinema films (a film holds an index into its server's game list)
    env.push_back({"UNCHARTED_U2MP_SERVER", Value::text(server_id())});
    // Multiplayer: the game checks the server's game data, downloads it and converts it itself on its Connecting page,
    // with the server phase's command (its arguments one per line); not while an import runs here
    if (!u2_running()) {
        std::string sync;
        for (const std::string &a : u2_server_command()) sync += (sync.empty() ? "" : "\n") + a;
        if (!sync.empty()) {
            env.push_back({"UNCHARTED_U2MP_SYNC", Value::text(sync)});
            env.push_back({"UNCHARTED_U2MP_SYNC_DIR", Value::text(u2_files())});
            env.push_back({"UNCHARTED_U2MP_SYNC_LOG", Value::text(join(u2_dir(), "launcher-run.log"))});
        }
    }
    // Uncharted 2 online: the library the game loads (online/u2_online.dll)
    const std::string online_lib = join(join(g.u3mp_dir, "online"), port::library_name("u2_online"));
    if (is_file(online_lib)) env.push_back({"UNCHARTED_U2MP_ONLINE_LIB", Value::text(online_lib)});
    online_env(env, "u2");
}

// whether Uncharted 2's multiplayer is ready to go with the game: a finished import that is not running
bool u2_usable() {
    const Value s = u2_state();
    const std::string status = text(s, "status");
    return (status == "imported" || status == "partial") && is_dir(join(u2_files(), "u2data")) && !u2_running();
}

// the overlay folder for Uncharted 2's menu (u2import --overlay builds it from the player's game; "" when it can't)
std::string build_u2_overlay(const std::string &game, const std::string &update) {
    const std::string bin = join(join(g.root, "u2mp"), "bin");
    std::vector<std::string> cmd = {join(bin, port::program_name("u2import.exe")), "--overlay", game, join(u2_dir(), "image")};
    if (!update.empty()) cmd.insert(cmd.end(), {"--update", update});
    auto r = run(cmd, 600000, bin);
    if (r.first != 0) return "";
    const std::vector<std::string> lines = lines_of(r.second);
    return lines.empty() ? "" : strip(lines.back());
}

void finished_game(long long code, bool known);

// Before the game starts, each game's import holds the files of the server its DNS names now (its set, kept from an
// earlier Play Online / Multiplayer), else the import's own: a DNS switched here is never played with the previous
// server's files, LAN play included, which never syncs (u3import / u2import --server-only --no-fetch: no server asked,
// nothing converted, nothing done when the right set is in place). The commands are made here (they read the settings);
// place_server_sets runs them in the background.
std::vector<std::pair<std::vector<std::string>, std::string>> server_place_commands() {
    std::vector<std::pair<std::vector<std::string>, std::string>> v;
    if (u3_on() && update_ok() && !u3_running() && u3_ready(u3_state()).first)
        if (std::vector<std::string> c = u3_server_command(); !c.empty()) {
            c.push_back("--no-fetch");
            v.push_back({c, join(u3_data(), "import.log")});
        }
    if (u2_usable() && update_ok())
        if (std::vector<std::string> c = u2_server_command(); !c.empty()) {
            c.push_back("--no-fetch");
            v.push_back({c, ""});   // u2import writes its own import.log
        }
    return v;
}
void place_server_sets(const std::vector<std::pair<std::vector<std::string>, std::string>> &cmds) {
    for (const auto &[cmd, log] : cmds) {
        const auto r = run(cmd, 600000);
        if (log.empty()) continue;
        std::ofstream f(port::path_utf8(log), std::ios::binary | std::ios::app);
        f << r.second;
    }
}

void start_game(std::function<void(bool)> done, const std::string &overlay) {
    const Value *entry = game_entry(game_key());
    const std::string starter = join(join(join(g.root, "launcher"), "native"), port::program_name("game_starter.exe"));
    std::vector<std::pair<std::string, Value>> env;
    env.push_back({"GOW3_TITLE_SUFFIX", Value::text(tlou() ? " - Launcher Version: " + shipped_versions().first
                                                           : version_suffix(u3_imported_version()))});
    {   // the game window's title: the game's own name instead of the collection's
        const std::string key = game_key();
        const char *name = key == "u1" ? "Uncharted: Drake's Fortune Remastered"
                         : key == "u2" ? "Uncharted 2: Among Thieves Remastered"
                         : key == "u3" ? "Uncharted 3: Drake's Deception Remastered"
                         : key == "tlou" ? "The Last of Us Remastered" : nullptr;
        if (name) env.push_back({"GOW3_TITLE", Value::text(name)});
    }
    {
        const std::string c = json::dump(g.config, false);
        auto t = text_call([&](char *o, int cap) { return un_play_env(c.c_str(), port::arg(g.user_dir).c_str(), o, cap); });
        Value list;
        if (t.first == 0 && json::parse(t.second, list))
            for (auto &p : list.items)
                if (p.items.size() == 2) env.push_back({text(&p.items[0]), p.items[1]});
    }
    if (tlou()) {   // "0": no update, also not one beside the folder that is not good (tlou_look)
        const bool good = tlou_check().update.state == "ok" && !tlou_update().empty();
        env.push_back({"UNCHARTED_UPDATE", Value::text(good ? tlou_update() : "0")});
        std::string dlcs;   // the DLCs the game may see (gow3_pc/src/runtime_content.cpp)
        for (auto &d : tlou_dlcs()) dlcs += (dlcs.empty() ? "" : "|") + d.label + (d.files ? ",4," : ",0,") + d.folder;
        if (!dlcs.empty()) env.push_back({"UNCHARTED_ADDCONT", Value::text(dlcs)});
        // Factions online: the library that links the players over RPCN (gow3_pc/src/runtime_tlou_rooms.cpp)
        const std::string online_lib = join(join(g.u3mp_dir, "online"), port::library_name("u2_online"));
        env.push_back({"UNCHARTED_TLOU_ONLINE_LIB", is_file(online_lib) ? Value::text(online_lib) : Value::null()});
        if (!cheats_block_mp()) online_env(env, "tlou");   // a cheat on without the cheat password: the campaign only
    } else {
        u3_env(env);
        u2_env(env, overlay);
        if (!chosen_update().empty()) env.push_back({"UNCHARTED_UPDATE", Value::text(chosen_update())});
    }
    // the full environment the starter gets
    Value env_list = array();
    {
        std::vector<wchar_t> block = environment(env);
        for (const wchar_t *p = block.data(); *p; p += wcslen(p) + 1) {
            const std::wstring e = p;
            const size_t eq = e.find(L'=', 1);
            if (eq != std::wstring::npos) env_list.items.push_back(pair(utf8(e.substr(0, eq)), utf8(e.substr(eq + 1))));
        }
    }
    Value command = array();
    for (const std::string &a : {starter, std::string("--boot"), std::string("--seconds"), std::string("0"),
                                 std::string("--executable"), text(*entry, "exe"), std::string("--game"), play_dir()})
        command.items.push_back(Value::text(a));
    if (tlou()) command.items.push_back(Value::text("--tlou"));   // its program has Uncharted 1's name
    Value request = Value::object();
    request.set("command", command);
    request.set("env", env_list);
    request.set("cwd", Value::text(g.data));
    request.set("log", Value::text(join(g.user_dir, "launcher-last-run.log")));
    const std::string r = json::dump(request, false);
    auto t = text_call([&](char *o, int c) { return un_play_start(r.c_str(), o, c); });
    if (t.first != 0) {
        tell("error", "The game couldn't be started:\n" + t.second);
        if (done) done(false);
        return;
    }
    g.playing = true;
    g.stopping = false;
    g.game_started = false;
    g.started_at = unix_now();
    g.last_output = now_ms();
    set_status("Launching " + game_name() + "...", "Getting the game files and code patches ready.");
    if (done) done(true);
}

// PLAY in order: make sure a game folder is set, run through the pre-launch warnings, wait for pending multiplayer
// updates, then launch the starter with the built environment
void play(std::function<void(bool)> done = nullptr) {
    auto fail = [done]() { if (done) done(false); };
    if (g.preparing) return;   // PLAY pressed again: the first press starts the game
    if (!is_file(join(join(join(g.root, "launcher"), "native"), port::program_name("game_starter.exe")))) {
        tell("error", "The game starter is missing:\n" + join(join(join(g.root, "launcher"), "native"), port::program_name("game_starter.exe")));
        fail();
        return;
    }
    auto after_folder = [done, fail]() {
        Value state = Value::object();
        state.set("root", Value::text(g.root));
        state.set("config", g.config);
        state.set("game", Value::text(game_key()));
        state.set("game_dir", Value::text(play_dir()));
        state.set("update_dir", Value::text(play_update()));
        const Value questions = json_call(un_play_questions, state);
        auto list = std::make_shared<std::vector<Value>>(questions.kind == Value::Array ? questions.items : std::vector<Value>{});
        if (!tlou() && !g.newer.empty() && (u3_on() || u2_usable())) {   // an outdated launcher starts the game without multiplayer
            Value q = Value::object();
            q.set("text", Value::text("Launcher version " + g.newer + " is out. Multiplayer stays off until you update: "
                                      "press UPDATE (your saves and settings stay).\n\nPress OK to play without "
                                      "multiplayer now."));
            list->insert(list->begin(), q);
        }
        auto next = std::make_shared<std::function<void(size_t)>>();
        *next = [list, next, done, fail](size_t i) {
            if (i < list->size()) {
                const Value q = (*list)[i];
                ask("okcancel", text(q, "text"), [q, i, next, fail](const Value &ok) {
                    if (!ok.truthy()) { fail(); return; }
                    if (const Value *remember = q.get("remember"))
                        if (!remember->fields.empty()) {
                            for (auto &f : remember->fields) g.config.set(f.first, f.second);
                            write_config();
                        }
                    (*next)(i + 1);
                });
                return;
            }
            if (!u3_confirm_play()) { fail(); return; }
            follow_ini();   // reload first so a stale copy can't overwrite what the in-game menu saved
            Value all = Value::object();
            for (auto &f : g.ini_defaults.fields) all.set(f.first, g.ini.get(f.first) ? *g.ini.get(f.first) : f.second);
            save_ini(all);
            write_config();
            if (tlou()) { start_game(done, ""); return; }   // no multiplayer files to put in place
            // each game's server files first (server_place_commands), then Uncharted 2's menu overlay (its multiplayer
            // needs update 1.02); both can take a moment: made in the background, then the game starts
            if (g.preparing) return;   // two presses, both past the questions
            const bool u2mp = u2_usable() && update_ok() && g.newer.empty();
            const auto place = server_place_commands();
            if (!u2mp && place.empty()) { start_game(done, ""); return; }
            set_status("Preparing " + game_name() + "...", u2mp ? "Building the Uncharted 2 multiplayer menu." : "Putting the server's game files in place.");
            auto overlay = std::make_shared<std::string>();
            const std::string game = game_dir(), update = chosen_update();
            g.preparing = true;
            background([overlay, game, update, place, u2mp]() {
                place_server_sets(place);
                if (u2mp) *overlay = build_u2_overlay(game, update);
            }, [overlay, done]() {
                g.preparing = false;
                start_game(done, *overlay);
            });
        };
        (*next)(0);
    };
    if (is_game_dir(play_dir())) {
        after_folder();
        return;
    }
    if (tlou()) {
        tell("info", "First, show the launcher where your The Last of Us Remastered game is: SETUP, The Last of Us Remastered.");
        show_tab("setup", false);
        fail();
        return;
    }
    ask("info", "First, show the launcher where your Uncharted: The Nathan Drake Collection game is: the CUSA02344 "
                "folder with eboot.bin and sce_sys in it.", [after_folder, fail](const Value &) {
        action("choose_game_dir", Value::null(), [after_folder, fail](const Value &chosen) {
            if (chosen.truthy()) after_folder();
            else fail();
        });
    });
}

void stop_game() {
    if (!g.playing) return;
    g.stopping = true;
    un_play_stop();
    set_status("Closing the game...");
}

void poll_game() {
    if (!g.playing) return;
    Value state;
    json::parse(text_call([](char *o, int c) { return un_play_poll(o, c); }).second, state);
    if (const Value *lines = state.get("lines"))
        for (auto &l : lines->items) {
            g.last_output = now_ms();
            const std::string line = text(&l);
            const std::string marker = "Collection: switching to";
            if (line.compare(0, marker.size(), marker) == 0) {   // player picked a different title in the Collection menu
                std::string exe = strip(line.substr(marker.size()));
                exe = exe.substr(0, exe.find(' '));
                const Value *other = tlou() ? game_entry("tlou") : game_by_exe(exe);
                set_status("Changing to " + (other ? text(*other, "name") : exe) + "...", "The Collection is launching another game.");
                g.game_started = false;
            }
        }
    const Value *exit_code = state.get("exit");
    if (exit_code && exit_code->kind != Value::Null) {
        finished_game(exit_code->i, true);
        return;
    }
    if (!g.game_started && now_ms() - g.last_output > 2500) {   // 2.5 s without output: loading is over
        g.game_started = true;
        set_status("Now playing " + game_name(), playing_detail());
    }
}

void finished_game(long long code, bool known) {
    g.playing = false;
    Value state = Value::object();
    state.set("root", Value::text(g.root));
    state.set("data", Value::text(g.data));
    state.set("game", Value::text(game_key()));
    state.set("game_dir", Value::text(play_dir()));
    state.set("update_dir", Value::text(play_update()));
    state.set("code", known ? Value::integer(code) : Value::null());
    state.set("stopping", Value::boolean(g.stopping));
    Value started;
    started.kind = Value::Float;
    started.f = g.started_at;
    state.set("started_at", started);
    const Value end = json_call(un_play_end, state);
    g.stopping = false;
    set_status(text(end, "status"), text(end, "detail"));
    const std::string question = text(end, "ask");
    if (!question.empty())
        ask("yesno", question, [](const Value &yes) { if (yes.truthy()) action("open_logs"); });
    if (!g.direct.empty()) after(200, close_launcher);
}

// ------------------------------------------------------------------------------------------------ games and tabs

// until SETUP's steps are done only SETUP and LAUNCHER open (the side bar shows the others locked)

// TROPHIES only reads the trophy files, so it opens before the setup as well
bool tab_locked(const std::string &name) {
    return name != "setup" && name != "launcher" && name != "release_notes" && name != "trophies" &&
           !setup_complete();
}

void show_tab(std::string name, bool save) {
    if (tab_locked(name)) name = "setup";
    if (!mp_tab_game(name).empty()) name = mp_tab();
    g.tab = name;
    if (save && text(g.config, "tab") != name) change_config("tab", Value::text(name));
}

void select_game(std::string key, bool save) {
    if (!game_entry(key)) key = "u1";
    const bool changed = key != game_key(), other = (key == "tlou") != tlou();
    g.config.set("game", Value::text(key));
    if (save) write_config();
    if (changed) reload_ini();   // settings are per game, so load the new one's ini
    // the Multiplayer tab: the chosen game's (Uncharted 1: Uncharted 3's)
    if (!mp_tab_game(g.tab).empty()) show_tab(mp_tab(), false);
    if (other) show_tab(g.tab, false);   // The Last of Us and the Collection have their own setup and tabs
    gate();
    if (!g.playing) game_status();   // after gate: the new game's own update keeps PLAY off, or it is ready
}

// ------------------------------------------------------------------------------------------------ the model

const char *const TABS[][2] = {{"overview", "OVERVIEW"}, {"setup", "SETUP"}, {"graphics", "VIDEO"}, {"audio", "AUDIO"}, {"controls", "CONTROLS"}, {"game", "GAME"},
                               {"cheats", "CHEATS"}, {"experimental", "EXPERIMENTAL"}, {"tools", "TOOLS"}, {"trophies", "TROPHIES"},
                               {"u3mp", "MULTIPLAYER"}, {"multiplayer", "MULTIPLAYER"}, {"tlou_mp", "MULTIPLAYER"}, {"release_notes", "RELEASE NOTES"},
                               {"launcher", "LAUNCHER"}};

Value chrome() {
    Value c = Value::object();
    c.set("title", Value::text(title()));
    c.set("versions", Value::text(versions_line()));
    Value cards = array();
    for (auto &game : g.games.items) {
        Value e = Value::object();
        for (const char *k : {"key", "number", "title", "subtitle"}) e.set(k, Value::text(text(game, k)));
        e.set("selected", Value::boolean(text(game, "key") == game_key()));
        cards.items.push_back(std::move(e));
    }
    c.set("games", cards);
    Value tabs = array();
    for (auto &t : TABS) {
        Value e = Value::object();
        e.set("name", Value::text(t[0]));
        e.set("label", Value::text(t[1]));
        const std::string name = t[0];
        e.set("visible", Value::boolean(mp_tab_game(name).empty() || name == mp_tab()));
        e.set("selected", Value::boolean(name == g.tab));
        e.set("locked", Value::boolean(tab_locked(name)));
        tabs.items.push_back(std::move(e));
    }
    c.set("tabs", tabs);
    c.set("setup_required", Value::boolean(!setup_complete()));
    c.set("mp_setup", Value::text(text(g.config, "mp_setup")));
    Value status = Value::object();
    status.set("text", Value::text(g.status));
    status.set("detail", Value::text(g.detail));
    c.set("status", status);
    c.set("play", Value::text(g.playing ? "STOP" : blocked() ? "UPDATING..." : "PLAY"));
    c.set("running", Value::boolean(g.playing));
    c.set("update", Value::text(g.update_shown ? g.update_button : ""));
    // the bottom bar's update line: a multiplayer update (its steps), or the launcher's own update
    Value banner;
    if (g.banner) {
        const bool three = !g.u3_block.empty();
        const std::string reason = three ? g.u3_block : g.u2_block;
        const Import &imp = three ? g.u3 : g.u2;
        if (reason == "running" && imp.total > 0) {
            const long long total = (long long)imp.total, done = std::max(0LL, std::min((long long)imp.n, total));
            banner = Value::object();
            banner.set("title", Value::text("UPDATE IN PROGRESS - " + std::to_string(done) + "/" + std::to_string(total) + " (" +
                                            std::to_string(100 * done / total) + "%)"));
            Value p;
            p.kind = Value::Float;
            p.f = (double)done / (double)total;
            banner.set("progress", p);
        } else if (reason == "running" && imp.prep_total > 0) {   // linking or copying the current files (u3import)
            const long long total = (long long)imp.prep_total, done = std::max(0LL, std::min((long long)imp.prep_n, total));
            banner = Value::object();
            banner.set("title", Value::text("PREPARING THE UPDATE - " + std::to_string(done) + "/" + std::to_string(total) +
                                            " FILES (" + std::to_string(100 * done / total) + "%)"));
            Value p;
            p.kind = Value::Float;
            p.f = (double)done / (double)total;
            banner.set("progress", p);
        } else if (!reason.empty()) {
            banner = Value::object();
            // the status line under it says why an update that is due cannot start yet
            banner.set("title", Value::text(reason == "running" && !imp.prep.empty() ? "PREPARING THE UPDATE"
                                            : reason == "pending" && !imp.wait.empty() ? "UPDATE CAN'T START YET"
                                                                                      : "UPDATE STARTING"));
            banner.set("progress", Value::integer(0));
        }
    }
    if (g.update_view.kind == Value::Array && g.update_view.items.size() == 2) {
        const long long done = g.update_view.items[0].i, total = g.update_view.items[1].i;
        banner = Value::object();
        banner.set("title", Value::text("UPDATING THE LAUNCHER" + (total ? " (" + std::to_string(100 * done / total) + "%)" : std::string())));
        Value p;
        p.kind = Value::Float;
        p.f = total ? (double)done / (double)total : 0.0;
        banner.set("progress", p);
    }
    c.set("banner", banner);
    std::string hero;
    for (const char *pic : {"pic1.png", "pic0.png"}) {
        const std::string path = join(join(play_dir(), "sce_sys"), pic);
        if (is_file(path)) { hero = path; break; }
    }
    c.set("hero", Value::text(hero));
    return c;
}

const char *const MP_KEYS[] = {"status", "finished", "failed", "failed_at", "error", "recipe_version", "ps3_elf", "ps3_kept", "updating"};

Value progress_pair(const Import &imp) {
    Value p = array();
    Value n, t;
    n.kind = t.kind = Value::Float;
    n.f = imp.n;
    t.f = imp.total;
    p.items = {n, t};
    return p;
}

// the community server's DNS: whether it answers a question from this PC (netcheck.cpp), asked again every minute while
// it is shown, on a thread
struct DnsCheck { std::string state = "checking"; long long at = 0; bool busy = false; } g_dns;
const DnsCheck &dns_refresh() {
    DnsCheck &d = g_dns;
    if (d.busy || (d.at && now_ms() - d.at < 60000)) return d;
    d.busy = true;
    auto result = std::make_shared<int>(0);
    background([result]() { *result = un_dns_probe(server_dns().c_str(), 2500); },
               [result]() {
                   g_dns.busy = false;
                   g_dns.at = now_ms();
                   g_dns.state = *result == 1 ? "ok" : "no_answer";
               });
    return d;
}
// ------------------------------------------------------------------------------------------------ short-lived cache
// The window asks for its model 5 times a second; the checks that look at folders (the multiplayer steps, the saves)
// are kept for a few seconds instead of being redone each time, and redone at once when a setting they read changes.
struct Cached { std::string key; long long at = 0; Value value; };
std::map<std::string, Cached> g_cache;   // emptied by "Check again" (call mp_recheck)
Value cached(const char *name, const std::string &key, long long ms, const std::function<Value()> &make) {
    Cached &c = g_cache[name];
    if (c.at && c.key == key && now_ms() - c.at < ms) return c.value;
    c.key = key;
    c.at = now_ms();
    c.value = make();
    return c.value;
}
std::string config_key(std::initializer_list<const char *> keys) {
    std::string k;
    for (const char *name : keys)
        if (const Value *v = g.config.get(name)) k += std::string(name) + "=" + json::dump(*v, false) + ";";
    return k;
}

// ------------------------------------------------------------------------------------------------ multiplayer checks
// The Multiplayer tabs' steps, checked before Next opens (pages.cpp mp_wizard): the PS3 folders hold what the import
// reads, the DNS is an address that answers (or the game data is in the folders), the chosen EBOOT is a decrypted
// one (an ELF file, not the console's encrypted SELF), and the place for the files has room.

bool ps3_has_disc(const std::string &folder) {   // a disc dump's PS3_GAME/USRDIR (Uncharted 3: build/main/pak23.psarc)
    return is_file(join(join(join(folder, "build"), "main"), "pak23.psarc")) || is_file(join(folder, "EBOOT.BIN"));
}
// the PS3 title folders in an RPCS3 dev_hdd0/game (or the folder itself when it is one): those with USRDIR; for a
// chosen USRDIR (a title folder's or a disc dump's PS3_GAME/USRDIR) the folder above it
std::vector<std::string> ps3_titles(const std::string &folder) {
    std::vector<std::string> found;
    if (is_dir(join(folder, "USRDIR"))) found.push_back(folder);
    const auto self = port::path_utf8(as_path(folder)).lexically_normal();
    const auto named = self.filename().empty() ? self.parent_path() : self;   // a trailing separator
    if (lower(port::utf8(named.filename())) == "usrdir" && named.has_parent_path() && named.parent_path() != named)
        found.push_back(port::utf8(named.parent_path()));
    std::error_code ec;
    for (auto &e : port::fs::directory_iterator(port::path_utf8(folder), ec)) {
        const std::string p = port::utf8(e.path());
        if (e.is_directory(ec) && is_dir(join(p, "USRDIR"))) found.push_back(p);
    }
    return found;
}
// one of a game's PS3 title ids (ps3titles.h: every release): an RPCS3 install folder's name, or a folder named with
// a [BCUS98123]-style tag
bool title_of(const std::string &title_folder, const std::vector<std::string> &ids) {
    const std::string k = ps3titles::key(port::utf8(port::path_utf8(title_folder).filename()));
    for (const std::string &id : ids)
        if (k == id || k.find("[" + id + "]") != std::string::npos) return true;
    return false;
}
// The PS3 files the launcher prepares for a game's import, in "U3 Data" / "U2 Data" beside its "U3 Multiplayer" /
// "U2 Multiplayer" folder (ps3_data): game/ (the update from Sony and the packages the player installed, laid out like
// RPCS3's dev_hdd0/game, each with its EBOOT decrypted), eboot/<title folder>/EBOOT.elf (EBOOTs decrypted from the
// player's own folders), keys/ (RPCS3's key files the keys are read from) and downloads/ (update packages while they
// download; installing/ while one is installed). The player's own files stay in <data>/ps3: keys.txt (a key file used
// instead of RPCS3's) and rap/ (RAP licences).
std::string ps3_dir() { return join(g.data, "ps3"); }
std::string ps3_keys_file() { return join(ps3_dir(), "keys.txt"); }
std::string ps3_data(const std::string &game) {   // game: "u3" or "u2"; reads launcher.json, so the main thread only
    if (game == "tlou") return join(parent_of(u3_data()), "TLOU Data");   // The Last of Us: the PS3 package maker only
    return join(parent_of(game == "u3" ? u3_data() : u2_dir()), game == "u3" ? "U3 Data" : "U2 Data");
}
std::string ps3_games(const std::string &game) { return join(ps3_data(game), "game"); }

// RPCS3's key files (rpcs3/Crypto in its repository), fetched at one fixed commit and used only when their SHA-256 is
// the one below; no key is part of this source
const char *const RPCS3_KEYS_COMMIT = "4e688e77212368e439317dfe913fb58ff9a1a10e";
const std::pair<const char *, const char *> RPCS3_KEY_FILES[] = {
    {"key_vault.h", "d5d0cede74c7900bb23ca8d60066194648ed4b976eaee60315c0bcbed7dc2aaf"},
    {"key_vault.cpp", "a2947ff6b681258c198552ec6344e16685e2df649018206daa3f41a0a1aadbd7"}};
std::string rpcs3_key_file(const std::string &data, const char *name) { return join(join(data, "keys"), name); }
std::string sha256_of(const std::string &text) {
    sha256::Hash h;
    h.update(text.data(), text.size());
    return h.hex();
}
bool rpcs3_key_text(const std::string &data, const std::pair<const char *, const char *> &f, std::string &text) {
    return port::read(port::path_utf8(rpcs3_key_file(data, f.first)), text, 1 << 20) && sha256_of(text) == f.second;
}
// the keys: the player's key file, else RPCS3's key files (downloaded first: ps3_fetch_keys). data: the game's ps3_data.
bool ps3_keys(const std::string &data, ps3::Keys &keys, std::string &error) {
    if (is_file(ps3_keys_file())) return ps3::load_keys(port::path_utf8(ps3_keys_file()), keys, error);
    std::string header, source;
    if (!rpcs3_key_text(data, RPCS3_KEY_FILES[0], header) || !rpcs3_key_text(data, RPCS3_KEY_FILES[1], source)) {
        error = "RPCS3's key files are not downloaded.";
        return false;
    }
    return ps3::keys_from_rpcs3(header, source, keys, error);
}
// Downloads RPCS3's key files into <data>/keys when they are not there (or not the expected ones). Runs in the
// background.
bool rpcs3_fetch_key_files(const std::string &data, std::string &error) {
    static std::mutex one;   // both games' imports and a package maker may ask at once
    std::lock_guard<std::mutex> l(one);
    for (const auto &f : RPCS3_KEY_FILES) {
        std::string text;
        if (rpcs3_key_text(data, f, text)) continue;
        if (!web::get(std::string("https://raw.githubusercontent.com/RPCS3/rpcs3/") + RPCS3_KEYS_COMMIT + "/rpcs3/Crypto/" + f.first,
                      text, error, 1 << 20)) {
            error = "RPCS3's key files could not be downloaded (" + error + ").";
            return false;
        }
        if (sha256_of(text) != f.second) {
            error = std::string("RPCS3's ") + f.first + " is not the expected file, so it was not used.";
            return false;
        }
        std::error_code ec;
        std::filesystem::create_directories(port::path_utf8(rpcs3_key_file(data, f.first)).parent_path(), ec);
        if (!write_text_file(rpcs3_key_file(data, f.first), text)) {
            error = "This file cannot be written: " + rpcs3_key_file(data, f.first);
            return false;
        }
    }
    return true;
}
// the imports' keys: nothing is downloaded when the player has their own key file
bool ps3_fetch_keys(const std::string &data, std::string &error) {
    return is_file(ps3_keys_file()) || rpcs3_fetch_key_files(data, error);
}

// The loader's curve table, which the PS3 package's signing needs besides RPCS3's keys (the maker's selfsign.h) and
// RPCS3 does not have: the file scetool reads as data/ldr_curves, fetched from webMAN MOD's repository at one fixed
// commit and used only when its SHA-256 is the one below; none of it is part of this source
const char *const LDR_CURVES_COMMIT = "5c1b73b831d15d1d4be97d480a24b35a08f0c025";
const char *const LDR_CURVES_SHA256 = "2e4c829a6d798acd2b4de476eba0f36462ac1a06d05321a68ff5eb6aed74a66d";

// What the PS3 package's signing reads: the folder of RPCS3's key files and the curve table. error: why there is none.
struct SignFiles {
    std::string keys, curves, error;
};
// Finds them, and downloads what is missing: RPCS3's key files as an import keeps them (either game's data folder,
// else fetched into the first), and the curve table (the player's own file first, else the fetched one beside the key
// files). Runs in the background.
void ps3_sign_files(const std::vector<std::string> &datas, const std::string &own_curves, SignFiles &s) {
    for (const std::string &data : datas) {
        std::string text;
        if (rpcs3_key_text(data, RPCS3_KEY_FILES[0], text) && rpcs3_key_text(data, RPCS3_KEY_FILES[1], text)) {
            s.keys = join(data, "keys");
            break;
        }
    }
    if (s.keys.empty()) {
        if (!rpcs3_fetch_key_files(datas[0], s.error)) return;
        s.keys = join(datas[0], "keys");
    }
    if (is_file(own_curves)) {
        s.curves = own_curves;
        return;
    }
    const std::string file = join(s.keys, "ldr_curves");
    std::string bytes;
    if (!port::read(port::path_utf8(file), bytes, 1 << 20) || sha256_of(bytes) != LDR_CURVES_SHA256) {
        if (!web::get(std::string("https://raw.githubusercontent.com/aldostools/webMAN-MOD/") + LDR_CURVES_COMMIT + "/data/ldr_curves",
                      bytes, s.error, 1 << 20)) {
            s.error = "The loader's curve table could not be downloaded (" + s.error + ").";
            return;
        }
        if (sha256_of(bytes) != LDR_CURVES_SHA256) {
            s.error = "The downloaded curve table is not the expected file, so it was not used.";
            return;
        }
        if (!write_text_file(file, bytes)) {
            s.error = "This file cannot be written: " + file;
            return;
        }
    }
    s.curves = file;
}

Value list_of(const Value *v);
bool u3_disc_folder(const std::string &f);

// The title id of a PS3 game folder: its PARAM.SFO's (the folder's own, a disc dump's PS3_GAME, or the one above a
// chosen USRDIR), else an install folder's name. Empty when none.
std::string ps3_title_id(const std::string &folder) {
    const auto f = port::path_utf8(folder);
    for (const auto &sfo : {f / "PARAM.SFO", f / "PS3_GAME" / "PARAM.SFO", f.parent_path() / "PARAM.SFO"}) {
        const std::string id = ps3::sfo_value(sfo, "TITLE_ID");
        if (!id.empty()) return id;
    }
    return "";
}

// a content id's RAP (<content id>.rap): in <data>/ps3/rap, in a folder or the folders above it, or in the RPCS3 install
// a folder is part of (dev_hdd0/home/<user>/exdata, found from dev_hdd0/game or one of its title folders). Empty: none.
std::string ps3_rap(const std::string &content_id, const std::vector<std::string> &folders) {
    const std::string name = content_id + ".rap";
    std::vector<std::string> dirs = {join(ps3_dir(), "rap")};
    for (const std::string &f : folders) {
        std::string d = f;
        for (int up = 0; up < 4 && !d.empty(); ++up) {
            dirs.push_back(d);
            std::error_code ec;
            for (auto &user : port::fs::directory_iterator(port::path_utf8(join(d, "home")), ec))
                dirs.push_back(join(port::utf8(user.path()), "exdata"));
            const std::string parent = port::utf8(port::path_utf8(d).parent_path());
            if (parent == d) break;
            d = parent;
        }
    }
    for (const std::string &d : dirs)
        if (is_file(join(d, name))) return join(d, name);
    return "";
}

// The EBOOT.elf files in the folders, their title folders' USRDIR and <data>/eboot (EBOOTs the launcher decrypted):
// first one of the build the import reads (`sizes`: a disc's own older EBOOT.elf beside the update's is passed over),
// else any (another region's build). Empty: none.
std::string elf_found(const std::vector<std::string> &folders, const std::string &data, const std::vector<uint64_t> &sizes,
                      const std::vector<std::string> &more = {}) {
    std::vector<std::string> found = more;   // EBOOT.elf files found elsewhere (in the game folder's dump: ps3_found)
    for (auto &f : folders) {
        for (const std::string &dir : std::vector<std::string>{f, join(f, "USRDIR")})
            if (is_file(join(dir, "EBOOT.elf"))) found.push_back(join(dir, "EBOOT.elf"));
        for (auto &t : ps3_titles(f))
            if (is_file(join(join(t, "USRDIR"), "EBOOT.elf"))) found.push_back(join(join(t, "USRDIR"), "EBOOT.elf"));
    }
    std::error_code ec;
    for (auto &e : port::fs::directory_iterator(port::path_utf8(join(data, "eboot")), ec))
        if (is_file(join(port::utf8(e.path()), "EBOOT.elf"))) found.push_back(join(port::utf8(e.path()), "EBOOT.elf"));
    for (const std::string &p : found)
        if (std::find(sizes.begin(), sizes.end(), known_builds::bytes_of(port::path_utf8(p))) != sizes.end()) return p;
    return found.empty() ? "" : found.front();
}
bool wanted_size(const std::string &elf, const std::vector<uint64_t> &sizes) {
    return !elf.empty() && std::find(sizes.begin(), sizes.end(), known_builds::bytes_of(port::path_utf8(elf))) != sizes.end();
}

// What the game folders the player chose hold besides the game, anywhere in each dump (the folder above PS3_GAME and
// USRDIR, three folders deep, not inside a USRDIR): decrypted EBOOTs (EBOOT.elf), installed title folders (PARAM.SFO
// and USRDIR/EBOOT.BIN, e.g. update 1.19 as RPCS3 installs it) and the update packages of ps3updates.h (their name and
// size). What is found there is not downloaded or decrypted again.
struct Ps3Found {
    std::vector<std::string> elves, installs;
    std::map<std::string, std::string> pkgs;   // a package's file name -> where it is
};
Ps3Found ps3_found(const std::vector<std::string> &chosen) {
    namespace fs = std::filesystem;
    Ps3Found out;
    std::set<std::string> roots;
    for (const std::string &f : chosen) {
        fs::path root = port::path_utf8(f);
        while (root.has_parent_path() && root.parent_path() != root) {
            const std::string name = lower(port::utf8(root.filename()));
            if (name != "usrdir" && name != "ps3_game") break;
            root = root.parent_path();
        }
        if (!roots.insert(port::utf8(root)).second || !fs::is_directory(root)) continue;
        std::error_code ec;
        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            const fs::path p = it->path();
            const std::string name = port::utf8(p.filename());
            std::error_code e2;
            if (it->is_directory(e2)) {
                if (fs::is_regular_file(p / "PARAM.SFO", e2) && fs::is_regular_file(p / "USRDIR" / "EBOOT.BIN", e2))
                    out.installs.push_back(port::utf8(p));
                if (lower(name) == "usrdir") {   // a game's own files: only its EBOOT.elf
                    if (fs::is_regular_file(p / "EBOOT.elf", e2)) out.elves.push_back(port::utf8(p / "EBOOT.elf"));
                    it.disable_recursion_pending();
                } else if (it.depth() >= 2)
                    it.disable_recursion_pending();
                continue;
            }
            if (name == "EBOOT.elf") out.elves.push_back(port::utf8(p));
            else if (lower(p.extension().string()) == ".pkg")
                for (const auto &pkg : ps3updates::PACKAGES) {
                    const std::string file = std::string(pkg.path).substr(std::string(pkg.path).rfind('/') + 1);
                    if (name == file && fs::file_size(p, e2) == pkg.size) out.pkgs[file] = port::utf8(p);
                }
        }
    }
    return out;
}
std::vector<std::string> ps3_found_installs(const std::vector<std::string> &chosen) { return ps3_found(chosen).installs; }

// Installed updates the PS3 package maker found with an EBOOT.BIN that is not the game's own (a UCMR package or
// another patch is installed over it), since MAKE was last pressed: it never makes a package from them (core.cpp
// ps3pkg_ready). Main thread only.
std::set<std::string> &ps3pkg_patched() {
    static std::set<std::string> folders;
    return folders;
}
// The release the player chose for a game's PS3 package (the maker's "Your PS3 release", launcher.json
// "ps3pkg_<game>_title"): a title id that has an update on Sony's server (ps3updates.h). The package is then made from
// that update alone, which the launcher downloads: no copy of the game is needed. Empty: not chosen (or not such a
// title), and the package is made from the player's own copy.
std::string ps3pkg_release(const std::string &game) {
    const std::string id = ps3titles::key(text(g.config, ("ps3pkg_" + game + "_title").c_str()));
    const auto ids = ps3updates::releases(ps3titles::package_ids(game));
    return std::find(ids.begin(), ids.end(), id) != ids.end() ? id : "";
}

// What Import prepares for a game (ps3_prepare), worked out on the main thread from launcher.json: the game folders the
// player chose and their title ids, the folders an install of the game may be in, the update still to download (the
// newest one of each title, unless an install of it or newer is already somewhere: an install with its own EBOOT.BIN;
// the import reads only its EBOOT, so the versions before it, like Uncharted 2's 1.01 to 1.08, are not downloaded),
// and where the EBOOT the import reads is or may come from. What the game folder's dump holds (ps3_found) counts:
// an update installed there, its package there (installed from there, not downloaded), a decrypted EBOOT there
// (Uncharted 2 then needs no update at all: its import reads only the EBOOT). `package`: the plan of the PS3 package
// maker (ps3pkg_make), which needs the installed update of the player's own title, so the update is planned also
// when an EBOOT is there and another title's update is never planned. With a release chosen for the package
// (ps3pkg_release) the plan is that title's alone: no game folder counts, its update is looked for in the maker's own
// store (<data>/package, where it is installed) and in the import's, and the import's store is never written to.
struct Ps3Plan {
    bool u3 = false;
    std::string data, games, chosen_elf, elf;   // elf: the EBOOT.elf there now (elf_found)
    std::vector<std::string> chosen, folders, own, raps, titles;   // titles: the title ids of the chosen game folders
    std::vector<const ps3updates::Package *> todo;
    // Sony's free update, for when the game folder's own EBOOT cannot be decrypted (a store copy without its RAP
    // licence): its EBOOT needs none
    std::vector<const ps3updates::Package *> fallback;
    std::vector<uint64_t> sizes;   // the EBOOT builds the import reads (known_builds.h)
    Ps3Found found;                // in the game folders' dumps
};
Ps3Plan ps3_plan(const std::string &game, bool package = false) {
    Ps3Plan p;
    p.u3 = game == "u3";
    p.data = ps3_data(game);
    p.games = join(p.data, "game");
    std::vector<std::string> look_in = {p.games};
    if (p.u3) {
        for (auto &f : list_of(g.config.get("u3mp_ps3_u3")).items)
            if (!text(&f).empty()) (u3_disc_folder(text(&f)) ? p.chosen : look_in).push_back(text(&f));
        p.chosen_elf = elf_named(g.config, "u3mp_ps3_elf");
        p.sizes = {known_builds::U3_PS3_119_ELF};
    } else if (game != "tlou") {   // (which has no import: only a chosen release)
        std::string ps3 = text(g.config, "u2mp_ps3");
        if (ps3.empty()) ps3 = text(g.config, "u3mp_ps3_u2");
        if (!ps3.empty()) p.chosen.push_back(ps3);
        if (!text(g.config, "u2mp_ps3_data").empty()) look_in.push_back(text(g.config, "u2mp_ps3_data"));
        p.chosen_elf = elf_named(g.config, "u2mp_ps3_elf");
        p.own = p.chosen;   // Uncharted 2's game folder counts whatever its title id
        p.sizes = {known_builds::U2_PS3_110_ELF, known_builds::U2_PS3_109_ELF};
    }
    const std::string release = package ? ps3pkg_release(game) : "";
    if (!release.empty()) {
        look_in = {join(p.data, "package"), p.games};
        p.games = look_in[0];
        p.chosen.clear();
        p.own.clear();
        p.chosen_elf.clear();
    }
    p.folders = p.chosen;
    p.folders.insert(p.folders.end(), look_in.begin(), look_in.end());
    // the RAP licences: in any PS3 folder the player chose for either import
    p.raps = p.folders;
    for (const char *key : {"u2mp_ps3", "u2mp_ps3_data", "u3mp_ps3_u2"})
        if (!text(g.config, key).empty()) p.raps.push_back(text(g.config, key));
    for (auto &f : list_of(g.config.get("u3mp_ps3_u3")).items) if (!text(&f).empty()) p.raps.push_back(text(&f));
    p.found = ps3_found(p.chosen);
    p.elf = elf_found(p.folders, p.data, p.sizes, p.found.elves);
    std::vector<std::string> titles;
    for (const std::string &f : p.chosen) {
        std::string id = ps3_title_id(f);
        if (id.empty()) id = ps3titles::key(port::utf8(port::path_utf8(f).filename()));
        const auto &ids = p.u3 ? ps3titles::u3_ids() : ps3titles::u2_ids();
        if (std::find(ids.begin(), ids.end(), id) != ids.end() && std::find(titles.begin(), titles.end(), id) == titles.end())
            titles.push_back(id);
    }
    if (!release.empty()) titles.assign(1, release);
    // the package maker: an install whose EBOOT.BIN is not the game's own (ps3pkg_patched) does not count as
    // installed, and its title is the player's, so Sony's update of that title is planned
    if (package && release.empty())
        for (const std::string &t : ps3pkg_patched()) {
            const std::string id = ps3titles::key(ps3::sfo_value(port::path_utf8(join(t, "PARAM.SFO")), "TITLE_ID"));
            const auto &ids = p.u3 ? ps3titles::u3_ids() : ps3titles::u2_ids();
            if (std::find(ids.begin(), ids.end(), id) != ids.end() && std::find(titles.begin(), titles.end(), id) == titles.end())
                titles.push_back(id);
        }
    const auto counts = [package](const std::string &t) { return !package || !ps3pkg_patched().count(t); };
    for (const std::string &id : titles) {
        std::string have;
        for (const std::string &f : look_in)
            for (const std::string &t : ps3_titles(f))
                if (counts(t) && ps3titles::key(port::utf8(port::path_utf8(t).filename())) == id && is_file(join(join(t, "USRDIR"), "EBOOT.BIN")))
                    have = std::max(have, ps3::sfo_value(port::path_utf8(join(t, "PARAM.SFO")), "APP_VER"));
        for (const std::string &t : p.found.installs)
            if (counts(t) && ps3titles::key(ps3::sfo_value(port::path_utf8(join(t, "PARAM.SFO")), "TITLE_ID")) == id)
                have = std::max(have, ps3::sfo_value(port::path_utf8(join(t, "PARAM.SFO")), "APP_VER"));
        const ps3updates::Package *newest = nullptr;
        for (const auto &pkg : ps3updates::PACKAGES)
            if (pkg.title == id) newest = &pkg;   // the table lists each title's packages oldest first
        if (newest && std::string(newest->version) > have) p.todo.push_back(newest);
        else if (newest && !package) p.fallback.push_back(newest);   // installed already: only if that install's EBOOT is locked
    }
    // a title with no update on Sony's server (Uncharted 2's store copies, 1.10 from the start): the first Uncharted 2
    // release that has one (the order of ps3titles.h, US first); its EBOOT (1.09) is a build the import reads
    if (!package && !p.u3 && p.todo.empty() && p.fallback.empty())
        for (const std::string &id : ps3titles::u2_ids()) {
            for (const auto &pkg : ps3updates::PACKAGES)
                if (pkg.title == id) p.fallback.assign(1, &pkg);
            if (!p.fallback.empty()) break;
        }
    if (!package && !p.u3 && wanted_size(p.elf, p.sizes)) p.todo.clear();   // Uncharted 2's import reads only the EBOOT
    p.titles = titles;
    return p;
}

// The EBOOT.elf the launcher decrypts itself from a title folder's USRDIR/EBOOT.BIN (one of the game's title ids in
// the folders, or any title in a folder the player chose as the game: `own`), kept as <data>/eboot/<title folder>/
// EBOOT.elf. Only a build of the version the import reads (plan.sizes): an EBOOT of another version is skipped; a store
// copy's only with its RAP licence. Empty when there is none. Runs in the background.
// a title folder's USRDIR/EBOOT.BIN, decrypted: a store copy's only with its RAP licence (ps3_rap looks for it from
// `raps`). False: `error` says why. Runs in the background.
bool title_elf(const std::string &t, const std::vector<std::string> &raps, const ps3::Keys &keys, std::string &elf, std::string &error) {
    const std::string bin = join(join(t, "USRDIR"), "EBOOT.BIN");
    std::string self;
    if (!is_file(bin) || !port::read(port::path_utf8(bin), self, 256ull << 20)) {
        error = bin + " can't be read.";
        return false;
    }
    ps3::SelfInfo info;
    ps3::Key16 licence;
    const ps3::Key16 *with = nullptr;
    if (ps3::self_info(self, info) && info.npdrm && info.licence != 3) {   // a paid licence: its RAP
        const std::string rap = ps3_rap(info.content_id, raps);
        if (rap.empty()) {
            error = "The RAP licence of your copy (" + info.content_id + ".rap) was not found. Put it next to your "
                    "game folder, then try again.";
            return false;
        }
        if (!ps3::rap_licence(port::path_utf8(rap), keys, licence, error)) return false;
        with = &licence;
    }
    return ps3::decrypt_self(self, keys, with, elf, error);
}
// where the launcher keeps the EBOOT.elf it decrypted from a title folder
std::string kept_elf(const std::string &data, const std::string &t) {
    return join(join(join(data, "eboot"), port::utf8(port::path_utf8(t).filename())), "EBOOT.elf");
}
std::string auto_elf(const Ps3Plan &plan, const ps3::Keys &keys) {
    std::vector<std::string> titles;
    for (int chosen = 1; chosen >= 0; --chosen)   // the player's own game folders first, any title id
        for (const std::string &f : chosen ? plan.own : plan.folders)
            for (const std::string &t : ps3_titles(f))
                if ((chosen || title_of(t, plan.u3 ? ps3titles::u3_ids() : ps3titles::u2_ids())) &&
                    std::find(titles.begin(), titles.end(), t) == titles.end())
                    titles.push_back(t);
    std::string error;
    for (const std::string &t : titles) {
        std::string elf;
        if (!title_elf(t, plan.raps, keys, elf, error) || std::find(plan.sizes.begin(), plan.sizes.end(), uint64_t(elf.size())) == plan.sizes.end()) continue;
        const std::string kept = kept_elf(plan.data, t);
        std::error_code ec;
        std::filesystem::create_directories(port::path_utf8(kept).parent_path(), ec);
        if (write_text_file(kept, elf)) return kept;
    }
    return "";
}

// The import's first part, when the player presses Import (u3_import / u2_import): the game's newest title update from
// Sony's update server (ps3updates.h), downloaded into <data>/downloads, checked, installed into <data>/game with its
// EBOOT decrypted; else, when the import's EBOOT is still missing, the player's own EBOOT.BIN decrypted (auto_elf). The
// keys come from RPCS3's key files (ps3_fetch_keys). Only what is missing: nothing is downloaded or decrypted when it
// is there already. Then `then` starts the import; after a failure it does not start and the player is told why. The
// line of what it does shows in the import step (ps3_prep_status). The PS3 package maker runs it too (`package`: the
// updates of its plan only, the EBOOT it prepares itself); a failure then goes to `fail`, not to the import's step.
struct Ps3Prep {
    std::atomic<bool> busy{false};
    std::mutex lock;
    std::string status;
};
Ps3Prep &ps3_prep(const std::string &game) {
    static Ps3Prep u3, u2, last;
    return game == "u3" ? u3 : game == "tlou" ? last : u2;
}
bool ps3_preparing(const std::string &game) { return ps3_prep(game).busy; }
std::string ps3_prep_status(const std::string &game) {
    Ps3Prep &p = ps3_prep(game);
    std::lock_guard<std::mutex> l(p.lock);
    return p.status;
}
// the SHA-1 of a package without its last 32 bytes, as Sony's update list gives it
bool ps3_pkg_sha1_ok(const std::string &file, uint64_t size, const std::string &want) {
    std::ifstream in(port::path_utf8(file), std::ios::binary);
    if (!in || size < 32) return false;
    sha1::Hash h;
    std::vector<char> buf(1 << 20);
    for (uint64_t left = size - 32; left;) {
        const size_t n = size_t(std::min<uint64_t>(left, buf.size()));
        if (!in.read(buf.data(), n)) return false;
        h.update(buf.data(), n);
        left -= n;
    }
    return h.hex() == want;
}
// moves every file of the folder "from" into "to" (folders made, files there replaced), then removes "from"
bool move_into(const std::filesystem::path &from, const std::filesystem::path &to, std::string &error) {
    std::error_code ec;
    for (auto &e : std::filesystem::recursive_directory_iterator(from, ec)) {
        const std::filesystem::path target = to / std::filesystem::relative(e.path(), from, ec);
        if (e.is_directory(ec)) std::filesystem::create_directories(target, ec);
        else {
            std::filesystem::create_directories(target.parent_path(), ec);
            std::filesystem::remove(target, ec);
            std::filesystem::rename(e.path(), target, ec);
        }
        if (ec) {
            error = "This file cannot be moved into " + port::utf8(to) + ": " + ec.message();
            return false;
        }
    }
    if (ec) {
        error = "This folder cannot be read: " + port::utf8(from) + ": " + ec.message();
        return false;
    }
    std::filesystem::remove_all(from, ec);
    return true;
}
void ps3_prepare(const std::string &game, std::function<void()> then, bool package, std::function<void(const std::string &)> fail) {
    Ps3Prep &prep = ps3_prep(game);
    if (prep.busy) return;
    const Ps3Plan plan = ps3_plan(game, package);
    const bool need_elf = !package && plan.chosen_elf.empty() && !wanted_size(plan.elf, plan.sizes);   // the maker prepares its own
    if ((plan.chosen.empty() && !package) || (plan.todo.empty() && !need_elf)) {   // nothing to prepare (or no game folder: the import says)
        then();
        return;
    }
    prep.busy = true;
    {
        std::lock_guard<std::mutex> l(prep.lock);
        prep.status = "Preparing the PS3 files...";
    }
    auto failed = std::make_shared<std::string>();
    background(
        [&prep, plan, need_elf, failed] {
            const auto say = [&prep](const std::string &s) {
                std::lock_guard<std::mutex> l(prep.lock);
                prep.status = s;
            };
            std::string error;
            say("Getting RPCS3's key files...");
            ps3::Keys keys;
            if (!ps3_fetch_keys(plan.data, error) || !ps3_keys(plan.data, keys, error)) { *failed = error; return; }
            const std::string downloads = join(plan.data, "downloads");
            // downloads (unless the dump holds it), checks and installs each update of the list; false: *failed says why
            const auto install = [&](const std::vector<const ps3updates::Package *> &list) {
            for (const ps3updates::Package *pkg : list) {
                const ps3updates::Package &p = *pkg;
                const std::string name = std::string(p.path).substr(std::string(p.path).rfind('/') + 1);
                const auto local = plan.found.pkgs.find(name);   // in the game folder's dump: the player's, kept
                const std::string file = local != plan.found.pkgs.end() ? local->second : join(downloads, name);
                const std::string what = "update " + std::string(p.version);
                const uint64_t mb = p.size >> 20;
                if (!is_file(file) || known_builds::bytes_of(port::path_utf8(file)) != p.size) {
                    say("Downloading " + what + " from Sony...");
                    if (!web::download(std::string(ps3updates::HOST) + p.path, port::path_utf8(file), p.size,
                                       [&](uint64_t done, uint64_t size) {
                                           if (done % (8 << 20) < (1 << 16) || done == size)
                                               say("Downloading " + what + " from Sony: " + std::to_string(done * 100 / size) +
                                                   " % of " + std::to_string(mb) + " MB");
                                       },
                                       error)) {
                        *failed = "The download of " + what + " failed: " + error;
                        return false;
                    }
                }
                say("Checking " + what + "...");
                if (!ps3_pkg_sha1_ok(file, p.size, p.sha1)) {
                    std::error_code ec;
                    if (local == plan.found.pkgs.end()) std::filesystem::remove(port::path_utf8(file), ec);
                    *failed = "The package of " + what + " (" + file + ") is not Sony's file (its SHA-1 differs), so it "
                              "was not installed.";
                    return false;
                }
                // installed into <data>/installing first, moved into game/ when complete: an install that stopped
                // halfway never counts as installed
                say("Installing " + what + " and preparing its EBOOT...");
                const auto staging = port::path_utf8(join(plan.data, "installing"));
                std::error_code ec;
                std::filesystem::remove_all(staging, ec);
                std::string title;
                bool update = false, dlc = false;
                if (!ps3::install_pkg(port::path_utf8(file), {}, staging, keys, [](const std::string &) { return true; },
                                      title, update, dlc, error) ||
                    !move_into(staging / port::path_utf8(title), port::path_utf8(join(plan.games, title)), error)) {
                    *failed = "Installing " + what + " failed: " + error;
                    return false;
                }
                std::filesystem::remove_all(staging, ec);
                if (local == plan.found.pkgs.end())
                    std::filesystem::remove(port::path_utf8(file), ec);   // installed: the download is not needed any more
            }
            return true;
            };
            if (!install(plan.todo)) return;
            // an EBOOT.elf of a version the import reads (one of another version does not count)
            const auto have_elf = [&] { return wanted_size(elf_found(plan.folders, plan.data, plan.sizes, plan.found.elves), plan.sizes); };
            if (need_elf && !have_elf()) {
                say("Preparing the EBOOT...");
                // the game folder's own EBOOT (a store copy's with its RAP licence when it is there), else Sony's free
                // update, whose EBOOT needs no licence
                if (auto_elf(plan, keys).empty() && !have_elf() && !plan.fallback.empty() && !install(plan.fallback)) return;
                if (!have_elf())
                    *failed = "No EBOOT of the version the import needs could be prepared from your game folder or "
                              "Sony's free update.";
            }
        },
        [&prep, game, then, failed, fail] {
            prep.busy = false;
            {
                std::lock_guard<std::mutex> l(prep.lock);
                prep.status.clear();
            }
            g_cache.clear();   // the steps look again
            if (failed->empty()) {
                then();
                return;
            }
            if (fail) return fail(*failed);   // the PS3 package maker's own line
            (game == "u3" ? g.u3 : g.u2).step = "Import failed: " + *failed;
            tell("error", "The import did not start: " + *failed);
        });
}

StepCheck elf_check(const std::string &path, const std::string &chosen, const char *game) {
    StepCheck c;
    if (path.empty()) {
        c.state = "none";
        c.reason = std::string("At Import, the launcher prepares ") + game + "'s EBOOT from your game folder or from the "
                   "game's free update, which it gets from Sony.";
        return c;
    }
    // the first 4 bytes only (port::read refuses a file bigger than its limit: an 18 MB EBOOT read as "unreadable")
    std::string head(4, ' ');
    std::ifstream in(port::path_utf8(path), std::ios::binary);
    if (!in || !in.read(&head[0], 4)) {
        c.state = "bad";
        c.reason = "This file cannot be read: " + path;
    } else if (head.compare(0, 4, "\x7f" "ELF") == 0) {
        c.state = "ok";
        c.reason = "EBOOT ready: " + path + (chosen.empty() ? " (found by itself)" : "");
    } else if (head.compare(0, 3, "SCE") == 0) {
        c.state = "bad";
        c.reason = "This EBOOT cannot be read as it is: " + path + ". The launcher prepares the EBOOT.BIN in your folders "
                   "itself at Import.";
    } else {
        c.state = "bad";
        c.reason = "This is not an EBOOT (no ELF header): " + path;
    }
    return c;
}
// the EBOOT each import reads now: the chosen one, else one in the game's folders or ps3_data (elf_found); nothing is
// decrypted here (that is Import's: ps3_prepare)
std::string u3_elf_path(const std::string &chosen, const std::vector<std::string> &folders) {
    if (!chosen.empty()) return chosen;
    std::vector<std::string> in = folders;
    in.push_back(ps3_games("u3"));
    return elf_found(in, ps3_data("u3"), {known_builds::U3_PS3_119_ELF}, ps3_found(folders).elves);
}
std::string u2_elf_path(const std::string &chosen, const std::string &ps3) {
    if (!chosen.empty()) return chosen;
    std::vector<std::string> in = {ps3_games("u2")};
    if (!ps3.empty()) in.insert(in.begin(), ps3);
    return elf_found(in, ps3_data("u2"), {known_builds::U2_PS3_110_ELF, known_builds::U2_PS3_109_ELF},
                     ps3.empty() ? std::vector<std::string>{} : ps3_found({ps3}).elves);
}

// A folder for Uncharted 3's import list (u3mp_ps3_u3), the disc dump or RPCS3's game folder: it replaces the earlier
// folder of its kind.
void u3_add_folder(const std::string &folder, bool disc) {
    Value list = array();
    if (const Value *old = g.config.get("u3mp_ps3_u3"))
        for (auto &f : old->items) {
            const std::string o = text(&f);
            if (o != folder && exists(o) && u3_disc_folder(o) != disc) list.items.push_back(f);
        }
    list.items.push_back(Value::text(folder));
    change_config("u3mp_ps3_u3", list);
}

// A PS3 package chosen in step 2 (which "ps3": the game, config <prefix>ps3_pkg / <prefix>ps3_rap) or step 3 ("dlc":
// a DLC map pack, <prefix>dlc_pkg / <prefix>dlc_rap; pages.cpp game_buttons), installed with its RAP into the game's
// ps3_data, in its game/ folder, in the background (ps3::install_pkg: nothing is written unless the RAP unlocks the
// package's own EBOOT, or for DLC is the one named after its content id). The game's own update packages (U3 1.19,
// U2 1.09 / 1.10: free, no licence) need no RAP, as in RPCS3. Then the import uses it: Uncharted 3 gets that folder in
// its list, Uncharted 2 an installed game's title folder as its game folder (its DLC search looks in that folder by
// itself: u2_dlc_source). prefix: "u3mp_" or "u2mp_".
void ps3_install(const std::string &prefix, const std::string &which, std::function<void(bool)> then = nullptr) {
    static std::atomic<bool> busy{false};
    if (busy) {
        tell("info", "A PS3 package is being installed: wait until it has finished.");
        if (then) then(false);
        return;
    }
    const std::string pkg = text(g.config, (prefix + which + "_pkg").c_str()), rap = text(g.config, (prefix + which + "_rap").c_str());
    if (pkg.empty()) {
        tell("info", "Choose the PS3 package (.pkg) first.");
        if (then) then(false);
        return;
    }
    busy = true;
    const bool u3 = prefix == "u3mp_";
    const std::string data = ps3_data(u3 ? "u3" : "u2"), games = join(data, "game");
    const std::vector<uint64_t> updates = u3 ? std::vector<uint64_t>{known_builds::U3_PS3_119_ELF}
                                             : std::vector<uint64_t>{known_builds::U2_PS3_109_ELF, known_builds::U2_PS3_110_ELF};
    struct Result { std::string title, error; bool update = false, dlc = false; };
    auto result = std::make_shared<Result>();
    if (!then) tell("info", "Installing the PS3 package into " + games + ". This takes a few minutes; you are told when it is done.");
    background(
        [=] {
            ps3::Keys keys;
            if (!ps3_fetch_keys(data, result->error) || !ps3_keys(data, keys, result->error)) return;
            const auto free_ok = [&updates](const std::string &elf) {   // a free package: only the update the import uses
                return std::find(updates.begin(), updates.end(), uint64_t(elf.size())) != updates.end();
            };
            if (!ps3::install_pkg(port::path_utf8(pkg), port::path_utf8(rap), port::path_utf8(games), keys, free_ok,
                                  result->title, result->update, result->dlc, result->error) && result->error.empty())
                result->error = "unknown error";
        },
        [=] {
            busy = false;
            if (!result->error.empty()) {
                tell("warning", "The PS3 package was not installed: " + result->error);
                if (then) then(false);
                return;
            }
            const std::string title = join(games, result->title);
            change_config(prefix + which + "_pkg", Value::text(""));   // installed: the step shows its folder now
            change_config(prefix + which + "_rap", Value::text(""));
            if (u3) {
                const Value *old = g.config.get("u3mp_ps3_u3");
                Value list = old && old->kind == Value::Array ? *old : array();
                bool there = false;
                for (auto &f : list.items) there = there || text(&f) == games;
                if (!there) list.items.push_back(Value::text(games));
                change_config("u3mp_ps3_u3", list);
            } else if (!result->update && !result->dlc) change_config("u2mp_ps3", Value::text(title));   // the game folder
            g_cache.clear();
            if (then) return then(true);   // the caller goes on by itself
            tell("info", result->dlc ? "DLC installed into " + title + ". The import now uses its map packs."
                                     : "Installed into " + title + ", with its EBOOT prepared. The import now uses it.");
        });
}
StepCheck space_check(const std::string &folder, double need_gb) {
    StepCheck c;
    std::string at = folder;
    while (!at.empty() && !exists(at)) {   // the nearest folder that is there (the data folder is made by the import)
        const size_t cut = at.find_last_of("\\/");
        if (cut == std::string::npos) { at.clear(); break; }
        at = at.substr(0, cut);
    }
    std::error_code ec;
    const auto space = port::fs::space(port::path_utf8(at.empty() ? folder : at), ec);
    if (ec) { c.state = "bad"; c.reason = "This place cannot be used: " + folder; return c; }
    const double gb = (double)space.available / (1024.0 * 1024.0 * 1024.0);
    c.state = gb >= need_gb ? "ok" : "bad";
    c.reason = folder + ": " + fixed(gb, 0) + " GB free" +
               (gb >= need_gb ? "." : "; the import needs about " + fixed(need_gb, 0) + " GB. Free some space or choose another place.");
    return c;
}
StepCheck dns_check() {
    StepCheck c;
    const DnsCheck &probe = dns_refresh();
    if (probe.state == "checking") { c.state = "now"; c.reason = "Asking " RELOADED_NAME "'s server..."; return c; }
    if (probe.state != "ok") { c.state = "bad"; c.reason = RELOADED_NAME "'s server does not answer from this PC: check your network or firewall."; return c; }
    c.state = "ok";
    c.reason = RELOADED_NAME "'s server answers from this PC.";
    return c;
}
Value list_of(const Value *v) { return v && v->kind == Value::Array ? *v : array(); }

// a folder the player chose for Uncharted 3's import: the disc dump (its PS3_GAME/USRDIR, or the disc's root) or
// RPCS3's dev_hdd0/game (title folders with USRDIR: the update, the DLC, the game data)
bool u3_disc_folder(const std::string &f) { return ps3_has_disc(f) || ps3_has_disc(join(join(f, "PS3_GAME"), "USRDIR")); }

// With the Storage option's kept PS3 files complete (state.json "ps3_kept"), a PS3 folder or EBOOT that is gone is no
// longer needed: the import reads the kept copy, so that step stays done.
void kept_ok(StepCheck &c, const Value &state) {
    const Value *k = state.get("ps3_kept");
    if (c.state == "ok" || !k || !truthy(k->get("complete"))) return;
    c.state = "ok";
    c.reason = "Not needed any more: the import uses the kept PS3 files in " + text(*k, "folder") + ".";
}
// Step 2 names the EBOOT as well (there is no EBOOT step): the game folder's check, then what Import does for the
// update and the EBOOT (ps3_prepare), or the EBOOT the import reads when it is there. A chosen EBOOT that is no good
// makes the step bad.
void with_eboot(StepCheck &folder, const StepCheck &elf, const std::string &game) {
    if (folder.state != "ok") return;
    const Ps3Plan plan = ps3_plan(game);
    std::string what;   // each update still to install: from the package in the game folder, else from Sony
    for (const ps3updates::Package *p : plan.todo) {
        const std::string name = std::string(p->path).substr(std::string(p->path).rfind('/') + 1);
        const auto local = plan.found.pkgs.find(name);
        what += (what.empty() ? "" : ", ") + std::string(p->version) +
                (local != plan.found.pkgs.end() ? " is installed from " + local->second : " is downloaded from Sony");
    }
    if (plan.chosen_elf.empty() && !what.empty()) {   // an EBOOT.elf found now is not the one Import makes
        folder.reason += "\nAt Import, update " + what +
                         (wanted_size(plan.elf, plan.sizes) ? ". The prepared EBOOT is there: " + plan.elf + "."
                                                            : ", and its EBOOT prepared.");
        return;
    }
    if (elf.state == "none") {
        folder.reason += "\nAt Import, the launcher prepares your game's EBOOT, or the EBOOT of the game's free update "
                         "from Sony.";
        return;
    }
    folder.reason += "\n" + elf.reason;
    if (elf.state != "ok") folder.state = "bad";
}
// Where a DLC folder is, in the words of steps 2 and 3: the game folder (the player's own game, or a folder inside it),
// the launcher's install of a package the player chose (ps3_install), or any other folder (its path).
std::string dlc_place(const std::string &dir, const std::string &game_folder, const std::string &game) {
    const auto norm = [](const std::string &p) {   // upper case, '/' only, no '/' at the end
        std::string n;
        for (char ch : as_path(p)) n += ch == '\\' ? '/' : char(std::toupper((unsigned char)ch));
        while (n.size() > 1 && n.back() == '/') n.pop_back();
        return n;
    };
    const auto under = [&](std::string top) {
        if (top.empty()) return false;
        top = norm(top);
        if (top.size() > 7 && top.compare(top.size() - 7, 7, "/USRDIR") == 0) top.resize(top.size() - 7);   // its title folder
        const std::string d = norm(dir);
        return d == top || (d.size() > top.size() && d.compare(0, top.size(), top) == 0 && d[top.size()] == '/');
    };
    if (under(game_folder)) return "your game folder: " + dir;
    if (under(ps3_games(game))) return "the DLC package you installed: " + dir;
    return "another folder: " + dir;
}
// A package chosen in step 2 or 3 and not installed yet (ps3_install clears the choice once it is in): its line under
// the step's check. which: "ps3" or "dlc". "" when none is chosen.
std::string chosen_pkg(const std::string &prefix, const std::string &which) {
    const std::string pkg = text(g.config, (prefix + which + "_pkg").c_str()), rap = text(g.config, (prefix + which + "_rap").c_str());
    if (pkg.empty()) return "";
    return "Package chosen: " + pkg + "\n" +
           (rap.empty() ? std::string("RAP licence missing: choose it with Choose RAP (only the game's free update needs none), "
                                      "then press Install.")
                        : "RAP licence: " + rap + ". Press Install.");
}
// Step 3's check for Uncharted 3: where the DLC map packs are, in the order the import takes them (recipe.cpp
// Inputs::choose_dlc): a Game of the Year disc's goty-dlc.psarc holds all four; else each pack (USRDIR/dlc-map<n>.psarc)
// from the first Uncharted 3 install that has it (ps3titles::find over the chosen folders), then the chosen folders.
StepCheck u3_dlc_check(const std::vector<std::string> &folders, const std::string &disc_at) {
    StepCheck c;
    c.state = "ok";   // optional: the import runs without them
    std::string disc_usrdir = disc_at;
    if (!disc_at.empty() && !ps3_has_disc(disc_at)) disc_usrdir = join(join(disc_at, "PS3_GAME"), "USRDIR");
    if (!disc_usrdir.empty() && is_file(join(disc_usrdir, "goty-dlc.psarc"))) {
        c.reason = "All four DLC map packs found in " + dlc_place(disc_usrdir, disc_at, "u3") + " (Game of the Year edition).";
    } else {
        std::vector<port::fs::path> roots;
        for (auto &f : folders) roots.push_back(port::path_utf8(as_path(f)));
        std::vector<std::string> dirs;
        for (const auto &[id, folder] : ps3titles::find(roots, ps3titles::u3_ids())) dirs.push_back(join(port::utf8(folder), "USRDIR"));
        for (auto &f : folders) dirs.push_back(as_path(f));
        std::vector<std::pair<std::string, std::string>> from;   // (folder, its packs), in the order found
        for (int n = 1; n <= 4; ++n)
            for (const std::string &d : dirs) {
                if (!is_file(join(d, "dlc-map" + std::to_string(n) + ".psarc"))) continue;
                auto at = std::find_if(from.begin(), from.end(), [&d](const auto &x) { return x.first == d; });
                if (at == from.end()) from.push_back({d, std::to_string(n)});
                else at->second += ", " + std::to_string(n);
                break;
            }
        for (auto &[d, packs] : from)
            c.reason += (c.reason.empty() ? "" : "\n") + std::string("DLC map pack") + (packs.size() > 1 ? "s " : " ") + packs +
                        " found in " + dlc_place(d, disc_at, "u3") + ".";
    }
    c.absent = c.reason.empty();
    if (c.reason.empty()) c.reason = "No DLC found: the import runs without the DLC map packs, and their maps stay off.";
    const std::string pkg = chosen_pkg("u3mp_", "dlc");
    if (!pkg.empty()) c.reason += "\n" + pkg;
    return c;
}
// Step 3's check for Uncharted 2: the folder the import takes the map packs from (u2_dlc_source).
StepCheck u2_dlc_check(const std::string &game_folder) {
    StepCheck c;
    c.state = "ok";   // optional: the import runs without them
    const U2Dlc dlc = u2_dlc_source();
    c.absent = dlc.folder.empty();
    if (dlc.folder.empty()) c.reason = "No DLC found: the import runs without the DLC map packs, and their maps stay off.";
    else
        c.reason = std::string(dlc.packs == 3 ? "Both DLC map packs" : dlc.packs == 1 ? "DLC map pack 1" : "DLC map pack 2") +
                   " found in " + dlc_place(dlc.folder, game_folder, "u2") + ".";
    const std::string pkg = chosen_pkg("u2mp_", "dlc");
    if (!pkg.empty()) c.reason += "\n" + pkg;
    return c;
}
// Step 2's package line: under a good folder's check, or the step's whole check while only a package is chosen
void with_pkg(StepCheck &folder, const std::string &prefix) {
    const std::string pkg = chosen_pkg(prefix, "ps3");
    if (pkg.empty()) return;
    if (folder.state == "none") { folder.reason = pkg; return; }
    folder.reason += "\n" + pkg;
}

Value u3_checks(const Value &state) {
    std::vector<std::string> folders;
    for (auto &f : list_of(g.config.get("u3mp_ps3_u3")).items) if (!text(&f).empty()) folders.push_back(text(&f));
    StepCheck disc, rpcs3;
    std::string disc_at, missing;
    for (auto &f : folders) {
        if (!exists(f)) { missing = f; continue; }
        if (u3_disc_folder(f) && disc_at.empty()) disc_at = f;
    }
    // the disc dump
    if (!disc_at.empty()) { disc.state = "ok"; disc.reason = "Good copy found: " + disc_at; }
    else if (!missing.empty()) { disc.state = "bad"; disc.reason = "This folder is not there any more: " + missing + ". Choose it again."; }
    else if (!folders.empty()) {
        disc.state = "bad";
        disc.reason = "No Uncharted 3 disc dump in the chosen folders: choose the disc's PS3_GAME/USRDIR (it holds "
                      "build/main/pak23.psarc).";
    } else disc.reason = "Choose your disc dump's PS3_GAME/USRDIR (it holds build/main/pak23.psarc).";
    // the DLC map packs (optional); the import needs no online game data (BCES01670DATA2): the game downloads and
    // converts it when the player plays online
    rpcs3 = u3_dlc_check(folders, disc_at);
    Value c = Value::object();
    c.set("disc", step_value(disc));
    c.set("rpcs3", step_value(rpcs3));
    c.set("dns", step_value(dns_check()));
    std::string elf = elf_named(g.config, "u3mp_ps3_elf");
    if (elf.empty()) elf = elf_named(state, "ps3_elf");
    StepCheck elf_step = elf_check(u3_elf_path(elf, folders), elf, "Uncharted 3");
    kept_ok(disc, state);
    kept_ok(rpcs3, state);
    kept_ok(elf_step, state);
    with_eboot(disc, elf_step, "u3");
    with_pkg(disc, "u3mp_");
    c.set("disc", step_value(disc));
    c.set("rpcs3", step_value(rpcs3));
    c.set("elf", step_value(elf_step));
    c.set("data", step_value(space_check(u3_data(), 12)));
    return c;
}
Value u2_checks() {
    std::string ps3 = text(g.config, "u2mp_ps3");
    if (ps3.empty()) ps3 = text(g.config, "u3mp_ps3_u2");
    StepCheck folder;
    const std::vector<std::string> titles = ps3_titles(ps3);   // Uncharted 2's own install folders count, no other game's
    // a listed release, or one whose decrypted EBOOT has the exact size of 1.10 or 1.09 (known_builds.h: another
    // region's copy)
    const uint64_t u2_elf = known_builds::bytes_of(port::path_utf8(u2_elf_path(elf_named(g.config, "u2mp_ps3_elf"), ps3)));
    const bool u2_title =
        std::any_of(titles.begin(), titles.end(), [](const std::string &t) { return title_of(t, ps3titles::u2_ids()); }) ||
        (!titles.empty() && (u2_elf == known_builds::U2_PS3_110_ELF || u2_elf == known_builds::U2_PS3_109_ELF));
    if (ps3.empty()) folder.reason = "Choose your PS3 Uncharted 2 folder (the disc dump's PS3_GAME/USRDIR).";
    else if (!exists(ps3)) { folder.state = "bad"; folder.reason = "This folder is not there any more: " + ps3; }
    else if (!ps3_has_disc(ps3) && !ps3_has_disc(join(join(ps3, "PS3_GAME"), "USRDIR")) &&
             !u2_title) {
        folder.state = "bad";
        folder.reason = "No Uncharted 2 game found here: choose the disc dump's PS3_GAME/USRDIR (it holds EBOOT.BIN).";
    } else { folder.state = "ok"; folder.reason = "Good copy found: " + ps3; }
    Value c = Value::object();
    // step 3: the DLC map packs (the RPCS3 game data is not needed by the import: the game downloads the server's when
    // the player picks Multiplayer)
    StepCheck rdata = u2_dlc_check(ps3);
    c.set("ps3", step_value(folder));
    c.set("rdata", step_value(rdata));
    c.set("dns", step_value(dns_check()));
    StepCheck elf_step = elf_check(u2_elf_path(elf_named(g.config, "u2mp_ps3_elf"), ps3), elf_named(g.config, "u2mp_ps3_elf"), "Uncharted 2");
    const Value kept_state = u2_state();
    kept_ok(folder, kept_state);
    kept_ok(elf_step, kept_state);
    kept_ok(rdata, kept_state);
    with_eboot(folder, elf_step, "u2");
    with_pkg(folder, "u2mp_");
    c.set("rdata", step_value(rdata));
    c.set("ps3", step_value(folder));
    c.set("elf", step_value(elf_step));
    c.set("data", step_value(space_check(u2_dir(), 4)));
    return c;
}

// what the Multiplayer tab's native page shows (pages.cpp page_u3mp / page_u2mp)
Value mp_state(const std::string &tab) {
    Value mp = Value::object();
    if (tab == "u3mp") {
        const Value s = u3_state();
        Value trimmed = Value::object();
        for (const char *k : MP_KEYS) if (const Value *v = s.get(k)) trimmed.set(k, *v);
        if (const Value *image = s.get("image"))
            if (image->truthy()) {
                Value i = Value::object();
                i.set("version", image->get("version") ? *image->get("version") : Value::text("?"));
                trimmed.set("image", i);
            }
        const auto ready = u3_ready(s);
        Value u3 = Value::object();
        u3.set("state", trimmed);
        u3.set("running", Value::boolean(u3_running() || ps3_preparing("u3")));
        u3.set("auto", Value::text(g.u3.automatic));
        // the import's line, else whose server set is in place
        u3.set("step", Value::text(ps3_preparing("u3") ? ps3_prep_status("u3") : !g.u3.step.empty() ? g.u3.step : server_line(u3_data())));
        u3.set("progress", progress_pair(g.u3));
        u3.set("ready", Value::boolean(ready.first));
        u3.set("why", Value::text(ready.second));
        u3.set("data", Value::text(u3_data()));
        u3.set("ps3_data", Value::text(ps3_data("u3")));   // the update from Sony and the decrypted EBOOT (ps3_prepare)
        Value checks = cached("u3_checks", config_key({"u3mp_ps3_u3", "u3mp_ps3_elf", "u3mp_data", "u3mp_ps3_pkg", "u3mp_ps3_rap",
                                                "u3mp_dlc_pkg", "u3mp_dlc_rap"}) +
                                               json::dump(s, false), 3000, [&] { return u3_checks(s); });
        checks.set("update", step_value(setup_check().update));   // step 1, update 1.02 (kept by setup_check itself)
        u3.set("checks", checks);
        mp.set("u3", u3);
    } else {
        const Value s = u2_state();
        Value trimmed = Value::object();
        for (const char *k : MP_KEYS) if (const Value *v = s.get(k)) trimmed.set(k, *v);
        // the online game data warning (pages.cpp page_u2mp): the import's "game_data", or for imports before it, made
        // from its net-patch9 row (the whole item list stays out of the page's state)
        if (const Value *gd = s.get("game_data"); gd && gd->is_object()) {
            trimmed.set("game_data", *gd);
        } else if (const Value *items = s.get("items"); items && items->is_object()) {
            const Value *n9 = items->get("dc1/net-patch9.bin");
            const bool ok = n9 && n9->is_object() && text(*n9, "status") == "ok";
            Value g2 = Value::object();
            g2.set("status", Value::text(ok ? "ok" : "missing"));
            trimmed.set("game_data", g2);
        }
        Value u2 = Value::object();
        u2.set("state", trimmed);
        u2.set("running", Value::boolean(u2_running() || ps3_preparing("u2")));
        u2.set("auto", Value::text(g.u2.automatic));
        u2.set("step", Value::text(ps3_preparing("u2") ? ps3_prep_status("u2") : !g.u2.step.empty() ? g.u2.step : server_line(u2_dir())));
        u2.set("progress", progress_pair(g.u2));
        u2.set("found", Value::text(u2_data_folder()));
        u2.set("dlc", Value::text(u2_dlc_source().id));   // the title id the map packs come from, "" when none
        u2.set("dir", Value::text(u2_dir()));
        u2.set("ps3_data", Value::text(ps3_data("u2")));
        Value checks = cached("u2_checks", config_key({"u2mp_ps3", "u3mp_ps3_u2", "u2mp_ps3_data", "u2mp_ps3_elf", "u2mp_dir",
                                                       "u2mp_ps3_pkg", "u2mp_ps3_rap", "u2mp_dlc_pkg",
                                                       "u2mp_dlc_rap", "u3mp_ps3_u3"}), 3000, [] { return u2_checks(); });
        checks.set("update", step_value(setup_check().update));   // step 1, update 1.02 (kept by setup_check itself)
        u2.set("checks", checks);
        mp.set("u2", u2);
    }
    return mp;
}

// ------------------------------------------------------------------------------------------------ OVERVIEW
// Each game's campaign saves, as the save list shows them: the runtime's <dir>.sce_sys/param.bin per save (title 128
// bytes, subtitle 128, detail 1024, user parameter 4, 4 unused, time 8; ps4save.cpp). The three games share one
// title and are told apart by the save's name: SAVEDATA01.. Drake's Fortune, 02.. Among Thieves, 03.. Drake's
// Deception; SAVEDATA0<n>P (the game's profile) and SAVEDATA0CC (the shared profile) are not campaigns.
std::string fixed_text(const std::string &b, size_t at, size_t room) {
    if (b.size() < at + room) return "";
    const size_t end = b.find('\0', at);
    return b.substr(at, std::min(room, (end == std::string::npos ? b.size() : end) - at));
}
Value saves_overview() {
    namespace fs = port::fs;
    struct Found { int game; std::string slot, subtitle, detail; long long time; };
    std::vector<Found> found;
    const fs::path saves = port::path_utf8(join(g.user_dir, "savedata"));
    // error codes all the way (a folder that goes away while it is listed ends that listing, never throws)
    std::error_code e1, e2, e3, e4;
    const fs::directory_iterator end;
    for (fs::directory_iterator p(saves, e1); !e1 && p != end; p.increment(e1)) {
        const auto &profile = *p;
        if (!profile.is_directory(e4)) continue;
        for (fs::directory_iterator t(profile.path(), e2); !e2 && t != end; t.increment(e2)) {
            const auto &title = *t;
            if (!title.is_directory(e4)) continue;
            for (fs::directory_iterator m(title.path(), e3); !e3 && m != end; m.increment(e3)) {
                const auto &meta = *m;
                const std::string name = port::utf8(meta.path().filename());
                const std::string tail = ".sce_sys";
                if (name.size() < 11 + tail.size() || name.compare(0, 9, "SAVEDATA0") != 0 ||
                    name.compare(name.size() - tail.size(), tail.size(), tail) != 0)
                    continue;
                const int game = name[9] - '0';
                const std::string slot = name.substr(10, name.size() - 10 - tail.size());
                if (game < 1 || game > 3 || slot == "P" || slot.empty()) continue;
                std::string b;
                if (!port::read(meta.path() / "param.bin", b, 4096) || b.size() < 1296) continue;
                long long t = 0;
                for (int i = 7; i >= 0; --i) t = (t << 8) | (unsigned char)b[1288 + i];
                found.push_back({game, slot, fixed_text(b, 128, 128), fixed_text(b, 256, 1024), t});
            }
        }
    }
    std::sort(found.begin(), found.end(), [](const Found &a, const Found &b) { return a.time > b.time; });
    Value games = array();
    for (int n = 1; n <= 3; ++n) {
        Value list = array();
        for (auto &f : found) {
            if (f.game != n) continue;
            Value s = Value::object();
            s.set("slot", Value::text(f.slot));
            s.set("subtitle", Value::text(f.subtitle));
            s.set("detail", Value::text(f.detail));
            s.set("time", Value::integer(f.time));
            list.items.push_back(std::move(s));
        }
        Value e = Value::object();
        e.set("game", Value::text("u" + std::to_string(n)));
        e.set("saves", std::move(list));
        games.items.push_back(std::move(e));
    }
    return games;
}

Value overview_state() {
    const DnsCheck &probe = dns_refresh();
    Value o = Value::object();
    o.set("saves", cached("saves", g.user_dir, 5000, [] { return saves_overview(); }));
    Value dns = Value::object();
    dns.set("state", Value::text(probe.state));
    o.set("dns", dns);
    o.set("mp_setup", Value::text(text(g.config, "mp_setup")));
    o.set("online", Value::boolean(g.online));
    o.set("online_game", Value::text(overview_online_game()));
    Value names = array();
    for (auto &game : g.games.items) {
        Value e = Value::object();
        for (const char *k : {"key", "title", "subtitle"}) e.set(k, Value::text(text(game, k)));
        names.items.push_back(std::move(e));
    }
    o.set("games", names);
    o.set("tlou", Value::boolean(tlou_check().game.state == "ok"));   // a line of its own once it is set up
    return o;
}

Value pkg_model();   // the console package makers (below)

// The RELEASE NOTES tab: the newest 10 releases' notes from GitHub, fetched in the background the first time the tab is
// shown (its page offers to try again when that failed). Never destroyed: a fetch may still be running at exit.
struct ReleaseNotes {
    std::mutex m;
    std::string state;   // "" (not asked yet), "loading", "ready", "failed"
    Value releases;
    std::string error;
};
ReleaseNotes &release_notes() {
    static ReleaseNotes *n = new ReleaseNotes;
    return *n;
}

void fetch_release_notes(bool again) {
    ReleaseNotes &n = release_notes();
    {
        std::lock_guard<std::mutex> l(n.m);
        if (n.state == "loading" || (!again && !n.state.empty())) return;
        n.state = "loading";
    }
    std::thread([&n] {
        auto t = text_call([](char *o, int c) { return un_update_notes(10, 15, o, c); }, 1 << 22);
        Value v;
        const bool ok = t.first == 0 && json::parse(t.second, v) && v.kind == Value::Array;
        std::lock_guard<std::mutex> l(n.m);
        n.state = ok ? "ready" : "failed";
        n.releases = ok ? v : array();
        n.error = ok ? std::string() : t.second.empty() ? std::string("No answer from GitHub.") : t.second;
    }).detach();
}

Value release_notes_state() {
    fetch_release_notes(false);
    ReleaseNotes &n = release_notes();
    std::lock_guard<std::mutex> l(n.m);
    Value s = Value::object();
    s.set("state", Value::text(n.state));
    s.set("releases", n.releases.kind == Value::Array ? n.releases : array());
    s.set("error", Value::text(n.error));
    return s;
}

// TROPHIES (trophies.cpp): the games' trophies with what this player earned, read again every 2 seconds while the
// tab is open (a trophy earned in a running game shows up); the pictures are copied out of the game's trophy packs once
std::string trophy_pictures_dir() { return join(join(g.data, "analysis"), "trophy-pictures"); }
Value trophies_state() {
    const std::string last = is_tlou_dir(tlou_dir()) ? tlou_dir() : "";   // The Last of Us, once its folder is set
    return cached("trophies", game_dir() + "|" + last, 2000,
                  [last] { return trophies::lists(g.user_dir, game_dir(), last, trophy_pictures_dir()); });
}

// TROPHIES' Reset: forgets the earned trophies of one game (list 1-4) or of all (0), after a question; not while
// a game runs, since the running game keeps its earned trophies and would write them again
void reset_trophies(int list) {
    if (g.playing) return tell("warning", "Please close the game first, then reset the trophies.");
    const char *const games[] = {is_tlou_dir(tlou_dir()) ? "all games" : "all three games", "Uncharted: Drake's Fortune",
                                 "Uncharted 2: Among Thieves", "Uncharted 3: Drake's Deception", "The Last of Us Remastered"};
    if (list < 0 || list > 4) list = 0;
    ask("yesno",
        std::string("Reset the trophies of ") + games[list] + "? Every earned trophy of " + (list ? "this game" : "these games") +
            " is marked as not earned again.\n\nYour saves stay as they are. A copy of the trophy list is kept in "
            "analysis/uncharted-user/trophy-reset.",
        [list](const Value &yes) {
            if (!yes.truthy()) return;
            std::string error;
            g_cache.erase("trophies");
            if (!trophies::reset(g.user_dir, list, error)) tell("error", "The trophies could not be reset: " + error);
        });
}

Value model() {
    Value native = Value::object();
    if (g.tab == "release_notes") native.set("release_notes", release_notes_state());
    if (g.tab == "trophies") native.set("trophies", trophies_state());
    native.set("config", g.config);
    native.set("ini", g.ini);
    native.set("gpu", gpu_state());
    native.set("specs", g.specs);
    native.set("game_dir", Value::text(play_dir()));
    native.set("tools", cached("tools", config_key({"game_dir", "update_dir", "game", "tlou_dir", "tlou_update_dir", "tlou_dlc"}) + g.progress_game_dir +
                                            g.progress_update + g_tlou.progress_game + g_tlou.progress_update + g_tlou.progress_dlc + tlou_check().game.state,
                                2000, [] { return tools_lines(); }));   // reads the games' param.sfo: not 5 times a second
    if (g.tab == "tlou_mp") {
        Value mp = Value::object();
        mp.set("pkg", pkg_model());
        native.set("mp", mp);
    } else if (g.tab == "u3mp" || g.tab == "multiplayer") {
        Value mp = mp_state(g.tab);
        mp.set("pkg", pkg_model());   // the console package makers (pages.cpp crossplay_section)
        native.set("mp", mp);
    }
    const std::string mp_setup = text(g.config, "mp_setup");
    if (g.tab == "overview" || g.tab == "setup") {   // both games' multiplayer (SETUP: its DLC step)
        Value both = mp_state("u3mp");
        const Value two = mp_state("multiplayer");
        if (const Value *u2 = two.get("u2")) both.set("u2", *u2);
        native.set("mp", both);
        if (g.tab == "overview") native.set("overview", overview_state());
    }
    Value m = Value::object();
    m.set("chrome", chrome());
    m.set("tab", Value::text(g.tab));
    const bool on_mp_tab = !mp_tab_game(g.tab).empty();
    Value online = on_mp_tab ? online_page(mp_tab_game(g.tab))
                   : g.tab == "overview" && (tlou() || mp_setup == "done" || mp_setup == "wanted") ? online_page(overview_online_game())
                                                                                          : array();
    if (on_mp_tab || g.tab == "overview") {   // a part of the page (Multiplayer: its RPCN part; OVERVIEW: account and friends)   // the Multiplayer setup's account step, or a panel of OVERVIEW
        native.set("online_page", online);
        online = array();
    }
    m.set("page", online);
    m.set("native", native);
    return m;
}

// ------------------------------------------------------------------------------------------------ requests

// ------------------------------------------------------------------------------------------------ the console packages

// The console package makers (pages.cpp crossplay_section): u3mp/patcher/ps4pkg/ucmr_ps4pkg makes the PS4 update's
// files and project.gp4 from the player's own dumps; u3mp/patcher/ps3pkg/ucmr_ps3pkg makes an update package of
// Uncharted 2 or 3 for a PS3 (or RPCS3) that signs in to RPCN. Both are files of the launcher package (as the online
// program); each MAKE runs one with a request file and shows the "@PS4PKG" / "@PS3PKG {...}" lines of its log.

// one maker's run and its log
struct PkgRun {
    Import run;
    std::string log;
};

// the progress lines ("step", "error", "pkg"), each second while the maker runs; done: what the "Done:" line adds
template <typename OnEnd>
void pkg_poll(PkgRun &r, const char *marker, const std::string &done, OnEnd on_end) {
    if (!r.run.proc) return;
    read_events(r.run, r.log, marker, [&r, &done](const Value &ev) {
        if (!text(ev, "error").empty()) r.run.step = "Stopped: " + text(ev, "error");
        else if (!text(ev, "pkg").empty()) r.run.step = "Done: " + text(ev, "pkg") + done;
        else if (!text(ev, "step").empty()) r.run.step = text(ev, "step");
    });
    on_end(false);
    if (process_running(r.run.proc)) return;
    const bool finished = r.run.step.compare(0, 5, "Done:") == 0;
    if (!finished && r.run.step.compare(0, 8, "Stopped:") != 0)
        r.run.step = "Stopped (exit code " + std::to_string(exit_code_of(r.run.proc)) + "): see " +
                     r.log.substr(parent_of(r.log).size() + 1) + " in " + parent_of(r.log);
    close_process(r.run.proc);
    r.run.proc = nullptr;
    on_end(finished);
}

// --- the PS4 update

const char *const PS4PKG_INPUTS[] = {"ps4_game", "ps4_update", "ps3_game", "ps3_update", "ps3_elf", "out"};
PkgRun ps4pkg_run;

std::string ps4pkg_program() { return join(join(g.u3mp_dir, "ps4pkg"), port::program_name("ucmr_ps4pkg.exe")); }
std::string ps4pkg_out() {
    const std::string chosen = text(g.config, "ps4pkg_out");
    return as_path(!chosen.empty() ? chosen : join(u3_data(), "PS4 package"));
}

// one of the folders (or the EBOOT file) the update is made from, chosen or cleared
void ps4pkg_input(const std::string &key, bool choose) {
    if (!choose) return change_config("ps4pkg_" + key, Value::text(""));
    const auto set = [key](const Value &a) {
        if (!text(&a).empty()) change_config("ps4pkg_" + key, a);
    };
    if (key == "ps3_elf") {
        Value types = array();
        types.items = {pair("PS3 executable (ELF)", "*.elf"), pair("All files", "*.*")};
        return ask_path("open", "Pick the EBOOT.elf (Uncharted 3 update 1.19)", "", types, set);
    }
    const char *title = key == "ps4_game"     ? "Pick the dumped PS4 game folder"
                        : key == "ps4_update" ? "Pick the dumped PS4 update 1.02 folder"
                        : key == "ps3_game"   ? "Pick the dumped PS3 Uncharted 3 folder"
                        : key == "ps3_update" ? "Pick the PS3 update 1.19 folder"
                                              : "Pick the folder the update goes to";
    ask_path("directory", title, "", array(), set);
}

// What the maker gets: each chosen folder, else what the launcher already uses for the game and the multiplayer
// imports (their data folders too, so the maker takes what they converted already).
Value ps4pkg_request() {
    Value r = Value::object();
    auto chosen = [](const char *key) { return text(g.config, (std::string("ps4pkg_") + key).c_str()); };
    r.set("ps4_game", Value::text(!chosen("ps4_game").empty() ? chosen("ps4_game") : game_dir()));
    r.set("ps4_update", Value::text(!chosen("ps4_update").empty() ? chosen("ps4_update") : update_dir()));
    Value ps3 = array();
    for (const char *key : {"ps3_game", "ps3_update"})
        if (!chosen(key).empty()) ps3.items.push_back(Value::text(chosen(key)));
    if (ps3.items.empty())
        if (const Value *folders = g.config.get("u3mp_ps3_u3")) ps3 = *folders;
    r.set("ps3_folders", ps3);
    r.set("ps3_elf", Value::text(!chosen("ps3_elf").empty() ? chosen("ps3_elf") : elf_named(g.config, "u3mp_ps3_elf")));
    r.set("out", Value::text(ps4pkg_out()));
    r.set("u3_data", Value::text(u3_data()));
    r.set("u2_data", Value::text(u2_dir()));
    r.set("root", Value::text(g.root));
    return r;
}

// The update holds what Uncharted 3's multiplayer import converted from the PS3 game: before that import is done,
// MAKE offers to run it, with the PS3 game, update and EBOOT chosen here.
bool ps4pkg_import_first() {
    if (u3_ready(u3_state()).first) return false;
    if (u3_running()) {
        tell("info", "Uncharted 3's multiplayer import is running: press MAKE again when it has finished.");
        return true;
    }
    ask("yesno",
        "The PS4 update is made from Uncharted 3's multiplayer import (the PS3 maps and modes converted for the PS4 "
        "game), which is not done yet.\n\nRun the import now? It takes a few minutes; press MAKE again when it has "
        "finished.",
        [](const Value &yes) {
            if (!yes.truthy()) return;
            Value ps3 = array();
            for (const char *key : {"ps4pkg_ps3_game", "ps4pkg_ps3_update"})
                if (!text(g.config, key).empty()) ps3.items.push_back(Value::text(text(g.config, key)));
            if (!ps3.items.empty()) change_config("u3mp_ps3_u3", ps3);
            if (!text(g.config, "ps4pkg_ps3_elf").empty()) change_config("u3mp_ps3_elf", Value::text(text(g.config, "ps4pkg_ps3_elf")));
            u3_import(false);
        });
    return true;
}

void ps4pkg_make() {
    PkgRun &r = ps4pkg_run;
    if (process_running(r.run.proc)) return tell("info", "The PS4 update is being made: wait until it has finished.");
    const std::string exe = ps4pkg_program();
    if (!is_file(exe)) return tell("info", "The PS4 package maker is not in this launcher package.");
    if (ps4pkg_import_first()) return;
    const std::string out = ps4pkg_out();
    std::error_code ec;
    std::filesystem::create_directories(port::path_utf8(out), ec);
    const std::string request = join(out, "request.json");
    if (ec || !write_text_file(request, json::dump(ps4pkg_request(), true)))
        return tell("error", "The folder " + out + " can't be written to.");
    // The helper's files from the player's PS3 game, as the PC game gets them in its data folder: here into
    // <out>/files/u3mp, which the update holds as /app0/u3mp (the PS4 helper reads them there, plat.h plat_open).
    const std::string files = join(join(out, "files"), "u3mp");
    std::filesystem::remove_all(port::path_utf8(join(out, "files")), ec);
    std::filesystem::create_directories(port::path_utf8(files), ec);
    {
        const Value s = u3_state();
        const std::string eboots = text(g.config, "ps4pkg_ps3_elf") + "\n" + elf_named(g.config, "u3mp_ps3_elf") + "\n" + text(s, "ps3_elf") +
                                   "\n" + join(join(join(u3_data(), "ps3-kept"), "elf"), "EBOOT.elf");
        un_u3_session_value(port::arg(files).c_str(), port::arg(eboots).c_str(), port::arg("").c_str());
        const std::string values = u3_ps3_values_of_server();   // the DNS's server's values only (u3_ps3_values)
        if (!values.empty()) write_text_file(join(files, "u3-ps3-values.bin"), values);
    }
    if (!is_file(join(files, "u3-session.key")))
        return tell("error", "The session value could not be read from the PS3 EBOOT.elf (update 1.19). Choose it "
                             "under \"PS4 update: what it is made from\".");
    std::string error;
    close_process(r.run.proc);
    r.run = Import();
    r.log = join(out, "ps4pkg.log");
    r.run.proc = spawn_logged({exe, "--request", request}, join(g.u3mp_dir, "ps4pkg"), r.log, false, error);
    if (!r.run.proc) return tell("error", "The PS4 package maker doesn't start: " + error);
    r.run.step = "Starting ...";
}

// --- the PS3 packages

// One maker per game ("u2", "u3"). The package carries the network layer ps3net.bin (from the maker's folder, so a
// package made after a launcher update has the newer layer). The PS3 player's RPCN account, RPCN server and community
// DNS are set in the game (its R2 RPCN menu), not here. The request file lies in a private temporary folder, removed as
// soon as the maker reports. Only the package itself goes to the folder the player chose (launcher.json
// "ps3pkg_<game>_out"; empty: "PS3 package" in the multiplayer data folder); the maker's log stays in the launcher's folder.
struct Ps3PkgRun : PkgRun {
    std::string request_dir;          // the private folder of its request file
    bool preparing = false;           // the signing files are being looked up (ps3_sign_files), before the maker starts
    std::string unsigned_why;         // why this run's package is not signed; empty when it is
};
const char *const PS3PKG_INPUTS[] = {"out"};
Ps3PkgRun ps3pkg_u2, ps3pkg_u3, ps3pkg_tlou;
const char *const PS3PKG_GAMES[] = {"u2", "u3", "tlou"};

Ps3PkgRun &ps3pkg_of(const std::string &game) { return game == "u2" ? ps3pkg_u2 : game == "tlou" ? ps3pkg_tlou : ps3pkg_u3; }
std::string ps3pkg_title(const std::string &game) { return game == "u2" ? "Uncharted 2" : game == "tlou" ? "The Last of Us" : "Uncharted 3"; }
std::string ps3pkg_program() { return join(join(g.u3mp_dir, "ps3pkg"), port::program_name("ucmr_ps3pkg.exe")); }
std::string ps3pkg_layer() { return join(join(g.u3mp_dir, "ps3pkg"), "ps3net.bin"); }
std::string ps3pkg_chosen(const std::string &game, const char *input) { return text(g.config, ("ps3pkg_" + game + "_" + input).c_str()); }

// What a PS3 package is made from: an installed update of the player's game (a folder with PARAM.SFO and
// USRDIR/EBOOT.BIN, as in dev_hdd0/game/<title id>) and that update's decrypted EBOOT. Both come from the player's own
// copy of the game, as the multiplayer import knows it (ps3_plan: launcher.json's PS3 folders and the import's store
// <data>/game), so a player who imported presses MAKE and is asked nothing. Without a copy MAKE asks for it
// (ps3pkg_ask_copy) and stores it where the import's setup does. The rest is automatic: the import's own preparation
// (ps3_prepare) downloads the title's newest update from Sony when no install of it is there, and MAKE decrypts the
// update's EBOOT when none fits. With a release chosen (ps3pkg_release) no copy is needed or asked for: the package is
// made from that title's update, downloaded from Sony into the maker's own store (ps3_plan).

// an installed update, as the maker takes it (maker.cpp): a folder whose PARAM.SFO has a title id, an update version
// (APP_VER "NN.NN") and CATEGORY GD (a disc game's installed update) or HG (a PSN game's folder). A disc's own
// PS3_GAME, a DLC folder or a game-data folder is none.
bool ps3pkg_is_update(const std::string &folder) {
    if (folder.empty()) return false;
    const auto sfo = port::path_utf8(folder) / "PARAM.SFO";
    const std::string app_ver = ps3::sfo_value(sfo, "APP_VER"), category = ps3::sfo_value(sfo, "CATEGORY");
    return !ps3::sfo_value(sfo, "TITLE_ID").empty() && app_ver.size() == 5 && app_ver[2] == '.' && (category == "GD" || category == "HG");
}
// the size of the decrypted EBOOT of an update version the import knows (known_builds.h); 0: another version
uint64_t ps3pkg_elf_size(const std::string &game, const std::string &app_ver) {
    if (game == "tlou") return 0;   // taken as it is: its update always comes from Sony, checked
    if (game == "u3") return app_ver == "01.19" ? known_builds::U3_PS3_119_ELF : 0;
    return app_ver == "01.10" ? known_builds::U2_PS3_110_ELF : app_ver == "01.09" ? known_builds::U2_PS3_109_ELF : 0;
}
// The update first: the newest installed update of the player's own title among the PS3 folders, the launcher's store
// first. The title is the one of the chosen game folders; a package of another title would install into a game folder
// the player does not have, so another title's update is never taken (with no game folder chosen: any release of the
// game). Then its EBOOT: the update's own EBOOT.elf, the one the launcher decrypted from it (kept_elf), or one of the
// import's when it is the build of the update's version. `elf` empty: the update's EBOOT.BIN is still to be decrypted.
struct Ps3PkgInputs { std::string update, elf; };
Ps3PkgInputs ps3pkg_inputs(const std::string &game, const Ps3Plan &plan) {
    Ps3PkgInputs in;
    std::vector<std::string> folders, own;   // every title folder (the store's first); those of the chosen game folders
    for (const std::string &f : plan.own)
        if (exists(f)) for (const std::string &t : ps3_titles(f)) own.push_back(t);
    for (const std::string &t : ps3_titles(plan.games)) folders.push_back(t);
    for (const std::string &f : plan.folders)
        for (const std::string &t : ps3_titles(f)) folders.push_back(t);
    folders.insert(folders.end(), plan.found.installs.begin(), plan.found.installs.end());
    const auto &ids = plan.u3 ? ps3titles::u3_ids() : ps3titles::u2_ids();
    const bool known = !plan.titles.empty() || !own.empty();
    std::string version;
    for (const std::string &t : folders) {
        if (ps3pkg_patched().count(t) || !ps3pkg_is_update(t) || !is_file(join(join(t, "USRDIR"), "EBOOT.BIN"))) continue;
        const auto sfo = port::path_utf8(t) / "PARAM.SFO";
        const std::string id = ps3titles::key(ps3::sfo_value(sfo, "TITLE_ID")), v = ps3::sfo_value(sfo, "APP_VER");
        const bool mine = known ? std::find(plan.titles.begin(), plan.titles.end(), id) != plan.titles.end() ||
                                      std::find(own.begin(), own.end(), t) != own.end()
                                : std::find(ids.begin(), ids.end(), id) != ids.end();
        if (!mine || v <= version) continue;
        version = v;
        in.update = t;
    }
    if (in.update.empty()) return in;
    const std::string beside = join(join(in.update, "USRDIR"), "EBOOT.elf"), kept = kept_elf(plan.data, in.update);
    const uint64_t want = ps3pkg_elf_size(game, version);
    const auto fits = [want](const std::string &elf) {
        return !elf.empty() && is_file(elf) && want && known_builds::bytes_of(port::path_utf8(elf)) == want;
    };
    if (is_file(beside)) in.elf = beside;
    else if (is_file(kept) && (!want || fits(kept))) in.elf = kept;
    else {
        std::vector<std::string> other = {plan.chosen_elf, plan.elf};
        if (plan.u3) {
            other.push_back(elf_named(u3_state(), "ps3_elf"));
            other.push_back(join(join(join(u3_data(), "ps3-kept"), "elf"), "EBOOT.elf"));
        }
        for (const std::string &elf : other)
            if (in.elf.empty() && fits(elf)) in.elf = elf;
    }
    return in;
}
std::string ps3pkg_out(const std::string &game) {
    const std::string chosen = ps3pkg_chosen(game, "out");
    return as_path(!chosen.empty() ? chosen : join(game == "u2" ? u2_dir() : game == "tlou" ? ps3_data(game) : u3_data(), "PS3 package"));
}
// where the package goes, chosen or cleared
void ps3pkg_input(const std::string &game, const std::string &key, bool choose) {
    const std::string config = "ps3pkg_" + game + "_" + key;
    if (!choose) return change_config(config, Value::text(""));
    ask_path("directory", "Pick the folder the PS3 package goes to", "", array(), [config](const Value &a) {
        if (!text(&a).empty()) change_config(config, a);
    });
}
// the request file's private folder goes as soon as the maker has read it
void ps3pkg_forget_request(Ps3PkgRun &r) {
    if (r.request_dir.empty()) return;
    std::error_code ec;
    std::filesystem::remove_all(port::path_utf8(r.request_dir), ec);
    r.request_dir.clear();
}

void ps3pkg_start(const std::string &game, const std::string &elf, const std::string &update, const std::string &out, const SignFiles &sign);

void ps3pkg_make(const std::string &game, bool given = false);

// MAKE's question when no copy of the game is known: the player's own copy, as the import's setup takes it (a folder,
// or a package with its RAP licence, installed by ps3_install), stored where that setup stores it. Then MAKE goes on.
void ps3pkg_ask_copy(const std::string &game) {
    const std::string title = ps3pkg_title(game), chosen = ps3titles::key(ps3pkg_chosen(game, "title"));
    // a release chosen that Sony's server has no update for (the page marks it "own copy"), or none chosen
    const std::string why = !chosen.empty() ? "Sony's server has no update for " + chosen + ", so the PS3 package is made from your own PS3 "
                                              "copy of " + title + ". The launcher gets the rest by itself: its prepared EBOOT."
                                            : "No release is chosen under \"Your PS3 release\", so the PS3 package is made from your own "
                                              "PS3 copy of " + title + ". The launcher gets the rest by itself: the game's newest update "
                                              "from Sony and its prepared EBOOT. (With your release chosen, no copy is needed: cancel "
                                              "the next window and choose it.)";
    ask("yesno", why + "\n\nIs your copy a folder (a disc dump, or the game "
                 "installed in RPCS3)?\n\nYes: you choose the folder.\nNo: you choose its package (.pkg) and RAP licence.",
        [game, title](const Value &folder) {
            if (folder.truthy())
                return ask_path("directory", "Pick your PS3 " + title + " folder (a disc dump, or the game's folder in dev_hdd0/game)", "",
                                array(), [game](const Value &a) {
                                    std::string f = text(&a);
                                    if (f.empty()) return;
                                    if (ps3_title_id(f).empty() && ps3_titles(f).empty())
                                        return tell("error", f + " is not a PS3 game folder: it has no PARAM.SFO and no USRDIR.");
                                    const std::string id = ps3titles::key(ps3_title_id(f));
                                    const auto &other = game == "u3" ? ps3titles::u2_ids() : ps3titles::u3_ids();
                                    if (std::find(other.begin(), other.end(), id) != other.end())
                                        return tell("error", f + " is a copy of " + ps3pkg_title(game == "u3" ? "u2" : "u3") + " (" + id +
                                                             "), not of " + ps3pkg_title(game) + ".");
                                    if (game == "u3") {
                                        // a disc dump's PS3_GAME: the import's list takes its USRDIR
                                        if (is_file(join(join(join(join(f, "USRDIR"), "build"), "main"), "pak23.psarc"))) f = join(f, "USRDIR");
                                        u3_add_folder(f, u3_disc_folder(f));
                                    } else change_config("u2mp_ps3", Value::text(f));
                                    ps3pkg_make(game, true);
                                });
            Value types = array();
            types.items = {pair("PS3 package", "*.pkg"), pair("All files", "*.*")};
            ask_path("open", "Pick the package (.pkg) of your copy of " + title, "", types, [game](const Value &p) {
                const std::string pkg = text(&p);
                if (pkg.empty()) return;
                Value types = array();
                types.items = {pair("RAP licence", "*.rap"), pair("All files", "*.*")};
                ask_path("open", "Pick the package's RAP licence (<content id>.rap). Cancel: it needs none (the game's own update)", "",
                         types, [game, pkg](const Value &rap) {
                             Ps3PkgRun &r = ps3pkg_of(game);
                             if (r.preparing || process_running(r.run.proc)) return;
                             const std::string prefix = game == "u3" ? "u3mp_" : "u2mp_";
                             change_config(prefix + "ps3_pkg", Value::text(pkg));
                             change_config(prefix + "ps3_rap", Value::text(text(&rap)));
                             r.preparing = true;
                             r.run.step = "Installing your PS3 package ...";
                             ps3_install(prefix, "ps3", [game](bool installed) {
                                 Ps3PkgRun &r = ps3pkg_of(game);
                                 r.preparing = false;
                                 r.run.step.clear();
                                 if (installed) ps3pkg_make(game, true);
                             });
                         });
            });
        });
}
// nothing to make the package from in the player's copy: says so, and offers the question again
void ps3pkg_none(const std::string &game) {
    Ps3PkgRun &r = ps3pkg_of(game);
    r.preparing = false;
    r.run.step.clear();
    const std::string title = ps3pkg_title(game), release = ps3pkg_release(game);
    if (!release.empty()) {   // a chosen release: its update comes from Sony, there is no copy to ask for
        r.run.step = "Stopped: the update of " + release + " could not be prepared.";
        return tell("error", "The PS3 package of " + title + " can't be made for " + release + ": its update could not be "
                             "prepared. Press MAKE again, or choose another release under \"Your PS3 release\".");
    }
    ask("yesno", "The PS3 package of " + title + " can't be made from your copy: no installed update of it was found (a folder "
                 "with PARAM.SFO and USRDIR/EBOOT.BIN), and Sony's server has none to download for it.\n\nChoose another copy of " +
                 title + "?",
        [game](const Value &again) {
            if (again.truthy()) ps3pkg_ask_copy(game);
        });
}

void ps3pkg_ready(const std::string &game, const std::string &out);

// MAKE: with no copy of the game known it asks for one (ps3pkg_ask_copy; `given`: it just did). Then the import's own
// preparation downloads and installs the update that is missing (ps3_prepare), and ps3pkg_ready goes on.
void ps3pkg_make(const std::string &game, bool given) {
    Ps3PkgRun &r = ps3pkg_of(game);
    const std::string title = ps3pkg_title(game);
    if (r.preparing || process_running(r.run.proc))
        return tell("info", "The PS3 package of " + title + " is being made: wait until it has finished.");
    if (ps3_preparing(game)) return tell("info", "The import is preparing your PS3 files: press MAKE when it has finished.");
    const std::string exe = ps3pkg_program();
    if (!is_file(exe) || !is_file(ps3pkg_layer())) return tell("info", "The PS3 package maker is not in this launcher package.");
    if (!given) ps3pkg_patched().clear();   // pressed by the player: every install is looked at again
    if (game == "tlou" && ps3pkg_release(game).empty())   // there is no import whose copy could be used
        return tell("info", "Choose your release under \"Your PS3 release\" first: the launcher makes the package from that release's update.");
    const Ps3Plan plan = ps3_plan(game, true);
    bool copy = false;   // a game folder that is there (one that is gone counts as none)
    for (const std::string &f : plan.chosen) copy = copy || exists(f);
    if (!copy && plan.todo.empty() && ps3pkg_inputs(game, plan).update.empty())
        return given || !ps3pkg_release(game).empty() ? ps3pkg_none(game) : ps3pkg_ask_copy(game);
    const std::string out = ps3pkg_out(game);
    std::error_code ec;
    std::filesystem::create_directories(port::path_utf8(out), ec);
    if (ec || !is_dir(out)) return tell("error", "The folder " + out + " can't be written to.");
    r.preparing = true;
    r.run.step = "Preparing your PS3 files ...";
    ps3_prepare(game, [game, out] { ps3pkg_ready(game, out); }, true, [game, title](const std::string &why) {
        Ps3PkgRun &r = ps3pkg_of(game);
        r.preparing = false;
        r.run.step = "Stopped: " + why;
        tell("error", "The PS3 package of " + title + " was not made: " + why);
    });
}

// The update is there: in the background its EBOOT is decrypted when no EBOOT.elf fits (kept in <data>/eboot), and the
// signing files are fetched (ps3_sign_files: the package's EBOOT.BIN is signed, so PS3HEN and custom firmware start
// it). Then the maker starts (ps3pkg_start).
void ps3pkg_ready(const std::string &game, const std::string &out) {
    Ps3PkgRun &r = ps3pkg_of(game);
    const Ps3Plan plan = ps3_plan(game, true);
    const Ps3PkgInputs in = ps3pkg_inputs(game, plan);
    if (in.update.empty()) return ps3pkg_none(game);
    r.preparing = true;
    r.run.step = in.elf.empty() ? "Preparing the EBOOT ..." : "Getting the signing files ...";
    const std::vector<std::string> datas = {ps3_data(game), ps3_data(game == "u2" ? "u3" : "u2")}, raps = plan.raps;
    const std::string own_curves = join(ps3_dir(), "ldr_curves"), data = plan.data, update = in.update;
    auto sign = std::make_shared<SignFiles>();
    auto elf = std::make_shared<std::string>(in.elf);
    auto error = std::make_shared<std::string>();
    auto patched = std::make_shared<bool>(false);
    // the build the update's version must decrypt to (0: a version the launcher does not know, taken as it is)
    const uint64_t want = ps3pkg_elf_size(game, ps3::sfo_value(port::path_utf8(update) / "PARAM.SFO", "APP_VER"));
    background(
        [=] {
            if (elf->empty()) {
                ps3::Keys keys;
                std::string text;
                if (!ps3_fetch_keys(data, *error) || !ps3_keys(data, keys, *error) || !title_elf(update, raps, keys, text, *error)) return;
                if (want && text.size() != want) {   // not the game's own EBOOT: nothing is kept of it
                    *patched = true;
                    return;
                }
                const std::string kept = kept_elf(data, update);
                std::error_code ec;
                std::filesystem::create_directories(port::path_utf8(kept).parent_path(), ec);
                if (!write_text_file(kept, text)) {
                    *error = kept + " can't be written.";
                    return;
                }
                *elf = kept;
            }
            ps3_sign_files(datas, own_curves, *sign);
        },
        [=] {
            Ps3PkgRun &r = ps3pkg_of(game);
            r.preparing = false;
            if (*patched) {
                // A UCMR package (or another patch) is installed over this update. It is set aside; when Sony has the
                // title's update MAKE starts again and installs that one, else the player is told what to do.
                ps3pkg_patched().insert(update);
                const std::string id = ps3titles::key(ps3::sfo_value(port::path_utf8(update) / "PARAM.SFO", "TITLE_ID"));
                for (const auto &pkg : ps3updates::PACKAGES)
                    if (pkg.title == id) {
                        r.run.step.clear();
                        return ps3pkg_make(game, true);
                    }
                r.run.step = "Stopped: the EBOOT.BIN of your copy is not the game's own.";
                return tell("error", "The EBOOT.BIN of your copy (" + update + ") is not the game's own: a PS3 package made here "
                                     "(or another patch) is installed over it, and Sony's server has no update of " + id +
                                     " to take instead. Put the game's original EBOOT.BIN back, then press MAKE again.");
            }
            if (elf->empty()) {
                r.run.step = "Stopped: " + *error;
                return tell("error", "The EBOOT of your copy of " + ps3pkg_title(game) + " could not be prepared: " + *error);
            }
            ps3pkg_start(game, *elf, update, out, *sign);
        });
}

// The maker's run, with the signing files MAKE found. Without them (sign.error says why) the maker writes an unsigned
// EBOOT.BIN, which only RPCS3 and some custom firmware start: the status line then says so.
void ps3pkg_start(const std::string &game, const std::string &elf, const std::string &update, const std::string &out, const SignFiles &sign) {
    Ps3PkgRun &r = ps3pkg_of(game);
    r.run.step.clear();
    r.unsigned_why = !sign.curves.empty() ? "" : !sign.error.empty() ? sign.error : "The signing files are missing.";
    if (!r.unsigned_why.empty())
        tell("warning", "The PS3 package of " + ps3pkg_title(game) + " is made without a signature, because the signing files could "
                        "not be had:\n\n" + r.unsigned_why + "\n\nRPCS3 and some custom firmware start an unsigned package; "
                        "PS3HEN does not. Press MAKE again later for a signed one.");
    std::error_code ec;
    // the request, in a folder only this user may open, inside the launcher's own folder
    // (nothing goes to the system's temporary folder); removed when the package is made
    ps3pkg_forget_request(r);
    const auto stamp = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const std::filesystem::path dir = port::path_utf8(g.user_dir) / ("ps3pkg-" + game + "-" + std::to_string(stamp));
    std::filesystem::create_directories(dir.parent_path(), ec);
    if (!std::filesystem::create_directory(dir, ec) || ec)
        return tell("error", "The PS3 package maker's request can't be written to " + g.user_dir + ".");
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, ec);
    r.request_dir = port::utf8(dir);
    Value q = Value::object();
    q.set("game", Value::text(game));
    q.set("elf", Value::text(as_path(elf)));
    q.set("update", Value::text(update));
    q.set("layer", Value::text(ps3pkg_layer()));
    q.set("out", Value::text(out));
    q.set("layer_version", Value::text(sys("launcher_version", g.root)));
    // the signing (the maker's selfsign.h): RPCS3's key files and the loader's curve table
    if (!sign.curves.empty()) {
        q.set("rpcs3_keys", Value::text(sign.keys));
        q.set("ldr_curves", Value::text(sign.curves));
    }
    const std::string request = join(r.request_dir, "request.json");
    if (!write_text_file(request, json::dump(q, true))) {
        ps3pkg_forget_request(r);
        return tell("error", "The PS3 package maker's request can't be written to the temporary folder.");
    }
    std::string error;
    close_process(r.run.proc);
    r.run = Import();
    r.log = join(g.user_dir, "ps3pkg-" + game + ".log");   // in the launcher's own folder: only the package goes to `out`
    r.run.proc = spawn_logged({ps3pkg_program(), "--request", request}, join(g.u3mp_dir, "ps3pkg"), r.log, false, error);
    if (!r.run.proc) {
        ps3pkg_forget_request(r);
        return tell("error", "The PS3 package maker doesn't start: " + error);
    }
    r.run.step = "Starting ...";
}

// --- the player's own PS4 packages

// "Install from PKG" of SETUP (the game) and of the Multiplayer tabs' update step (update 1.02): orbis (tools/orbis, the
// PS4 PKG tool; tools/fetch_orbis.sh puts it into the package) unpacks a package made from the player's own dump
// into a folder the player picks, and the launcher then uses that folder as if it had been chosen by hand, with the same
// checks. A package as the store ships it is locked to the console: orbis lists none of its files, and the player is
// told so before anything is written. The files go to "<folder>.part" until all are there, so a stopped install is
// never taken for a finished one; the same package and place again continue it (orbis --resume checks what is there).
struct PkgInstall {
    bool busy = false;             // from the chosen file to the last message
    bool update = false;           // update 1.02, else the game
    bool dlc = false;              // a DLC of The Last of Us
    bool tlou = false;             // The Last of Us (its update is 1.11), else the Collection
    ProcessHandle proc = nullptr;
    std::string log, part, target;
    double total = 0;              // the size of the package's files
    bool measuring = false;
} pkg_install;

struct PkgFacts {                  // what orbis says of a package
    bool readable = false, files = false, programs = false;   // programs: Uncharted 2's and 3's, only this game has both
    bool tlou = false;             // The Last of Us Remastered's (TLOU_ONLY_HERE)
    std::string name, title, version, category, content;   // content: the content id
    double bytes = 0;
};

std::string orbis_program() { return join(join(join(g.root, "tools"), "orbis"), port::program_name("orbis.exe")); }

// orbis's JSON answer; its warnings come through the same pipe, before or after it
bool orbis_json(const std::vector<std::string> &args, Value &out) {
    const std::string text = run(args, 300000).second;
    const size_t from = text.find('{'), to = text.rfind('}');
    return from != std::string::npos && to != std::string::npos && to > from && json::parse(text.substr(from, to - from + 1), out);
}

PkgFacts pkg_facts(const std::string &orbis, const std::string &pkg) {
    PkgFacts f;
    Value info, list;
    if (!orbis_json({orbis, "info", pkg, "--json"}, info)) return f;
    const Value *app = info.get("application");
    if (!app) return f;
    f.readable = true;
    f.name = text(*app, "title");
    f.title = text(*app, "title_id");
    f.version = text(*app, "app_version");
    f.category = text(*app, "category");
    f.content = text(*app, "content_id");
    if (!orbis_json({orbis, "list", pkg, "--json"}, list)) return f;
    bool u2 = false, u3 = false;
    if (const Value *items = list.get("items"))
        for (auto &item : items->items) {
            if (text(item, "source") != "filesystem" || text(item, "kind") != "file") continue;
            f.files = true;
            const std::string path = text(item, "path");
            u2 = u2 || path == "big2-ps4_Shipping.elf";
            u3 = u3 || path == "big3-ps4_Shipping.elf";
            f.tlou = f.tlou || path == TLOU_ONLY_HERE;
            if (const Value *size = item.get("size")) f.bytes += size->kind == Value::Int ? (double)size->i : size->f;
        }
    f.programs = u2 && u3;
    return f;
}

double folder_bytes(const std::string &folder) {
    double bytes = 0;
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(port::path_utf8(folder), std::filesystem::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code one;
        if (it->is_regular_file(one)) {
            const auto size = it->file_size(one);
            if (!one) bytes += (double)size;
        }
    }
    return bytes;
}

std::string in_gb(double bytes) {
    char b[32];
    std::snprintf(b, sizeof b, "%.1f GB", bytes / 1e9);
    return b;
}

void pkg_install_line(const std::string &text) {
    if (pkg_install.dlc) g_tlou.progress_dlc = text;
    else if (pkg_install.tlou) (pkg_install.update ? g_tlou.progress_update : g_tlou.progress_game) = text;
    else (pkg_install.update ? g.progress_update : g.progress_game_dir) = text;
}
std::string pkg_install_game() { return pkg_install.tlou ? tlou_dir() : game_dir(); }   // the game an update belongs to
void pkg_install_end(const char *kind, const std::string &message) {
    pkg_install_line("");
    pkg_install.busy = false;
    tell(kind, message);
}

// why this package can't be the game, or update 1.02 of the game in use; "" when it can
std::string pkg_refused(const PkgFacts &f, bool update) {
    if (!f.readable) return "This file can't be read as a PS4 package. It may be damaged or not completely copied.";
    if (!f.files && !(pkg_install.dlc && f.category == "al"))   // "al": a DLC that only unlocks something has no files
        return "This package can't be unpacked on a PC: it is locked to the console, as the PlayStation Store ships it.\n\n"
               "Use a dump of your own copy from your PS4 or PS5 instead: a package made from the dump (a fake package, "
               "FPKG), or the dumped folder itself.";
    const std::string what = (f.name.empty() ? std::string("another title") : f.name) + " (" + f.title + ")";
    const bool patch = f.category == "gp";
    if (pkg_install.tlou) {
        const std::string game = sfo_text(tlou_dir(), "TITLE_ID");
        if (pkg_install.dlc) {
            if (f.category.compare(0, 1, "a") != 0 || f.content.size() != 36) return "This package is " + what + ", not a DLC.";
            return f.title == game ? "" : "This package is " + what + ", but your game is " + game + ": use the DLC of the same region.";
        }
        if (!update && patch) return "This package is an update (" + what + ", version " + f.version + "), not the game. Install the game first.";
        if (!update) return f.tlou ? "" : "This package is " + what + ", not The Last of Us Remastered.";
        if (f.title != game) return "This package is " + what + ", but your game is " + game + ": use the update of the same region.";
        if (!patch) return "This package is the game itself, not its update. Pick the package of update 1.11.";
        if (f.version != "01.11") return "This update is version " + f.version + "; the launcher knows update 1.11.";
        return "";
    }
    if (!update) {
        if (patch) return "This package is an update (" + what + ", version " + f.version + "), not the game. Install the "
                          "game first; update 1.02 has its own button: step 1 on a Multiplayer tab.";
        if (!f.programs) return "This package is " + what + ", not Uncharted: The Nathan Drake Collection.";
        return "";
    }
    const std::string game = sfo_text(game_dir(), "TITLE_ID");
    if (!game.empty() && f.title != game)
        return "This package is " + what + ", but your game is " + game + ": use the update of the same region.";
    if (!patch) return "This package is the game itself, not its update. Pick the package of update 1.02.";
    if (f.version != "01.02") return "This update is version " + f.version + "; the port needs update 1.02.";
    return "";
}

// The Last of Us: this folder is its game, or its update, from now on
void tlou_use(const std::string &folder, bool update) {
    change_config(update ? "tlou_update_dir" : "tlou_dir", Value::text(folder));
    if (!update && g.wine) {
        const std::string here = sys("unix_path", folder);
        change_config("tlou_dir_unix", here.empty() ? Value::null() : Value::text(here));
    }
    tlou_check();
    g_tlou.at = 0;   // the next look sees the update as well
}
void tlou_choose(bool update) {
    if (g.playing) return tell("warning", "Please close the game first.");
    const std::string dir = tlou_dir();
    if (update && !is_game_dir(dir)) return tell("warning", "Set the game folder first (Change game folder).");
    ask_path("directory", update ? "Pick the unpacked update 1.11 folder of The Last of Us Remastered"
                                 : "Pick The Last of Us Remastered's folder (it contains eboot.bin and sce_sys)",
             dir.empty() ? "" : parent_of(dir), array(), [update, dir](const Value &a) {
        if (text(&a).empty()) return;
        std::string folder = as_path(text(&a));
        if (!is_game_dir(folder) && is_game_dir(join(folder, "uroot"))) folder = join(folder, "uroot");
        if (!is_game_dir(folder)) return tell("error", "eboot.bin and sce_sys/param.sfo are not in that folder.\n\nPick the top folder of the " +
                                                           std::string(update ? "update." : "game."));
        if (!update && !is_tlou_dir(folder)) return tell("error", "That folder is not The Last of Us Remastered, or its dump is incomplete.");
        if (update && folder == dir) return tell("error", "That is the game folder itself, not its update.");
        tlou_use(folder, update);
    });
}

void tlou_choose_dlc() {
    if (g.playing) return tell("warning", "Please close the game first.");
    if (!is_game_dir(tlou_dir())) return tell("warning", "Set the game folder first (Change game folder).");
    ask_path("directory", "Pick a DLC's unpacked folder (it contains sce_sys), or a folder with several of them", parent_of(tlou_dir()),
             array(), [](const Value &a) {
        if (text(&a).empty()) return;
        const std::string folder = as_path(text(&a));
        if (tlou_dlcs_in(folder).empty())
            return tell("error", "There is no DLC of your game in that folder. A DLC's folder holds sce_sys/param.sfo, and it must be "
                                 "of the same region as the game (" + g_tlou.title + ").");
        tlou_dlc_add(folder);
    });
}

// all files are there: the folder gets its name and is used like a chosen one
void pkg_install_finish() {
    PkgInstall &p = pkg_install;
    std::error_code ec;
    std::filesystem::rename(port::path_utf8(p.part), port::path_utf8(p.target), ec);
    if (ec) return pkg_install_end("error", "The files are unpacked, but the folder could not be renamed from " + p.part + " to " +
                                                p.target + ". Rename it yourself, then choose it here.");
    if (p.dlc) {
        TlouDlc d;
        if (!tlou_dlc_of(p.target, d)) return pkg_install_end("error", "The package is unpacked to " + p.target + ", but it is not a DLC of your game.");
        tlou_dlc_add(p.target);
        return pkg_install_end("info", (d.name.empty() ? std::string("The DLC") : d.name) + " is unpacked and will be used from now on:\n" + p.target +
                                           "\n\nThe package is not needed any more.");
    }
    if (!is_game_dir(p.target))
        return pkg_install_end("error", "The package is unpacked to " + p.target + ", but eboot.bin and sce_sys/param.sfo are not "
                                        "in it, so it can't be used.");
    if (p.tlou) {
        tlou_use(p.target, p.update);
        return pkg_install_end("info", (p.update ? "Update 1.11 is unpacked and will be used from now on:\n" : "The game is unpacked to:\n") +
                                           p.target + "\n\nThe package is not needed any more.");
    }
    if (!p.update) {
        change_config("game_dir", Value::text(p.target));
        if (g.wine) {
            const std::string here = sys("unix_path", p.target);
            change_config("game_dir_unix", here.empty() ? Value::null() : Value::text(here));
        }
        return pkg_install_end("info", "The game is unpacked to:\n" + p.target + "\n\nIts files are being checked now. The "
                                       "package is not needed any more.");
    }
    Value list = array();
    list.items = {Value::text(p.target), Value::text(game_dir())};
    const std::string args = json::dump(list, false);
    const port::arg_string root = port::arg(g.root);
    const auto r = text_call([&](char *o, int cap) { return un_game_update("check_folder", root.c_str(), args.c_str(), o, cap); });
    if (r.first != 0) return pkg_install_end("error", "The package is unpacked to " + p.target + ", but it doesn't work as the update:\n" + r.second);
    change_config("update_dir", Value::text(r.second));
    pkg_install_end("info", "Update 1.02 is unpacked and will be used from now on:\n" + r.second);
}

// each second while orbis runs
void pkg_install_poll() {
    PkgInstall &p = pkg_install;
    if (!p.proc) return;
    if (process_running(p.proc)) {
        if (p.measuring) return;
        p.measuring = true;
        auto bytes = std::make_shared<double>(0);
        background([bytes, part = p.part]() { *bytes = folder_bytes(part); }, [bytes]() {
            pkg_install.measuring = false;
            if (pkg_install.proc)
                pkg_install_line("Unpacking the package: " + in_gb(std::min(*bytes, pkg_install.total)) + " of " + in_gb(pkg_install.total) +
                                 ". Keep the launcher open.");
        });
        return;
    }
    const int code = exit_code_of(p.proc);
    close_process(p.proc);
    p.proc = nullptr;
    // 3: orbis left out entries it has no key for (never the game's own files, pkg_facts); the checks after this look at
    // every file
    if (code == 0 || code == 3) return pkg_install_finish();
    pkg_install_end("error", "The package could not be unpacked completely. The reason is at the end of " + p.log + ".\n\nWhat was "
                             "unpacked is in " + p.part + ": pick the same package and place again to continue, or delete that "
                             "folder to start over.");
}

void pkg_install_unpack(const std::string &pkg, const PkgFacts &f, const std::string &folder) {
    PkgInstall &p = pkg_install;
    p.target = join(folder, f.title + (p.dlc ? "-" + f.content.substr(20) : p.update ? "-update" : ""));
    p.part = p.target + ".part";
    p.total = f.bytes;
    if (exists(p.target))
        return pkg_install_end("warning", "There is already a folder " + p.target + ".\n\nPick another place, or use that folder with " +
                                              (p.dlc ? "Add DLC folder." : p.update ? "Choose update folder." : "Change game folder."));
    std::error_code ec;
    const auto space = std::filesystem::space(port::path_utf8(folder), ec);
    const double need = f.bytes - folder_bytes(p.part) + 1e9;   // 1 GB to spare
    if (!ec && (double)space.available < need)
        return pkg_install_end("warning", "There is not enough free space in " + folder + ": " + in_gb(need) + " are needed, " +
                                              in_gb((double)space.available) + " are free.");
    std::string error;
    p.log = join(g.data, "pkg-install.log");
    p.proc = spawn_logged({orbis_program(), "extract", pkg, "-o", p.part, "--resume"}, folder, p.log, false, error);
    if (!p.proc) return pkg_install_end("error", "The package tool doesn't start: " + error);
    pkg_install_line("Unpacking the package ...");
}

void pkg_install_start(bool update, bool for_tlou = false, bool dlc = false) {
    PkgInstall &p = pkg_install;
    if (p.busy) return tell("info", "A package is being unpacked already: wait until it has finished.");
    if (g.playing) return tell("warning", "Please close the game first.");
    if ((update || dlc) && !is_game_dir(for_tlou ? tlou_dir() : game_dir())) return tell("warning", "Set the game folder first (SETUP).");
    if (!is_file(orbis_program())) return tell("info", "The package tool (orbis) is not in this launcher package.");
    Value types = array();
    types.items = {pair("PS4 package", "*.pkg"), pair("All files", "*")};
    ask_path("open", dlc ? "Pick the package of your own DLC dump" : update ? for_tlou ? "Pick the package of your own update 1.11 dump" : "Pick the package of your own update 1.02 dump"
                            : "Pick the package of your own game dump", "", types,
             [update, for_tlou, dlc](const Value &a) {
        const std::string pkg = as_path(text(&a));
        if (text(&a).empty() || pkg_install.busy) return;
        pkg_install.busy = true;
        pkg_install.update = update;
        pkg_install.tlou = for_tlou;
        pkg_install.dlc = dlc;
        pkg_install_line("Reading the package ...");
        auto facts = std::make_shared<PkgFacts>();
        background([facts, pkg, orbis = orbis_program()]() { *facts = pkg_facts(orbis, pkg); }, [facts, pkg, update, dlc]() {
            const std::string why = pkg_refused(*facts, update);
            if (!why.empty()) return pkg_install_end("error", why);
            ask_path("directory", "Pick where to unpack it (" + in_gb(facts->bytes) + "): the folder " + facts->title + (dlc ? "-" + facts->content.substr(20) : "") +
                                      (update ? "-update" : "") + " is made there", parent_of(update || dlc ? pkg_install_game() : pkg), array(),
                     [facts, pkg](const Value &where) {
                if (text(&where).empty()) {
                    pkg_install_line("");
                    pkg_install.busy = false;
                    return;
                }
                pkg_install_unpack(pkg, *facts, as_path(text(&where)));
            });
        });
    });
}

void pkg_poll_all() {
    pkg_install_poll();
    pkg_poll(ps4pkg_run, "@PS4PKG ", " (build the update package from it with your PKG tool)", [](bool) {});
    for (const char *game : PS3PKG_GAMES) {
        Ps3PkgRun &r = ps3pkg_of(game);
        const std::string done = r.unsigned_why.empty()
                                     ? " (install it over the game's update: on a PS3 with PS3HEN or custom firmware, or in RPCS3)"
                                     : " (NOT signed, so only RPCS3 and some custom firmware start it. " + r.unsigned_why + ")";
        pkg_poll(r, "@PS3PKG ", done, [&r](bool) {
            if (!r.run.step.empty() && r.run.step != "Starting ...") ps3pkg_forget_request(r);   // read: off the disk
        });
    }
}

// what the page shows of the makers: their lines, and where each PS3 package goes
Value pkg_model() {
    Value m = Value::object();
    Value ps4 = Value::object();
    ps4.set("status", Value::text(ps4pkg_run.run.step));
    m.set("ps4", ps4);
    for (const char *game : PS3PKG_GAMES) {
        const Ps3PkgRun &r = ps3pkg_of(game);
        Value p = Value::object();
        // while the import's preparation works for the maker (ps3_prepare): its line, e.g. the download from Sony
        p.set("status", Value::text(r.preparing && ps3_preparing(game) ? ps3_prep_status(game) : r.run.step));
        p.set("out", Value::text(ps3pkg_out(game)));
        m.set(std::string("ps3_") + game, p);
    }
    return m;
}

// the makers' actions (pages.cpp act_mp): ps4pkg, ps4pkg_<input>_choose / _clear, ps3pkg_<game>,
// ps3pkg_<game>_out_choose / _clear
bool pkg_call(const std::string &name, const Value &v) {
    if (name == "ps4pkg") return ps4pkg_make(), true;
    if (name == "install_game_pkg" || name == "install_update_pkg") return pkg_install_start(name == "install_update_pkg"), true;
    // SETUP's section of The Last of Us
    if (name == "tlou_game_pkg" || name == "tlou_update_pkg") return pkg_install_start(name == "tlou_update_pkg", true), true;
    if (name == "tlou_game_dir" || name == "tlou_update_dir") return tlou_choose(name == "tlou_update_dir"), true;
    if (name == "tlou_dlc_pkg") return pkg_install_start(false, true, true), true;
    if (name == "tlou_dlc_dir") return tlou_choose_dlc(), true;
    if (name == "tlou_dlc_clear") return change_config("tlou_dlc", array()), g_tlou.at = 0, true;   // the folders themselves stay
    if (name == "tlou_fps") {   // SETUP's quality step
        const Value fps = Value::text(text(&v) == "30" ? "30" : "60");
        if (tlou()) return change_ini("fps_limit", fps), true;
        Value ini = Value::object();
        ini.set("fps_limit", fps);
        return write_ini("tlou", ini), true;
    }
    if (name == "tlou_finish") {
        if (tlou_check().game.state != "ok") return true;   // the step's check again
        change_config("tlou_setup_done", Value::boolean(true));
        return show_tab("overview", true), true;
    }
    if (name == "tlou_check") {
        if (!is_tlou_dir(tlou_dir())) return tell("warning", "Set the game folder first (Change game folder)."), true;
        g_tlou.tell_result = true;
        tlou_check(true);
        return true;
    }
    if (name.compare(0, 7, "ps4pkg_") == 0) {
        const size_t cut = name.rfind('_');
        const std::string key = name.substr(7, cut - 7), what = name.substr(cut + 1);
        for (const char *k : PS4PKG_INPUTS)
            if (key == k && (what == "choose" || what == "clear")) ps4pkg_input(key, what == "choose");
        return true;
    }
    for (const std::string game : PS3PKG_GAMES) {
        if (name == "ps3pkg_" + game) return ps3pkg_make(game), true;
        if (name.compare(0, 8 + game.size(), "ps3pkg_" + game + "_") != 0) continue;
        const std::string rest = name.substr(8 + game.size());
        const size_t cut = rest.rfind('_');
        const std::string key = rest.substr(0, cut), what = cut == std::string::npos ? "" : rest.substr(cut + 1);
        for (const char *k : PS3PKG_INPUTS)
            if (key == k && (what == "choose" || what == "clear")) ps3pkg_input(game, key, what == "choose");
        return true;
    }
    return false;
}

// the request files go with the launcher
void pkg_close() {
    for (Ps3PkgRun *r : {&ps3pkg_u2, &ps3pkg_u3, &ps3pkg_tlou}) ps3pkg_forget_request(*r);
    if (pkg_install.proc) kill_tree(process_id(pkg_install.proc));   // the same package and place again continue it
}

void close_launcher() {
    if (g.closing) return;
    g.closing = true;
    pkg_close();
    Value e = Value::object();
    e.set("ev", Value::text("closed"));
    emit(std::move(e));
}

// a native page's button or choice that runs a launcher action (pages.cpp says its name)
// After a setting the status line names changed: the ready line again, or the line while a game runs. Any other
// status (an import's progress, an error) stays as it is.
void settings_status() {
    if (g.status == game_name() + " is ready to play.") ready_status();
    else if (g.playing && g.game_started && g.status == "Now playing " + game_name())
        set_status("Now playing " + game_name(), playing_detail());
}

// CHEATS -> Cheat password, Unlock: the typed password's key (cheat_lock.h, PBKDF2) is kept when it is the right one.
void cheat_unlock() {
    const std::string key = cheat_lock::key_of(g.cheat_typed);
    std::fill(g.cheat_typed.begin(), g.cheat_typed.end(), '\0');
    g.cheat_typed.clear();
    if (!cheat_lock::key_valid(key)) {
        set_status("Wrong cheat password.", "Nothing was changed.");
        return;
    }
    g.config.set("cheat_key", Value::text(key));
    write_config();
    set_status("Cheat password accepted.", "On this PC the cheats now stay on also in a game with multiplayer.");
}

void call(const std::string &name, const Value *value) {
    const Value v = value ? *value : Value::null();
    if (pkg_call(name, v)) return;   // the console package makers
    if (name == "cheat_password") g.cheat_typed = v.kind == Value::String ? v.s : "";
    else if (name == "cheat_unlock") cheat_unlock();
    else if (name == "desktop_shortcut") make_shortcuts("launcher");
    else if (name == "game_shortcuts") make_shortcuts("games");
    else if (name == "add_to_steam") action("add_to_steam", Value::boolean(false));
    else if (name == "add_games_to_steam") action("add_to_steam", Value::boolean(true));
    else if (name == "open_logs" || name == "open_saves" || name == "choose_game_dir" ||
             name == "check_game_files" || name == "choose_update_folder" ||
             name == "clear_cache")
        action(name);
    else if (name == "import_ps4_save") {   // for the selected game, into its save profile (ADVANCED)
        Value which = Value::object();
        which.set("game", Value::text(game_key()));
        const std::string profile = text(game_settings(), "save_profile");
        which.set("profile", Value::text(profile.empty() ? "1" : profile));
        action(name, which);
    }
    else if (name == "settings_export") settings_export();
    else if (name == "settings_import") settings_import();
    else if (name == "check_updates") { Value f = Value::object(); f.set("manual", Value::boolean(true)); update_op("check", f); }
    else if (name == "release_notes_again") fetch_release_notes(true);
    else if (name == "reset") reset_settings();
    else if (name == "auto_setup") auto_setup_all();   // the Setup tab's Auto setup button
    else if (name == "update_mode") { change_config("update_mode", v); update_op("mode"); }
    else if (name == "reset_controls") reset_controls();
    else if (name == "trophies_reset") reset_trophies(v.kind == Value::Int ? (int)v.i : 0);
    // the step-by-step setup (SETUP, then MULTIPLAYER) and OVERVIEW
    else if (name == "setup_recheck") setup_check(true);
    else if (name == "mp_recheck") {   // the multiplayer steps' Check again: look at the folders and update 1.02 now
        g_cache.clear();
        g_check.valid = false;   // not setup_check(true): that compares every game file again
    }
    else if (name == "setup_finish") {
        if (!setup_ready()) return;   // the steps' checks again: a page is never the only gate
        if (tlou()) select_game("u1", true);   // the Collection's section, finished while The Last of Us is selected
        change_config("setup_done", Value::boolean(true));
        if (!g.playing) game_status();
        if (!text(g.config, "mp_setup").empty()) { show_tab("overview", true); return; }
        ask("yesno", "Your game is set up and ready to play.\n\nDo you also want to set up multiplayer now? It takes "
                     "the game's update 1.02 and your own PS3 copy of Uncharted 3 (and of Uncharted 2 for its "
                     "multiplayer) and runs a few steps; you can also do it later from the Multiplayer tab.",
            [](const Value &yes) {
                change_config("mp_setup", Value::text(yes.truthy() ? "wanted" : "skipped"));
                if (yes.truthy()) change_config("mp_section", Value::text("import"));   // the tab opens at the setup steps
                show_tab(yes.truthy() ? mp_tab() : "overview", true);
            });
    } else if (name == "mp_start") {   // OVERVIEW's "Set up multiplayer"
        change_config("mp_setup", Value::text("wanted"));
        change_config("mp_section", Value::text("import"));
        show_tab(mp_tab(), true);
    } else if (name == "mp_finish") {
        change_config("mp_setup", Value::text("done"));
        show_tab("overview", true);
    } else if (name == "show_tab") show_tab(text(&v), true);
    else if (name == "play_game") {   // OVERVIEW's Play on a game's campaign
        select_game(text(&v), true);
        if (!g.playing && setup_complete()) play();   // else SETUP shows what is missing
    }
    // the Multiplayer tabs
    else if (name == "u3mp_ps3_u3_add")
        ask_path("directory", "Pick a PS3 Uncharted 3 folder (game disc or RPCS3 dev_hdd0/game)", "", array(), [](const Value &a) {
            const std::string folder = text(&a);
            if (folder.empty()) return;
            Value list = array();
            if (const Value *old = g.config.get("u3mp_ps3_u3"))
                for (auto &f : old->items) if (text(&f) != folder) list.items.push_back(f);
            list.items.push_back(Value::text(folder));
            change_config("u3mp_ps3_u3", list);
        });
    else if (name == "u3mp_ps3_u3_clear") change_config("u3mp_ps3_u3", array());
    // the Multiplayer setup's own steps: the disc dump and RPCS3's game folder, each chosen on its own; a choice
    // replaces the earlier folder of its kind in the import's list (u3mp_ps3_u3)
    else if (name == "u3mp_disc_choose" || name == "u3mp_rpcs3_choose") {
        const bool disc = name == "u3mp_disc_choose";
        ask_path("directory", disc ? "Pick your Uncharted 3 disc dump's PS3_GAME/USRDIR" : "Pick RPCS3's dev_hdd0/game folder",
                 "", array(), [disc](const Value &a) {
                     if (!text(&a).empty()) u3_add_folder(text(&a), disc);
                 });
    }
    else if (name == "u3mp_data_change") {
        if (u3_running()) tell("info", "The import is running: change the folder when it has finished.");
        else
            ask_path("directory", "Pick the folder for the multiplayer files (about 9 GB)", "", array(), [](const Value &a) {
                if (text(&a).empty()) return;
                const std::string to = join(as_path(text(&a)), "U3 Multiplayer");
                // an Uncharted 2 import found beside the current folder (u2_dir) keeps being used where it is
                if (text(g.config, "u2mp_data").empty()) {
                    const std::string u2 = u2_dir();
                    if (is_file(join(u2, "state.json"))) change_config("u2mp_data", Value::text(u2));
                }
                if (move_import(u3_data(), to)) change_config("u3mp_data", Value::text(to));
            });
    }
    else if (name == "u3mp_data_open") action("open_folder", Value::text(u3_data()));
    else if (name == "u3mp_import") u3_import(false);
    else if (name == "u3mp_cancel") u3_cancel();
    else if (name == "u3mp_log") action("open_folder", Value::text(join(u3_data(), "import.log")));
    else if (name == "u3mp_keep_ps3") u3_keep_ps3(v.truthy());
    else if (name == "u2mp_keep_ps3") u2_keep_ps3(v.truthy());
    else if (name == "u2mp_ps3_choose")
        ask_path("directory", "Pick the PS3 Uncharted 2 folder", "", array(), [](const Value &a) {
            if (text(&a).empty()) return;
            change_config("u2mp_ps3", a);
        });
    else if (name == "u2mp_ps3_clear") change_config("u2mp_ps3", Value::text(""));
    else if (name == "u2mp_data_choose")
        ask_path("directory", "Pick RPCS3's dev_hdd0/game folder", "", array(), [](const Value &a) {
            if (!text(&a).empty()) change_config("u2mp_ps3_data", a);
        });
    else if (name == "u2mp_data_clear") change_config("u2mp_ps3_data", Value::text(""));
    // steps 2 and 3, both games: a PS3 package and its RAP licence (ps3_install), the game's ("pkg" buttons, config
    // ps3_pkg / ps3_rap) or a DLC's ("dlc" buttons, config dlc_pkg / dlc_rap)
    else if (name == "u3mp_pkg_choose" || name == "u2mp_pkg_choose" || name == "u3mp_pkg_rap" || name == "u2mp_pkg_rap" ||
             name == "u3mp_dlc_choose" || name == "u2mp_dlc_choose" || name == "u3mp_dlc_rap" || name == "u2mp_dlc_rap") {
        const std::string prefix = name.substr(0, 5) + (name.compare(5, 3, "dlc") == 0 ? "dlc_" : "ps3_");
        const bool pkg = name.compare(name.size() - 6, 6, "choose") == 0;
        Value types = array();
        types.items = {pkg ? pair("PS3 package", "*.pkg") : pair("RAP licence", "*.rap"), pair("All files", "*.*")};
        ask_path("open", pkg ? "Pick the PS3 package (.pkg)" : "Pick the package's RAP licence (<content id>.rap)", "", types,
                 [prefix, pkg](const Value &a) {
                     if (!text(&a).empty()) change_config(prefix + (pkg ? "pkg" : "rap"), a);
                 });
    } else if (name == "u3mp_pkg_install" || name == "u2mp_pkg_install") ps3_install(name.substr(0, 5), "ps3");
    else if (name == "u3mp_dlc_install" || name == "u2mp_dlc_install") ps3_install(name.substr(0, 5), "dlc");
    else if (name == "u2mp_dir_change") {
        if (u2_running()) tell("info", "The import is running: change the folder when it has finished.");
        else
            ask_path("directory", "Pick the folder for the Uncharted 2 multiplayer files (about 400 MB)", "", array(), [](const Value &a) {
                if (text(&a).empty()) return;
                const std::string to = join(as_path(text(&a)), "U2 Multiplayer");
                if (move_import(u2_dir(), to)) change_config("u2mp_data", Value::text(to));
            });
    } else if (name == "u2mp_dir_open") action("open_folder", Value::text(u2_dir()));
    else if (name == "u2mp_import") u2_import(false);
    else if (name == "u2mp_cancel") u2_cancel();
    else if (name == "u2mp_log") action("open_folder", Value::text(join(u2_dir(), "import.log")));
}

void handle(const Value &m) {
    const std::string op = text(m, "op");
    const Value *key = m.get("key");
    const Value value = m.get("value") ? *m.get("value") : Value::null();
    if (op == "model") {
        const std::string data = json::dump(model(), false);
        Value r = Value::object();
        r.set("re", Value::text("model"));
        if (data == g.last_model && !truthy(m.get("force"))) {
            r.set("same", Value::boolean(true));
        } else {
            g.last_model = data;
            Value parsed;
            json::parse(data, parsed);
            r.set("data", parsed);
        }
        emit(std::move(r));
    } else if (op == "config") change_config(text(key), value);
    else if (op == "ini") change_ini(text(key), value);
    else if (op == "game_setting") change_game_setting(text(key), value);
    else if (op == "ini_all") change_all_games(text(key), value);
    else if (op == "call") call(text(m, "name"), m.get("value"));
    else if (op == "act") {
        const std::string id = text(m, "id");
        if (id.compare(0, 7, "online:") == 0) online_act(id, text(m, "kind"), value);
    } else if (op == "game") select_game(text(key), true);
    else if (op == "playgame") { select_game(text(key), true); if (!g.playing) play(); }
    else if (op == "tab") show_tab(text(m, "name"), true);
    else if (op == "play") { if (g.playing) stop_game(); else play(); }
    else if (op == "update") { Value f = Value::object(); f.set("auto", Value::boolean(false)); update_op("install", f); }
    else if (op == "answer") {
        const int id = (int)(m.get("dialog") ? m.get("dialog")->i : 0);
        auto it = g.waiting.find(id);
        if (it != g.waiting.end()) {
            Answer then = it->second;
            g.waiting.erase(it);
            then(value);
        }
    } else if (op == "close") {
        if (g.playing)
            ask("yesno", "Your game is still open. Quit the launcher and leave the game running?",
                [](const Value &yes) { if (yes.truthy()) close_launcher(); });
        else
            close_launcher();
    }
}

// the timers: due ones, and what threads finished
void tick() {
    const long long now = now_ms();
    std::vector<Core::Timer> due;
    for (auto it = g.timers.begin(); it != g.timers.end();) {
        if (it->at <= now) { due.push_back(std::move(*it)); it = g.timers.erase(it); }
        else ++it;
    }
    for (auto &t : due) t.fn();
    std::deque<Fn> done;
    {
        std::lock_guard<std::mutex> l(g.done_lock);
        done.swap(g.done);
    }
    for (auto &f : done) f();
}

void every(long long ms, Fn fn) {   // a repeating timer
    auto repeat = std::make_shared<Fn>();
    *repeat = [ms, fn, repeat]() {
        if (g.closing) return;
        fn();
        after(ms, *repeat);
    };
    after(ms, *repeat);
}

// launcher.json records every setting (owner, 2026-11-23): next to the launcher's own keys (config.cpp fills the
// unset ones with their defaults), each game's runtime settings as the game uses them ("games".<game>."runtime": every
// key of probe-<game>.ini, defaults included) and the online section's settings ("online": u3-online.json as it is:
// the accounts; passwords and tokens stay the Windows-encrypted blobs that file holds). The
// game and the online program keep reading their own files; a missing one is made again from this record.
const char *const RECORD_GAMES[] = {"u1", "u2", "u3", "tlou"};
std::string online_settings_file() { return join(g.user_dir, "u3-online.json"); }
long long g_record_seen = -2;   // the sum of the recorded files' times when they were last recorded

bool write_text_file(const std::string &path, const std::string &text) {   // through a temporary file
#ifndef _WIN32
    return port::write_atomic(port::path_utf8(path), text.data(), text.size());
#else
    const std::wstring tmp = wide(path + ".tmp");
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD put = 0;
    const bool ok = WriteFile(h, text.data(), (DWORD)text.size(), &put, nullptr) && put == text.size();
    CloseHandle(h);
    return ok && MoveFileExW(tmp.c_str(), wide(path).c_str(), MOVEFILE_REPLACE_EXISTING);
#endif
}

long long recorded_times() {
    long long t = mtime_of(online_settings_file());
    for (const char *game : RECORD_GAMES) t += mtime_of(ini_file(game));
    return t;
}

void record_settings() {   // only writes launcher.json when something changed
    const long long seen = recorded_times();
    if (seen == g_record_seen) return;
    g_record_seen = seen;
    bool changed = false;
    Value *games = g.config.get("games");
    if (!games || !games->is_object()) games = &g.config.set("games", Value::object());
    for (const char *game : RECORD_GAMES) {
        Value &entry = games->setdefault(game, Value::object());
        const Value runtime = read_ini(game);
        const Value *old = entry.get("runtime");
        if (!runtime.fields.empty() && (!old || json::dump(*old, false) != json::dump(runtime, false))) {
            entry.set("runtime", runtime);
            changed = true;
        }
    }
    Value online;
    if (is_file(online_settings_file()) && json::parse(read_file(online_settings_file()), online) && online.is_object()) {
        const Value *old = g.config.get("online");
        if (!old || json::dump(*old, false) != json::dump(online, false)) {
            g.config.set("online", online);
            changed = true;
        }
    }
    if (changed) write_config();
}

void restore_settings() {   // before the online program and the game read them: a missing file comes back
    const Value *online = g.config.get("online");
    if (online && online->is_object() && !online->fields.empty() && !is_file(online_settings_file())) {
#ifdef _WIN32
        CreateDirectoryW(wide(g.user_dir).c_str(), nullptr);
#else
        std::error_code made;
        fs::create_directory(port::path_utf8(g.user_dir), made);
#endif
        write_text_file(online_settings_file(), json::dump(*online, true));
    }
    const Value *games = g.config.get("games");
    for (const char *game : RECORD_GAMES) {
        const Value *entry = games && games->is_object() ? games->get(game) : nullptr;
        const Value *runtime = entry && entry->is_object() ? entry->get("runtime") : nullptr;
        if (runtime && runtime->is_object() && !runtime->fields.empty() && !is_file(ini_file(game))) write_ini(game, *runtime);
    }
}

// LAUNCHER's Settings: export every setting launcher.json records (above) to a file, or import such a file. The
// export leaves out the online accounts' passwords and tokens (they are bound to this PC's user); an import keeps this
// PC's passwords and tokens for the same accounts. The imported record is written to the files the games and the
// online section read, then read back like at a start (defaults, migrations).
bool secret_name(const std::string &key) {
    std::string k;
    for (char ch : key) k += char(std::tolower((unsigned char)ch));
    return k.find("password") != std::string::npos || k.find("token") != std::string::npos;
}
void strip_secrets(Value &v) {
    if (v.is_object()) {
        v.fields.erase(std::remove_if(v.fields.begin(), v.fields.end(), [](const auto &f) { return secret_name(f.first); }),
                       v.fields.end());
        for (auto &f : v.fields) strip_secrets(f.second);
    } else if (v.kind == Value::Array) {
        for (auto &i : v.items) strip_secrets(i);
    }
}
// to (imported, no secrets) gets from's (this PC's) secrets back: objects by key, a list's entries by their "user"
void keep_secrets(Value &to, const Value &from) {
    if (to.is_object() && from.is_object()) {
        const bool same_user = text(to, "user") == text(from, "user");
        for (auto &f : from.fields) {
            if (secret_name(f.first)) {
                if (same_user && !to.get(f.first)) to.set(f.first, f.second);
            } else if (Value *t = to.get(f.first)) {
                keep_secrets(*t, f.second);
            }
        }
    } else if (to.kind == Value::Array && from.kind == Value::Array) {
        for (auto &t : to.items)
            for (auto &f : from.items)
                if (t.is_object() && f.is_object() && !text(t, "user").empty() && text(t, "user") == text(f, "user")) {
                    keep_secrets(t, f);
                    break;
                }
    }
}
Value settings_types() {
    Value types = array();
    types.items = {pair("Launcher settings", "*.json"), pair("All files", "*.*")};
    return types;
}
void settings_export() {
    record_settings();
    Value out = g.config;
    strip_secrets(out);
    // what this PC found out (its graphics card, the game folder's check, Wine's path), not a choice: it stays here
    for (const char *k : {"gpu", "setup_verified", "auto_setup_pending", "game_dir_unix"}) out.remove(k);
    out.set("ucmr_settings", Value::integer(1));   // marks a settings file (an import checks it)
    ask_path("save", "Save your launcher settings", "", settings_types(), [out](const Value &a) {
        std::string path = text(&a);
        if (path.empty()) return;
        if (port::path_utf8(path).extension().empty()) path += ".json";
        if (write_text_file(path, json::dump(out, true))) tell("info", "Your launcher settings are saved in " + path + ".");
        else tell("error", "The settings could not be saved in " + path + ".");
    });
}
// An import waits for the next start (settings_pending), because the running online section keeps its settings in
// memory and would write them over the imported ones: the file is copied beside launcher.json until then.
std::string settings_pending_file() { return join(g.data, "settings-import.json"); }
// At a start, before anything reads the settings: the imported launcher settings over launcher.json (settings the
// file lacks stay as they are), each game's settings file from its record, and the online settings with this PC's
// passwords and tokens kept. The start then reads them as usual (defaults, migrations).
void settings_pending() {
    const std::string pending = settings_pending_file();
    if (!is_file(pending)) return;
    Value imported;
    const bool ok = json::parse(read_file(pending), imported) && imported.is_object();
    std::error_code gone;
    port::fs::remove(port::path_utf8(pending), gone);
    if (!ok) return;
    imported.remove("ucmr_settings");
    if (Value *online = imported.get("online"); online && online->is_object()) {
        Value mine;   // this PC's online settings: their passwords and tokens stay
        if (is_file(online_settings_file()) && json::parse(read_file(online_settings_file()), mine)) keep_secrets(*online, mine);
        write_text_file(online_settings_file(), json::dump(*online, true));
    }
    if (const Value *games = imported.get("games"); games && games->is_object())
        for (const char *game : RECORD_GAMES) {
            const Value *entry = games->get(game);
            const Value *runtime = entry && entry->is_object() ? entry->get("runtime") : nullptr;
            if (runtime && runtime->is_object() && !runtime->fields.empty()) write_ini(game, *runtime);
        }
    Value config;
    if (!is_file(g.config_file) || !json::parse(read_file(g.config_file), config) || !config.is_object()) config = Value::object();
    for (auto &f : imported.fields) config.set(f.first, f.second);
    write_text_file(g.config_file, json::dump(config, true));
}
void settings_import() {
    ask_path("open", "Pick a launcher settings file", "", settings_types(), [](const Value &a) {
        const std::string path = text(&a);
        if (path.empty()) return;
        Value imported;
        if (!json::parse(read_file(path), imported) || !imported.is_object() || (!imported.get("ucmr_settings") && !imported.get("games"))) {
            tell("error", path + " is not a launcher settings file.");
            return;
        }
        ask("yesno", "Import the settings in " + path + "? They replace your current launcher, game and online settings "
                     "when the launcher starts again.",
            [imported](const Value &yes) {
                if (!yes.truthy()) return;
                if (!write_text_file(settings_pending_file(), json::dump(imported, true))) {
                    tell("error", "The settings could not be imported: " + settings_pending_file() + " cannot be written.");
                    return;
                }
                ask("yesno", "The imported settings are used from the next start. Close the launcher now? Then start it again.",
                    [](const Value &close) {
                        if (close.truthy()) close_launcher();
                    });
            });
    });
}

// Logs of earlier runs are kept LOG_DAYS days (log_history.h); at every start the older ones go, also when nothing
// ran since: the imports' logs (U3, U2, the U3 recipe's) and each game's run copies (attempts), hang reports, hang
// dumps and memory records
void prune_logs() {
    namespace fs = std::filesystem;
    const fs::path u3 = port::path(wide(u3_data())), u2 = port::path(wide(u2_dir()));
    prune_old_logs(u3, L"import.", L".log");
    prune_old_logs(u3 / L"recipe" / L"_recipe", L"log.", L".txt");
    prune_old_logs(u2, L"import.", L".log");
    prune_old_logs(u2, L"launcher-run.", L".log");
    for (const wchar_t *game : {L"uncharted", L"big2-ps4_Shipping", L"big3-ps4_Shipping", L"tlou"}) {
        const fs::path dir = port::path(wide(g.data)) / L"analysis" / game;
        prune_old_logs(dir / L"attempts", L"", L"");
        prune_old_logs(dir, L"hang-", L".txt");
        prune_old_logs(dir, L"memory-", L".csv");
        prune_old_logs(dir / L"dumps", L"hang-", L".dmp");
    }
}

#ifndef _WIN32
// ------------------------------------------------------------------------------------------------ the AppImage's first start

void appimage_install_question() {
    const std::string target = text(g.appimage, "install");
    if (target.empty()) return;
    ask("yesno",
        "Install UCMR Launcher?\n\nThis AppImage moves to " + target + " and starts from there; the application menu "
        "starts it from there too." + (truthy(g.appimage.get("replaces")) ? " The file there now is replaced." : "") +
        "\n\nYour games and settings stay in " + text(g.appimage, "data") + ".",
        [](const Value &yes) {
            const std::string why =
                text_call([&](char *o, int c) { return un_appimage_install(g.user_dir.c_str(), yes.truthy() ? 1 : 0, o, c); }).second;
            if (!why.empty()) tell("error", "UCMR couldn't be installed:\n" + why);
            else if (yes.truthy()) close_launcher();   // it starts again from its new place
        });
}

// Asked once the window is up: whether to use a tar.gz install's data (the AppImage uses that folder as its data
// folder from its next start, appimage.cpp takeover), then whether to install the AppImage in ~/Applications.
void appimage_questions() {
    const std::string folder = text(g.appimage, "takeover");
    if (folder.empty() || g.playing) return appimage_install_question();
    ask("yesno",
        "UCMR is installed in " + folder + " already.\n\nShould this AppImage use its games, imports and settings? They "
        "stay in that folder (nothing is copied or moved); the launcher starts again with them.\n\nNo: this AppImage "
        "starts with its own data in " + g.data + ".",
        [folder](const Value &yes) {
            if (!yes.truthy()) return appimage_install_question();
            const std::string why =
                text_call([&](char *o, int c) { return un_appimage_takeover(g.data.c_str(), folder.c_str(), o, c); }).second;
            if (!why.empty()) {
                tell("error", why);
                return appimage_install_question();
            }
            close_launcher();   // it starts again with that folder as its data folder
        });
}
#endif

void start(const std::string &root, const Value &args) {
    g.root = root;
    g.data = port::data_root(root);
    g.user_dir = join(join(g.data, "analysis"), "uncharted-user");
    g.u3mp_dir = join(join(root, "u3mp"), "patcher");
    g.u2mp_dir = join(g.user_dir, "u2mp");
    g.wine = un_wine() != 0;
    // A data folder of its own (the AppImage): the defaults file the package ships in analysis/uncharted-user, which
    // the runtime reads and an update of the other packages replaces (apply.cpp DEFAULTS), is the package's copy
    if (g.data != g.root) {
        const std::string own = join(join(join(root, "analysis"), "uncharted-user"), "disabled-optimizations.txt"),
                          copy = join(g.user_dir, "disabled-optimizations.txt");
        if (is_file(own) && read_file(copy) != read_file(own)) {
            std::error_code ec;
            std::filesystem::create_directories(port::path(wide(g.user_dir)), ec);
            write_text_file(copy, read_file(own));
        }
    }
#ifndef _WIN32
    if (text(args, "direct").empty()) {   // before the menu entry is written: it names a tar.gz install there may be
        Value offer;
        if (json::parse(text_call([](char *o, int c) { return un_appimage_offer(g.data.c_str(), g.user_dir.c_str(), o, c); }).second,
                        offer) && offer.is_object())
            g.appimage = offer;
    }
    un_menu_entry(port::arg(root).c_str(), port::arg(g.user_dir).c_str());   // the desktop menu entry (shortcuts.cpp)
#endif
    // Every install keeps its own settings file in its own folder (GitHub #47), so two launchers on one PC never read
    // or write each other's settings. Earlier versions kept one file for all installs (%APPDATA%\Uncharted Launcher,
    // under Wine the XDG data folder); an install without its own file yet starts from that one, once.
    g.config_file = join(g.data, "launcher.json");
    if (is_file(g.config_file)) {
        g.prefix_file = g.config_file;
    } else {
        const std::string shared = g.wine ? sys("shared_config") : "";
        g.prefix_file = !shared.empty() && is_file(shared) ? shared : appdata_file();
    }
    g.direct = text(args, "direct");
    if (const Value *s = args.get("screen")) if (s->is_object()) g.screen = *s;
    // a new install: no settings file of its own, none to start from, no game settings file: Auto setup runs once
    // (before the files below are written, which make every install look set up)
    bool fresh = !is_file(g.config_file) && !is_file(g.prefix_file);
    for (const char *file : {"probe-u1.ini", "probe-u2.ini", "probe-u3.ini", "probe.ini"}) fresh &= !is_file(join(g.user_dir, file));
    {
        auto t = text_call([](char *o, int c) { return un_system_tables(o, c); });
        Value tables;
        if (json::parse(t.second, tables) && tables.get("GAMES")) g.games = *tables.get("GAMES");
    }
    {
        auto t = text_call([](char *o, int c) { return un_settings_table("ini_defaults", o, c); });
        for (auto &line : lines_of(t.second)) {
            const size_t tab = line.find('\t');
            if (tab != std::string::npos) g.ini_defaults.set(line.substr(0, tab), Value::text(line.substr(tab + 1)));
        }
    }
    settings_pending();   // settings imported on LAUNCHER: in place before anything reads them
    {
        const port::arg_string cf = port::arg(g.config_file), pf = port::arg(g.prefix_file), ud = port::arg(g.user_dir);
        auto t = text_call([&](char *o, int c) { return un_config_read(cf.c_str(), pf.c_str(), ud.c_str(), g.wine ? 1 : 0, o, c); });
        Value cfg;
        if (json::parse(t.second, cfg) && cfg.is_object()) g.config = cfg;
    }
    // the folders picked in RecompLauncher (recomplauncher.json): each only when it holds that game
    for (const char *key : {"game_dir", "tlou_dir", "tlou_update_dir"}) {
        const std::string folder = text(args, key).empty() ? "" : as_path(text(args, key));
        const bool last = std::string(key) == "tlou_dir";
        if (last ? is_tlou_dir(folder) : is_game_dir(folder)) g.config.set(key, Value::text(folder));
    }
    if (!game_entry(game_key())) g.config.set("game", Value::text("u1"));
    if (fresh && g.direct.empty()) g.config.set("auto_setup_pending", Value::boolean(true));
    restore_settings();   // a game settings file or the online settings missing: made again from launcher.json's record
    for (const char *game : GAME_KEYS) {   // the ini is the source of truth for bindings, since the in-game menu edits it;
                                           // an ini with none yet gets the launcher's copy
        Value *games = g.config.get("games");
        if (!games) continue;
        Value *settings = games->get(game);
        if (!settings) continue;
        if (!controls_from_ini(read_ini(game), *settings)) write_ini(game, controls("to_ini", *settings));
    }
    reload_ini();
    g.gpu_name = text(g.config, "gpu");
    if (!g.gpu_name.empty())
        g.recommended = text_call([](char *o, int c) { return un_gpu_query("recommend", g.gpu_name.c_str(), -1, o, c); }).second;
    write_config();   // persist any migrations un_config_read applied, even if nothing else changes
    record_settings();
    g.detail = "During play, " + menu_keys() + " shows the in-game menu.";
    select_game(game_key(), false);
    std::string saved = text(g.config, "tab");
    if (saved == "display" || saved == "performance") saved = "graphics";   // the tabs before 0.10.78
    if (saved == "advanced") saved = "game";
    migrate_setup();   // again when the dump's comparison, running in its thread, has its result
    // until the game dump and update 1.02 check out and the steps are done, the launcher opens on SETUP; after that
    // it always opens on OVERVIEW
    show_tab(setup_complete() ? "overview" : "setup", false);
    u3_session_value();
    online_open();
    every(150, []() { poll_game(); if (++g.poll_count % 7 == 0) follow_ini(); });
    every(200, []() { update_op("tick"); });
    every(200, []() { online_tick(); });
    every(1000, []() { u3_poll(); u2_poll(); pkg_poll_all(); write_voice_settings(); });   // voice: a missing or unwritten file again
    every(2000, record_settings);   // the game's in-game menu and the online section change their own files
    after(4000, auto_updates_after_launcher);
    after(3000, []() { un_update_cleanup(port::arg(g.data).c_str()); });
    after(5000, prune_logs);
#ifndef _WIN32
    after(800, appimage_questions);
#endif
    if (g.direct.empty()) after(1500, []() { update_op("check"); });   // always: an outdated launcher plays no multiplayer
    if (g.direct.empty()) {   // detect the GPU off-thread (Windows is slow to enumerate) for the Quick Setup suggestion
        auto found = std::make_shared<std::string>();   // and this PC for Auto setup, which a new install runs now
        auto specs = std::make_shared<Value>();
        g.gpu_looking = true;
        background([found, specs, logs = game_logs()]() {
            *found = text_call([&](char *o, int c) { return un_gpu_recommendation(port::arg(logs).c_str(), o, c); }).second;
            *specs = detect_specs(logs);
            g.gpu_looking = false;
        }, [found, specs]() {
            g.specs = *specs;
            add_screen(g.specs);
            if (truthy(g.config.get("auto_setup_pending"))) auto_setup_all();
            std::vector<std::string> f;
            size_t at = 0;
            while (at <= found->size()) {
                size_t end = found->find('\t', at);
                if (end == std::string::npos) end = found->size();
                f.push_back(found->substr(at, end - at));
                at = end + 1;
            }
            if (f.size() < 3 || f[0].empty()) return;
            g.gpu_name = f[0];
            g.recommended = f[2];
            if (text(g.config, "gpu") != f[0]) change_config("gpu", Value::text(f[0]));
        });
    } else {   // --play mode: launch right away and quit together with the game
        select_game(g.direct, false);
        after(100, []() { play([](bool started) { if (!started) close_launcher(); }); });
    }
    g.open = true;
    Value ready = Value::object();
    ready.set("ev", Value::text("ready"));
    emit(std::move(ready));
}

std::string take_out() {
    Value list = array();
    list.items.swap(g.out);
    return json::dump(list, false);
}

}  // namespace

extern "C" {

UN_API int un_core_open(const un_path_char *root, const char *args_json) {
    if (g.open) return 0;
    Value args;
    json::parse(args_json ? args_json : "{}", args);
    start(utf8(port::wtext(root, L".")), args);
    return 0;
}

UN_API int un_core_send(const char *message_json, char *out, int cap) {
    static std::string pending;   // what did not fit last time goes first
    if (message_json) {
        Value m;
        if (json::parse(message_json, m) && m.is_object()) handle(m);
    }
    if (pending.empty()) pending = take_out();
    if ((int)pending.size() + 1 > cap) return -(int)(pending.size() + 1);
    const int r = give(pending, out, cap);
    pending.clear();
    return r;
}

UN_API int un_core_tick(char *out, int cap) {
    static std::string pending;
    if (pending.empty()) {
        tick();
        pending = take_out();
    }
    if ((int)pending.size() + 1 > cap) return -(int)(pending.size() + 1);
    const int r = give(pending, out, cap);
    pending.clear();
    return r;
}

UN_API void un_core_close(void) {
    g.closing = true;
    online_close();   // may wait while a game still uses its online session (no window then)
    // a GPU list still running (on Linux a Vulkan instance) ends before the program does, so the driver is not torn
    // down under it at exit; 10 s at most
    for (int i = 0; i < 200 && g.gpu_looking; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

}  // extern "C"
