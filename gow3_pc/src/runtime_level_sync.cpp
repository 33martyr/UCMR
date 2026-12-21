// runtime_level_sync.cpp - Uncharted 3 and Uncharted 2 multiplayer: the server's live data downloaded and converted by
// the game itself when the player picks Play Online / Multiplayer (runtime_level_sync.h).
//
// The launcher hands the game (environment, read once), for Uncharted 3:
//   UNCHARTED_U3MP_SYNC       the converter's command, its arguments separated by line breaks (u3import --server-only
//                             with the import's folders and the community server's DNS)
//   UNCHARTED_U3MP_SYNC_DIR   the import's recipe folder: the converter's "changed" paths are relative to it
//   UNCHARTED_U3MP_SYNC_LOG   the import log: the converter's output is added to it, as the launcher's runs were
// and the same three as UNCHARTED_U2MP_SYNC* for Uncharted 2 (u2import --server-only; its overlay folder recipe/work;
// its launcher-run.log). Without the command there is no sync (LAN-only installs, an older launcher): the game goes on
// at once.
#include "runtime_level_sync.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace level_sync {
namespace {

// ------------------------------------------------------------------------------------------------ the events
// One "@U3MP" / "@U2MP" event: a flat JSON object (strings, numbers, arrays of strings; anything else is skipped).
struct Field {
    std::string s;
    long long n = 0;
    bool number = false;
    std::vector<std::string> list;
};
using Event = std::map<std::string, Field>;

struct Json {
    const char *p, *end;
    void ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) ++p;
    }
    bool eat(char c) {
        ws();
        if (p < end && *p == c) {
            ++p;
            return true;
        }
        return false;
    }
    bool string(std::string &out) {
        ws();
        if (p >= end || *p != '"') return false;
        ++p;
        out.clear();
        while (p < end && *p != '"') {
            char c = *p++;
            if (c == '\\' && p < end) {
                c = *p++;
                switch (c) {
                case 'n': out += '\n'; continue;
                case 't': out += '\t'; continue;
                case 'r': out += '\r'; continue;
                case 'b': out += '\b'; continue;
                case 'f': out += '\f'; continue;
                case 'u': {
                    unsigned v = 0;
                    for (int i = 0; i < 4 && p < end; ++i, ++p) v = v * 16 + (unsigned)(std::isdigit((unsigned char)*p) ? *p - '0' : (std::tolower((unsigned char)*p) - 'a' + 10));
                    // UTF-8 for the basic plane (the converter's notes are ASCII; a surrogate pair stays two '?')
                    if (v >= 0xd800 && v < 0xe000) out += '?';
                    else if (v < 0x80) out += (char)v;
                    else if (v < 0x800) out += (char)(0xc0 | (v >> 6)), out += (char)(0x80 | (v & 0x3f));
                    else out += (char)(0xe0 | (v >> 12)), out += (char)(0x80 | ((v >> 6) & 0x3f)), out += (char)(0x80 | (v & 0x3f));
                    continue;
                }
                default: break;   // \" \\ \/
                }
            }
            out += c;
        }
        if (p >= end) return false;
        ++p;
        return true;
    }
    // a value of no interest (object, array of non-strings, true / false / null)
    bool skip() {
        ws();
        if (p >= end) return false;
        if (*p == '"') {
            std::string s;
            return string(s);
        }
        if (*p == '{' || *p == '[') {
            const char close = *p == '{' ? '}' : ']';
            ++p;
            if (eat(close)) return true;
            do {
                if (close == '}') {
                    std::string k;
                    if (!string(k) || !eat(':')) return false;
                }
                if (!skip()) return false;
            } while (eat(','));
            return eat(close);
        }
        while (p < end && *p != ',' && *p != '}' && *p != ']') ++p;
        return true;
    }
    bool value(Field &f) {
        ws();
        if (p >= end) return false;
        if (*p == '"') return string(f.s);
        if (*p == '-' || std::isdigit((unsigned char)*p)) {
            char *stop = nullptr;
            f.n = std::strtoll(p, &stop, 10);
            f.number = true;
            p = stop;
            while (p < end && (std::isdigit((unsigned char)*p) || *p == '.' || *p == 'e' || *p == 'E' || *p == '+' || *p == '-')) ++p;
            return true;
        }
        if (*p == '[') {
            const char *at = p;
            ++p;
            if (eat(']')) return true;
            do {
                std::string s;
                if (!string(s)) {   // not an array of strings
                    p = at;
                    f.list.clear();
                    return skip();
                }
                f.list.push_back(s);
            } while (eat(','));
            return eat(']');
        }
        return skip();
    }
};

bool parse_event(const std::string &line, Event &e) {
    // u3import's "@U3MP ", u2import's "@U2MP ": the same form
    if (line.size() < 6 || line.compare(0, 2, "@U") != 0 || (line[2] != '3' && line[2] != '2') || line.compare(3, 3, "MP ") != 0)
        return false;
    Json j{line.data() + 6, line.data() + line.size()};
    if (!j.eat('{')) return false;
    if (j.eat('}')) return true;
    do {
        std::string k;
        Field f;
        if (!j.string(k) || !j.eat(':') || !j.value(f)) return false;
        e[k] = f;
    } while (j.eat(','));
    return j.eat('}');
}
const std::string &text(const Event &e, const char *k) {
    static const std::string none;
    const auto it = e.find(k);
    return it == e.end() ? none : it->second.s;
}
long long number(const Event &e, const char *k) {
    const auto it = e.find(k);
    return it == e.end() || !it->second.number ? -1 : it->second.n;
}

}  // namespace

void Progress::feed(const std::string &line) {
    Event e;
    if (!parse_event(line, e)) return;
    const std::string &phase = text(e, "phase"), &status = text(e, "status");
    auto show = [&](long long s) {
        if (s > step) step = (uint32_t)s;
    };
    if (phase == "server") {
        if (e.count("changed")) {
            changed = e["changed"].list;
            return;
        }
        if (status == "running") {
            if (text(e, "stage") == "convert") {
                converting = true;
                show(8);
            } else
                show(1);
            return;
        }
        if (status.empty()) return;
        finished = true;
        this->status = status;
        note = text(e, "note");
        if (status == "ok" && converting) show(18);
    } else if (phase == "data2") {
        if (status == "running") {
            const long long got = number(e, "got"), total = number(e, "total");
            show(1);
            if (got >= 0 && total > 0) show(1 + std::min<long long>(6, got * 6 / total));
        } else if (status == "ok")
            show(7);
    } else if (phase == "recipe" && converting && status == "running") {
        const long long n = number(e, "step"), total = number(e, "total");
        if (n > 0 && total > 0) show(8 + std::min<long long>(9, (n - 1) * 10 / total));
    }
}

const char *const RESTART_NOTE = "New level data from the server is in place: start the game again to play online.";

Read read_kind(const std::string &rel) {
    std::string name = rel.substr(rel.find_last_of("/\\") == std::string::npos ? 0 : rel.find_last_of("/\\") + 1);
    for (char &c : name) c = (char)std::tolower((unsigned char)c);
    auto ends = [&](const char *x) {
        const size_t n = std::strlen(x);
        return name.size() >= n && name.compare(name.size() - n, n, x) == 0;
    };
    // pak<n>_ps4.txt: the level registry of the game's package folder pak<n> (Uncharted 3 pak23, Uncharted 2 pak22)
    if (name.size() > 11 && name.compare(0, 3, "pak") == 0 && ends("_ps4.txt") &&
        std::all_of(name.begin() + 3, name.end() - 8, [](char c) { return std::isdigit((unsigned char)c) != 0; }))
        return Read::Registry;
    // packages (levels, actors) and pictures are read again each time the game loads them
    if (ends(".pak") || ends(".dds")) return Read::PerUse;
    // a text bank (text1/.../<n>.networking: the server's text merged in, u3fix text1-merge) is held: the game's text
    // database loads it again in place (text_bank, the game's reloader), so a new Lab map name shows this run
    return Read::Held;
}

bool text_bank(const std::string &rel) {
    std::string k = rel;
    for (char &c : k) c = c == '\\' ? '/' : (char)std::tolower((unsigned char)c);
    if (k.find("/text1/") == std::string::npos && k.compare(0, 6, "text1/") != 0) return false;
    for (const char *ext : {".networking", ".common", ".subtitles"}) {
        const size_t n = std::strlen(ext);
        if (k.size() > n && k.compare(k.size() - n, n, ext) == 0) return true;
    }
    return false;
}

bool net_module(const std::string &rel) {
    if (!script_module(rel)) return false;
    const size_t slash = rel.find_last_of("/\\");
    std::string name = rel.substr(slash + 1);
    for (char &c : name) c = (char)std::tolower((unsigned char)c);
    return name == "net.bin";
}

bool module_list(const std::string &rel) {
    if (!script_module(rel)) return false;
    const size_t slash = rel.find_last_of("/\\");
    std::string name = rel.substr(slash + 1);
    for (char &c : name) c = (char)std::tolower((unsigned char)c);
    return name == "modules.bin";
}

bool module_sizes_only(const std::string &before, const std::string &after) {
    if (before.size() != after.size() || before.size() < 0x18 || before.compare(0, 4, "00CD") != 0) return false;
    const auto *d = reinterpret_cast<const unsigned char *>(before.data());
    const uint64_t size = before.size();
    auto u32 = [&](uint64_t o, uint32_t &v) {
        if (o > size || size - o < 4) return false;
        v = (uint32_t)d[o] | (uint32_t)d[o + 1] << 8 | (uint32_t)d[o + 2] << 16 | (uint32_t)d[o + 3] << 24;
        return true;
    };
    auto u64 = [&](uint64_t o, uint64_t &v) {
        uint32_t lo = 0, hi = 0;
        if (!u32(o, lo) || !u32(o + 4, hi)) return false;
        v = (uint64_t)hi << 32 | lo;
        return true;
    };
    // the module list: symbols of the module-list type, each {u32 count, pointer to entries of 0x28 bytes}; an entry's
    // reserved size is the word at +0x10
    constexpr uint32_t kModuleList = 0x61183179;
    std::set<uint64_t> words;
    uint32_t symbols = 0;
    if (!u32(0x14, symbols) || symbols > (size - 0x18) / 16) return false;
    for (uint32_t i = 0; i < symbols; ++i) {
        uint32_t type = 0, count = 0;
        uint64_t at = 0, entries = 0;
        if (!u32(0x18 + 16ull * i + 4, type) || !u64(0x18 + 16ull * i + 8, at)) return false;
        if (type != kModuleList) continue;
        if (!u32(at, count) || !u64(at + 8, entries) || entries > size || count > (size - entries) / 0x28) return false;
        for (uint32_t k = 0; k < count; ++k) words.insert(entries + 0x28ull * k + 0x10);
    }
    for (uint64_t o = 0; o < size; ++o) {
        if (before[o] == after[o]) continue;
        auto w = words.upper_bound(o);   // the size word holding o, if any: the last one that starts at or before o
        if (w == words.begin() || o - *std::prev(w) >= 8) return false;
    }
    return true;
}

bool script_module(const std::string &rel) {
    std::string k = rel;
    for (char &c : k) c = c == '\\' ? '/' : (char)std::tolower((unsigned char)c);
    // .../dc<digits>/ps4/<name>.bin
    const size_t slash = k.find_last_of('/');
    if (slash == std::string::npos || k.size() < slash + 5 || k.compare(k.size() - 4, 4, ".bin") != 0) return false;
    if (slash < 4 || k.compare(slash - 4, 4, "/ps4") != 0) return false;
    size_t d = slash - 4;   // the '/' before ps4
    size_t digits = 0;
    while (d > 0 && std::isdigit((unsigned char)k[d - 1])) --d, ++digits;
    return digits > 0 && d >= 3 && k.compare(d - 3, 3, "/dc") == 0;
}

int outcome(const Progress &p, int exit_code, const std::function<bool(const std::string &)> &opened, std::string &note,
            const std::function<bool(const std::string &)> &taken,
            const std::function<bool(const std::string &)> &reloaded) {
    if (exit_code < 0) {
        note = "The level data converter could not be started.";
        return LEVEL_SYNC_KEPT;
    }
    if (!p.finished) {
        note = "The level data converter stopped (code " + std::to_string(exit_code) + ").";
        return LEVEL_SYNC_KEPT;
    }
    if (p.status != "ok") {
        note = p.status == "later" ? "The multiplayer files need an update first: open the launcher." : p.note;
        if (note.empty()) note = "The server's level data could not be synced.";
        return LEVEL_SYNC_KEPT;
    }
    for (const std::string &f : p.changed) {
        if (!opened(f)) continue;
        const Read k = read_kind(f);
        if (k == Read::PerUse || (k == Read::Registry && taken && taken(f)) || (reloaded && reloaded(f))) continue;
        note = RESTART_NOTE;
        return LEVEL_SYNC_RESTART;
    }
    note.clear();
    return LEVEL_SYNC_DONE;
}

bool registry_entries(const std::string &text, std::vector<LevelEntry> &out) {
    out.clear();
    std::set<std::string> names;
    static const char KEY[] = "level-name";
    const size_t key = sizeof KEY - 1;
    LevelEntry *cur = nullptr;
    size_t body = 0;
    for (size_t a = 0; a < text.size();) {
        size_t b = text.find('\n', a);
        const size_t next = b == std::string::npos ? text.size() : b + 1;
        if (text.compare(a, key, KEY) == 0) {
            if (cur) cur->body = text.substr(body, a - body);
            // the loader's "level-name %s": blanks, then the name up to the next blank
            size_t s = a + key;
            const size_t e = b == std::string::npos ? text.size() : b;
            while (s < e && std::isspace((unsigned char)text[s])) ++s;
            size_t t = s;
            while (t < e && !std::isspace((unsigned char)text[t])) ++t;
            out.push_back(LevelEntry{text.substr(s, t - s), std::string()});
            cur = &out.back();
            if (cur->name.empty() || !names.insert(cur->name).second) return false;
            body = next;
        }
        a = next;
    }
    if (cur) cur->body = text.substr(body);
    return true;
}

RegistryChange registry_change(const std::string &before, const std::string &after) {
    RegistryChange c;
    std::vector<LevelEntry> old_entries, new_entries;
    if (!registry_entries(before, old_entries) || !registry_entries(after, new_entries)) return c;
    std::map<std::string, const LevelEntry *> old_by_name;
    for (const LevelEntry &e : old_entries) old_by_name[e.name] = &e;
    size_t kept = 0;
    for (const LevelEntry &e : new_entries) {
        const auto it = old_by_name.find(e.name);
        if (it == old_by_name.end()) {
            c.added.push_back(e);
            continue;
        }
        ++kept;
        if (it->second->body != e.body) c.changed.push_back(e);
    }
    if (kept < old_entries.size()) {
        std::set<std::string> now;
        for (const LevelEntry &e : new_entries) now.insert(e.name);
        for (const LevelEntry &e : old_entries)
            if (!now.count(e.name)) c.removed.push_back(e.name);
    }
    c.ok = true;   // entries taken away stay in the game's table, unused (work() says so)
    return c;
}

// ------------------------------------------------------------------------------------------------ platform
#ifdef _WIN32
namespace {
std::wstring wide(const std::string &s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
// one argument as CommandLineToArgvW reads it back
void quote(std::wstring &cmd, const std::wstring &a) {
    if (!cmd.empty()) cmd += L' ';
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) {
        cmd += a;
        return;
    }
    cmd += L'"';
    for (size_t i = 0;; ++i) {
        size_t slashes = 0;
        while (i < a.size() && a[i] == L'\\') ++i, ++slashes;
        if (i == a.size()) {
            cmd.append(slashes * 2, L'\\');
            break;
        }
        if (a[i] == L'"') cmd.append(slashes * 2 + 1, L'\\');
        else cmd.append(slashes, L'\\');
        cmd += a[i];
    }
    cmd += L'"';
}
}  // namespace
#endif

int run_lines(const std::vector<std::string> &argv, const std::function<void(const std::string &)> &line) {
    if (argv.empty()) return -1;
    std::string pending;
    auto take = [&](const char *data, size_t n) {
        pending.append(data, n);
        for (size_t at; (at = pending.find('\n')) != std::string::npos;) {
            std::string one = pending.substr(0, at);
            pending.erase(0, at + 1);
            while (!one.empty() && one.back() == '\r') one.pop_back();   // a text-mode child on Windows writes \r\r\n for \r\n
            line(one);
        }
    };
#ifdef _WIN32
    std::wstring cmd;
    for (const std::string &a : argv) quote(cmd, wide(a));
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE read_end = nullptr, write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &inherit, 0)) return -1;
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = write_end;
    si.hStdError = write_end;
    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(write_end);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!started) {
        CloseHandle(read_end);
        return -1;
    }
    CloseHandle(pi.hThread);
    char buf[4096];
    DWORD got = 0;
    while (ReadFile(read_end, buf, sizeof buf, &got, nullptr) && got) take(buf, got);
    CloseHandle(read_end);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
#else
    int fd[2];
    if (pipe(fd) != 0) return -1;
    fcntl(fd[0], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, fd[1], 1);
    posix_spawn_file_actions_adddup2(&actions, fd[1], 2);
    posix_spawn_file_actions_addclose(&actions, fd[1]);
    std::vector<std::string> copy = argv;
    std::vector<char *> args;
    for (std::string &a : copy) args.push_back(&a[0]);
    args.push_back(nullptr);
    pid_t pid = -1;
    const bool started = posix_spawn(&pid, args[0], &actions, nullptr, args.data(), environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    ::close(fd[1]);
    if (!started) {
        ::close(fd[0]);
        return -1;
    }
    char buf[4096];
    for (ssize_t got; (got = ::read(fd[0], buf, sizeof buf)) != 0;) {
        if (got < 0) {
            if (errno == EINTR) continue;
            break;
        }
        take(buf, (size_t)got);
    }
    ::close(fd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    const int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
#endif
    if (!pending.empty()) line(pending);
    return (int)code;
}

}  // namespace level_sync

// ------------------------------------------------------------------------------------------------ the game's sync
namespace {

using namespace level_sync;

// a variable of the launcher's hand-off as UTF-8 ("" when not set)
std::string env_utf8(const char *name) {
#ifdef _WIN32
    std::wstring w;
    for (const char *c = name; *c; ++c) w += (wchar_t)*c;
    const wchar_t *v = _wgetenv(w.c_str());
    if (!v || !*v) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, v, -1, nullptr, 0, nullptr, nullptr);
    std::string s((size_t)(n > 0 ? n - 1 : 0), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, v, -1, &s[0], n, nullptr, nullptr);
    return s;
#else
    const char *v = std::getenv(name);
    return v ? v : "";
#endif
}
// a host path as a key: '/' separators, no doubled ones, no trailing one; Windows: without case
std::string path_key(const std::string &p) {
    std::string k;
    for (char c : p) {
        if (c == '\\') c = '/';
        if (c == '/' && !k.empty() && k.back() == '/') continue;
#ifdef _WIN32
        c = (char)std::tolower((unsigned char)c);
#endif
        k += c;
    }
    while (k.size() > 1 && k.back() == '/') k.pop_back();
    return k;
}
void append_log(const std::string &path, const std::string &text) {
    if (path.empty()) return;
#ifdef _WIN32
    std::FILE *f = _wfopen(wide(path).c_str(), L"ab");
#else
    std::FILE *f = std::fopen(path.c_str(), "ab");
#endif
    if (!f) return;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}
bool write_file(const std::string &path, const std::string &text) {
#ifdef _WIN32
    std::FILE *f = _wfopen(wide(path).c_str(), L"wb");
#else
    std::FILE *f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    return std::fclose(f) == 0 && ok;
}
bool read_file(const std::string &path, std::string &out) {
#ifdef _WIN32
    std::FILE *f = _wfopen(wide(path).c_str(), L"rb");
#else
    std::FILE *f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) return false;
    out.clear();
    char b[65536];
    size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}

struct Config {
    std::vector<std::string> argv;
    std::string dir, log;   // dir: path_key of the folder the converter's "changed" paths are relative to
    const char *title;      // the game's entry, for the log
};
Config read_config(const std::string &var, const char *title) {
    Config x;
    const std::string cmd = env_utf8(var.c_str());
    for (size_t a = 0; a < cmd.size();) {
        size_t b = cmd.find('\n', a);
        if (b == std::string::npos) b = cmd.size();
        if (b > a) x.argv.push_back(cmd.substr(a, b - a));
        a = b + 1;
    }
    x.dir = env_utf8((var + "_DIR").c_str());
    if (!x.dir.empty()) x.dir = path_key(x.dir);
    x.log = env_utf8((var + "_LOG").c_str());
    x.title = title;
    return x;
}
// game 2 or 3 (the launcher hands both: the Collection menu can switch games)
const Config &config(int game) {
    static const Config u3 = read_config("UNCHARTED_U3MP_SYNC", "Uncharted 3 Play Online");
    static const Config u2 = read_config("UNCHARTED_U2MP_SYNC", "Uncharted 2 Multiplayer");
    return game == 2 ? u2 : u3;
}

// internal result: the files are in place, and changed level registry entries are still to be taken into the game's
// level table on the game's thread (the next poll does it, then answers DONE or RESTART)
constexpr int LEVEL_SYNC_TAKE = 100;

std::mutex g_lock;
bool g_running = false, g_started = false;
int g_game = 3;   // the game of the sync started last (one at a time)
bool g_restart[2] = {};   // Uncharted 2, 3: a sync of this run needed a restart
int g_result = LEVEL_SYNC_NONE;
bool g_update_due = false;   // the last finished sync was kept because the import is not current (op 5)
Progress g_progress;
std::string g_note;
std::set<std::string> g_opened;   // path keys of the files below an import's folder the game opened
// the level registries the game read (path key): the text its level table holds now, captured before the first sync
// could change the file and replaced only when a change was taken into the table
struct Registry {
    int game;
    std::string text;
    std::set<std::string> gone;   // entries the game's table has that the registry took away since
};
std::map<std::string, Registry> g_registry;
// the module lists the game read (path key): their bytes before the first sync of the run could change them, which is
// what the game holds (it reads the list once, at boot)
std::map<std::string, std::string> g_module_lists;
RegistryUpdater g_updater[2] = {};   // Uncharted 2, 3
std::string g_updater_none[2];       // why there is none
bool g_modules_follow[2] = {true, true};   // Uncharted 2, 3: a script module's memory follows its file's size
bool g_net_reloads[2] = {};   // Uncharted 2, 3: the caller loads the net script module again (op 2)
std::string g_data_dir;      // the game's /data on the host (Uncharted 3's helper reads u3-ps3-values.bin there)
bool g_net_stale[2] = {};     // Uncharted 2, 3: a sync changed the net script module the game holds (op 4), until the
                              // caller has loaded it again (op 3)
struct Take {
    std::string key, text;   // the registry and its new text
    RegistryChange change;
};
std::vector<Take> g_take;   // with LEVEL_SYNC_TAKE: what the next poll takes into the level table
struct Text {
    std::string rel;   // the text bank, relative to the import's folder
    uint64_t size;
};
std::vector<Text> g_texts;   // with LEVEL_SYNC_TAKE: the text banks the next poll loads again
TextReloader g_text_reloader[2] = {};   // Uncharted 2, 3
std::string g_text_none[2];             // why there is none
bool g_taking = false;      // a poll is taking it (outside the lock: the updater runs game code)

bool is_registry_key(const std::string &k) { return read_kind(k) == Read::Registry; }
int game_index(int game) { return game == 2 ? 0 : 1; }

void work() {
    const Config &c = config(g_game);   // set before the thread started, not changed while it runs
    {   // the registries the game has read, as they are before the converter changes anything
        std::vector<std::string> keys;
        {
            std::lock_guard<std::mutex> l(g_lock);
            for (const std::string &k : g_opened)
                if (!c.dir.empty() && k.size() > c.dir.size() && k.compare(0, c.dir.size(), c.dir) == 0 && k[c.dir.size()] == '/' &&
                    ((is_registry_key(k) && !g_registry.count(k)) || (module_list(k) && !g_module_lists.count(k))))
                    keys.push_back(k);
        }
        for (const std::string &k : keys) {
            std::string text;
            if (!read_file(k, text)) continue;
            std::lock_guard<std::mutex> l(g_lock);
            if (module_list(k)) g_module_lists.emplace(k, std::move(text));
            else g_registry.emplace(k, Registry{g_game, std::move(text), {}});
        }
    }
    std::string stamp;
    {
        char b[40];
        const std::time_t t = std::time(nullptr);
        std::strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", std::localtime(&t));
        stamp = b;
    }
    append_log(c.log, "\n==== " + stamp + " " + c.title + ": server data sync (the game runs the converter)\n");
    size_t read_so_far = 0, registries = 0;   // what the restart decision can rely on (files below the import's folder)
    {
        std::lock_guard<std::mutex> l(g_lock);
        for (const std::string &k : g_opened)
            if (!c.dir.empty() && k.size() > c.dir.size() && k.compare(0, c.dir.size(), c.dir) == 0 && k[c.dir.size()] == '/') ++read_so_far;
        for (const auto &[k, r] : g_registry) registries += r.game == g_game;
    }
    const std::string counts = std::to_string(read_so_far) + " files of the import read by the game so far, " +
                               std::to_string(registries) + " level registries kept";
    append_log(c.log, counts + "\n");
    std::printf("Runtime: level sync: the server's data is checked and converted (%s)\n", counts.c_str());
    std::fflush(stdout);
    const int code = run_lines(c.argv, [&](const std::string &line) {
        append_log(c.log, line + "\n");
        std::lock_guard<std::mutex> l(g_lock);
        g_progress.feed(line);
    });
    Progress p;
    {
        std::lock_guard<std::mutex> l(g_lock);
        p = g_progress;
    }
    // the converter's new or changed files join the game's file index (a file only replaced is read anew anyway)
    if (p.finished && p.status == "ok" && !p.changed.empty()) runtime_file_reindex_overlays();
    auto opened = [&](const std::string &rel) {
        std::lock_guard<std::mutex> l(g_lock);
        return g_opened.count(path_key(c.dir + "/" + rel)) != 0;
    };
    // the level registries the game holds: what changed since it read them (compared by content, so a change an earlier
    // sync of this run made but could not take counts too)
    std::vector<Take> take;
    std::string held_why;   // a registry change that cannot be taken in the running game
    std::map<std::string, Registry> regs;
    {
        std::lock_guard<std::mutex> l(g_lock);
        for (const auto &[k, r] : g_registry)
            if (r.game == g_game) regs.emplace(k, r);
    }
    for (const auto &[k, r] : regs) {
        std::string now;
        if (!read_file(k, now)) {
            held_why = "the level registry could not be read again";
            continue;
        }
        if (now == r.text) continue;
        RegistryChange ch = registry_change(r.text, now);
        if (!ch.ok) {
            held_why = "the level registry has an entry twice or without a name";
            continue;
        }
        // a name taken away earlier and given again: the game's table still has its entry, so it is read again as a
        // changed one (both updaters refuse a new entry with a name they know)
        for (auto it = ch.added.begin(); it != ch.added.end();)
            if (r.gone.count(it->name)) {
                ch.changed.push_back(std::move(*it));
                it = ch.added.erase(it);
            } else {
                ++it;
            }
        if (!ch.removed.empty()) {
            // the game's level table is never shortened (its entries are found by name, and a loaded level points
            // into it): an entry the server took away stays there, unused, as the server's net script names no game on
            // it any more; the next start reads the registry without it
            std::string names;
            for (const std::string &n : ch.removed) names += (names.empty() ? "" : ", ") + n;
            const std::string line = "level registry: " + std::to_string(ch.removed.size()) +
                                     " entries the server took away stay in the game's level table, unused, until the next start (" +
                                     names + ")";
            std::printf("Runtime: level sync: %s\n", line.c_str());
            append_log(c.log, line + "\n");
            std::lock_guard<std::mutex> l(g_lock);
            g_registry[k].gone.insert(ch.removed.begin(), ch.removed.end());
        }
        if (ch.changed.empty() && ch.added.empty()) {
            std::lock_guard<std::mutex> l(g_lock);   // nothing to take: the registry as it is now is the one compared next
            g_registry[k].text = now;
            continue;
        }
        take.push_back(Take{k, std::move(now), std::move(ch)});
    }
    bool updater = false, modules_follow = true, net_reloads = false, text_reloader = false;
    std::string updater_none, text_none;
    {
        std::lock_guard<std::mutex> l(g_lock);
        updater = g_updater[game_index(g_game)] != nullptr;
        updater_none = g_updater_none[game_index(g_game)];
        modules_follow = g_modules_follow[game_index(g_game)];
        net_reloads = g_net_reloads[game_index(g_game)];
        text_reloader = g_text_reloader[game_index(g_game)] != nullptr;
        text_none = g_text_none[game_index(g_game)];
    }
    // the net script module the caller loads again (op 2): only when the game reserves module memory for the file's
    // current size, else the new, bigger file would overrun the block the boot list gave it
    auto net_again = [&](const std::string &rel) { return net_reloads && modules_follow && net_module(rel); };
    // a text bank: the game's text database loads it again (on the thread that polls)
    auto text_again = [&](const std::string &rel) { return text_reloader && text_bank(rel); };
    // the module list: only module size words changed (a server's net.bin of another size) while module memory follows
    // the file sizes, so what the game holds from boot serves the new files as well
    auto sizes_only = [&](const std::string &rel) {
        if (!modules_follow || !module_list(rel)) return false;
        std::string boot, now;
        {
            std::lock_guard<std::mutex> l(g_lock);
            auto it = g_module_lists.find(path_key(c.dir + "/" + rel));
            if (it == g_module_lists.end()) return false;
            boot = it->second;
        }
        return read_file(c.dir + "/" + rel, now) && module_sizes_only(boot, now);
    };
    auto reloaded = [&](const std::string &rel) { return net_again(rel) || text_again(rel) || sizes_only(rel); };
    std::vector<Text> texts;
    // Uncharted 3: the helper's PS3-only values (the recipe step ps3-values pairs the PS3 net games with the net script
    // module, so a sync can make them anew). The launcher copies them into the game's /data only before the game
    // starts; the sync does the same, and the helper reads them again after the sync.
    if (g_game == 3 && p.finished && p.status == "ok") {
        std::string data_dir, from, to;
        {
            std::lock_guard<std::mutex> l(g_lock);
            data_dir = g_data_dir;
        }
        if (!data_dir.empty() && read_file(c.dir + "/work/ps3-values/u3-ps3-values.bin", from) && !from.empty() &&
            (!read_file(data_dir + "/u3-ps3-values.bin", to) || to != from)) {
            const bool put = write_file(data_dir + "/u3-ps3-values.bin", from);
            const std::string line = put ? "the PS3-only values (u3-ps3-values.bin) changed: put in the game's /data"
                                         : "the PS3-only values (u3-ps3-values.bin) changed but could not be written to the game's /data";
            std::printf("Runtime: level sync: %s\n", line.c_str());
            append_log(c.log, line + "\n");
        }
    }
    std::string note;
    int result = outcome(p, code, opened, note, [&](const std::string &rel) { return regs.count(path_key(c.dir + "/" + rel)) != 0; },
                         reloaded);
    // every changed file the game had already read, and what it means
    bool net_changed = false;
    if (result != LEVEL_SYNC_KEPT)
        for (const std::string &f : p.changed) {
            if (!opened(f)) continue;
            const Read k = read_kind(f);
            const bool tracked = regs.count(path_key(c.dir + "/" + f)) != 0;
            const bool held = k != Read::PerUse && !(k == Read::Registry && tracked);
            const bool again = held && net_again(f), text = held && !again && text_again(f);
            const bool sizes = held && !again && !text && sizes_only(f);
            net_changed = net_changed || again;
            if (text) {
                std::string bytes;
                texts.push_back(Text{f, read_file(c.dir + "/" + f, bytes) ? bytes.size() : 0});
            }
            const std::string kept = text_bank(f) && !text_none.empty()
                                         ? "kept in memory by the game: a restart reads it (no text bank reload: " + text_none + ")"
                                         : "kept in memory by the game: a restart reads it";
            const std::string what = k == Read::PerUse                ? "read again when the game loads it"
                                     : k == Read::Registry && tracked ? "level registry: its changes can go into the game's level table"
                                     : again ? "the net script module: loaded again from the new file before the game goes online"
                                     : text  ? "text bank: the game's text database loads it again from the new file"
                                     : sizes ? "module list: only module sizes changed, and the game reserves module memory by file size"
                                             : kept;
            std::printf("Runtime: level sync: changed after the game read it: %s (%s)\n", f.c_str(), what.c_str());
            append_log(c.log, "changed after the game read it: " + f + " (" + what + ")\n");
        }
    // a file the game read and keeps in memory changed: that stays so for the rest of the run (every later sync says so
    // too). A level registry is compared by its content at each sync instead: one not taken now is found again later.
    // So does a script module file that changed while the game's module memory does not follow file sizes: it is not
    // changed again by a later sync, but still too big for what the game reserves.
    bool held_changed = result == LEVEL_SYNC_RESTART;
    if (result == LEVEL_SYNC_DONE && !modules_follow)
        for (const std::string &f : p.changed)
            if (script_module(f) && !opened(f)) {
                const std::string why = "script module " + f + " changed and the game reserves module memory from the list it read at boot";
                std::printf("Runtime: level sync: %s\n", why.c_str());
                append_log(c.log, why + "\n");
                result = LEVEL_SYNC_RESTART;
                note = RESTART_NOTE;
                held_changed = true;
                break;
            }
    if (result == LEVEL_SYNC_DONE && (!held_why.empty() || (!take.empty() && !updater))) {
        if (held_why.empty())
            held_why = "the game's level table cannot be updated in this run (" + (updater_none.empty() ? std::string("no updater") : updater_none) + ")";
        std::printf("Runtime: level sync: %s\n", held_why.c_str());
        append_log(c.log, "level registry: " + held_why + "\n");
        result = LEVEL_SYNC_RESTART;
        note = RESTART_NOTE;
    }
    {
        std::lock_guard<std::mutex> l(g_lock);
        bool &stale = g_restart[game_index(g_game)];
        if (held_changed) {
            stale = true;
        } else if (stale) {
            result = LEVEL_SYNC_RESTART;
            note = RESTART_NOTE;
        }
    }
    if (result == LEVEL_SYNC_DONE && (!take.empty() || !texts.empty())) result = LEVEL_SYNC_TAKE;
    net_changed = net_changed && (result == LEVEL_SYNC_DONE || result == LEVEL_SYNC_TAKE);
    std::printf("Runtime: level sync: %s%s (converter exit %d, %zu files changed)%s%s\n",
                result == LEVEL_SYNC_DONE     ? "in place"
                : result == LEVEL_SYNC_TAKE   ? "in place, the level registry's changes and text banks go into the running game"
                : result == LEVEL_SYNC_RESTART ? "in place, restart needed"
                                              : "kept the files the game has",
                net_changed ? ", the net script module is loaded again before the game goes online" : "", code, p.changed.size(),
                note.empty() ? "" : ": ", note.c_str());
    std::fflush(stdout);
    append_log(c.log, "==== the game's sync: " +
                          std::string(result == LEVEL_SYNC_DONE     ? "done"
                                      : result == LEVEL_SYNC_TAKE   ? "done, the level registry's changes and text banks are taken in the game"
                                      : result == LEVEL_SYNC_RESTART ? "done, restart needed"
                                                                    : "not synced") +
                          (note.empty() ? "" : ": " + note) + "\n");
    std::lock_guard<std::mutex> l(g_lock);
    g_take = result == LEVEL_SYNC_TAKE ? std::move(take) : std::vector<Take>();
    g_texts = result == LEVEL_SYNC_TAKE ? std::move(texts) : std::vector<Text>();
    if (net_changed) g_net_stale[game_index(g_game)] = true;
    g_note = note;
    g_result = result;
    g_update_due = result == LEVEL_SYNC_KEPT && p.finished && p.status == "later";
    g_running = false;
}

// LEVEL_SYNC_TAKE, on the game's thread that polls: the registry changes into the game's level table (the updater runs
// game code, so outside the lock), then DONE, or RESTART when it could not take them all. Called with `l` held.
int take_registry(std::unique_lock<std::mutex> &l) {
    const int game = g_game;
    const RegistryUpdater fn = g_updater[game_index(game)];
    std::vector<Take> take = std::move(g_take);
    g_take.clear();
    std::vector<Text> texts = std::move(g_texts);
    g_texts.clear();
    const TextReloader text_fn = g_text_reloader[game_index(game)];
    g_taking = true;
    l.unlock();
    bool ok = take.empty() || fn != nullptr;
    std::string why = ok ? "" : "no level table updater";
    size_t changed = 0, added = 0;
    std::vector<size_t> done;
    for (size_t i = 0; ok && i < take.size(); ++i) {
        ok = fn(game, take[i].change, why);
        if (!ok) break;
        changed += take[i].change.changed.size();
        added += take[i].change.added.size();
        done.push_back(i);
    }
    const Config &c = config(game);
    size_t banks = 0;
    for (size_t i = 0; ok && i < texts.size(); ++i) {
        ok = text_fn != nullptr;
        if (!ok) why = "no text bank reloader";
        else if (!(ok = text_fn(game, texts[i].rel, texts[i].size, why))) why = texts[i].rel + ": " + why;
        else ++banks;
    }
    if (ok) {
        std::printf("Runtime: level sync: the game's level table took %zu changed and %zu new level entries, %zu text banks "
                    "loaded again: going on\n",
                    changed, added, banks);
        append_log(c.log, "==== the game's level table took " + std::to_string(changed) + " changed and " + std::to_string(added) +
                              " new level entries, " + std::to_string(banks) + " text banks loaded again: no restart needed\n");
    } else {
        std::printf("Runtime: level sync: the running game could not take the sync's changes (%s): restart needed\n", why.c_str());
        append_log(c.log, "==== the running game could not take the sync's changes (" + why + "): restart needed: " + RESTART_NOTE + "\n");
    }
    std::fflush(stdout);
    l.lock();
    for (size_t i : done) {
        Registry &reg = g_registry[take[i].key];
        reg.text = std::move(take[i].text);
        for (const LevelEntry &e : take[i].change.changed) reg.gone.erase(e.name);   // in the registry again
    }
    g_taking = false;
    if (ok) {
        g_result = LEVEL_SYNC_DONE;
        g_note.clear();
    } else {
        g_restart[game_index(game)] = true;
        g_result = LEVEL_SYNC_RESTART;
        g_note = RESTART_NOTE;
    }
    return g_result;
}

void copy_note(const std::string &note, char *out, uint32_t cap) {
    if (!out || !cap) return;
    const size_t n = std::min<size_t>(note.size(), cap - 1);
    std::memcpy(out, note.data(), n);
    out[n] = 0;
}

}  // namespace

extern "C" int runtime_level_sync_game(int game, int op, uint32_t *step, char *note, uint32_t cap) {
    if (note && cap) note[0] = 0;
    game = game == 2 ? 2 : 3;
    std::unique_lock<std::mutex> l(g_lock);
    if (op == 2) {   // the caller loads the net script module again (switch UNCHARTED_U3_NET_RELOAD=0: not taken)
        static const bool off = env_utf8("UNCHARTED_U3_NET_RELOAD") == "0";
        if (!off) g_net_reloads[game_index(game)] = true;
        return config(game).argv.empty() ? LEVEL_SYNC_NONE : LEVEL_SYNC_AVAILABLE;
    }
    if (op == 3) {   // the caller has loaded the net script module again
        g_net_stale[game_index(game)] = false;
        return LEVEL_SYNC_DONE;
    }
    if (op == 4) return g_net_stale[game_index(game)] ? LEVEL_SYNC_RELOAD : LEVEL_SYNC_DONE;
    if (op == 5)   // the last finished sync of this game was kept because the import is not current
        return g_started && g_game == game && !g_running && !g_taking && g_update_due ? LEVEL_SYNC_UPDATE_DUE
                                                                                         : LEVEL_SYNC_DONE;
    if (op == 0) {
        if (g_running || g_taking) return g_game == game ? LEVEL_SYNC_RUNNING : LEVEL_SYNC_NONE;
        if (config(game).argv.empty()) return LEVEL_SYNC_NONE;
        g_game = game;
        g_running = g_started = true;
        g_result = LEVEL_SYNC_RUNNING;
        g_progress = Progress();
        g_note.clear();
        g_update_due = false;
        g_take.clear();   // a change not taken yet is found again by content after this sync
        try {
            std::thread(work).detach();
        } catch (...) {
            g_running = false;
            g_result = LEVEL_SYNC_KEPT;
            g_note = "The level data sync could not start.";
            return LEVEL_SYNC_NONE;
        }
        if (step) *step = 0;
        return LEVEL_SYNC_RUNNING;
    }
    if (!g_started || g_game != game) return LEVEL_SYNC_NONE;
    if (step) *step = g_progress.step;
    if (g_running || g_taking) return LEVEL_SYNC_RUNNING;
    if (g_result == LEVEL_SYNC_TAKE) take_registry(l);   // this poll is the game's own thread: the table is updated now
    copy_note(g_note, note, cap);
    return g_result;
}

extern "C" int runtime_level_sync(int op, uint32_t *step, char *note, uint32_t cap) {
    return runtime_level_sync_game(3, op, step, note, cap);
}

namespace level_sync {
void set_registry_updater(int game, RegistryUpdater fn, const std::string &why_none) {
    std::lock_guard<std::mutex> l(g_lock);
    g_updater[game_index(game == 2 ? 2 : 3)] = fn;
    g_updater_none[game_index(game == 2 ? 2 : 3)] = fn ? std::string() : why_none;
}
void set_text_reloader(int game, TextReloader fn, const std::string &why_none) {
    std::lock_guard<std::mutex> l(g_lock);
    g_text_reloader[game_index(game == 2 ? 2 : 3)] = fn;
    g_text_none[game_index(game == 2 ? 2 : 3)] = fn ? std::string() : why_none;
}
void set_module_sizes_follow(int game, bool follow) {
    std::lock_guard<std::mutex> l(g_lock);
    g_modules_follow[game_index(game == 2 ? 2 : 3)] = follow;
}
void set_game_data_dir(const std::string &dir) {
    std::lock_guard<std::mutex> l(g_lock);
    g_data_dir = dir;
}
}  // namespace level_sync

extern "C" void runtime_level_sync_opened(const char *host_path) {
    if (!host_path) return;
    std::string k = path_key(host_path);
    for (int game : {3, 2}) {
        const Config &c = config(game);
        if (c.argv.empty() || c.dir.empty()) continue;
        if (k.size() <= c.dir.size() || k.compare(0, c.dir.size(), c.dir) != 0 || k[c.dir.size()] != '/') continue;
        std::lock_guard<std::mutex> l(g_lock);
        g_opened.insert(std::move(k));
        return;
    }
}
