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

int outcome(const Progress &p, int exit_code, const std::function<bool(const std::string &)> &opened, std::string &note) {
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
    for (const std::string &f : p.changed)
        if (opened(f)) {
            note = RESTART_NOTE;
            return LEVEL_SYNC_RESTART;
        }
    note.clear();
    return LEVEL_SYNC_DONE;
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

std::mutex g_lock;
bool g_running = false, g_started = false;
int g_game = 3;   // the game of the sync started last (one at a time)
bool g_restart[2] = {};   // Uncharted 2, 3: a sync of this run needed a restart
int g_result = LEVEL_SYNC_NONE;
Progress g_progress;
std::string g_note;
std::set<std::string> g_opened;   // path keys of the files below an import's folder the game opened

void work() {
    const Config &c = config(g_game);   // set before the thread started, not changed while it runs
    std::string stamp;
    {
        char b[40];
        const std::time_t t = std::time(nullptr);
        std::strftime(b, sizeof b, "%Y-%m-%d %H:%M:%S", std::localtime(&t));
        stamp = b;
    }
    append_log(c.log, "\n==== " + stamp + " " + c.title + ": server data sync (the game runs the converter)\n");
    std::printf("Runtime: level sync: the server's data is checked and converted\n");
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
    std::string note;
    int result = outcome(p, code, [&](const std::string &rel) {
        std::lock_guard<std::mutex> l(g_lock);
        return g_opened.count(path_key(c.dir + "/" + rel)) != 0;
    }, note);
    {   // what the game read before a sync that needs a restart stays loaded: every later sync of this run says so too
        std::lock_guard<std::mutex> l(g_lock);
        bool &stale = g_restart[g_game == 2 ? 0 : 1];
        if (result == LEVEL_SYNC_RESTART) {
            stale = true;
        } else if (stale) {
            result = LEVEL_SYNC_RESTART;
            note = RESTART_NOTE;
        }
    }
    std::printf("Runtime: level sync: %s (converter exit %d, %zu files changed)%s%s\n",
                result == LEVEL_SYNC_DONE ? "in place" : result == LEVEL_SYNC_RESTART ? "in place, restart needed" : "kept the files the game has",
                code, p.changed.size(), note.empty() ? "" : ": ", note.c_str());
    std::fflush(stdout);
    append_log(c.log, "==== the game's sync: " + std::string(result == LEVEL_SYNC_DONE ? "done" : result == LEVEL_SYNC_RESTART ? "done, restart needed" : "not synced") +
                          (note.empty() ? "" : ": " + note) + "\n");
    std::lock_guard<std::mutex> l(g_lock);
    g_note = note;
    g_result = result;
    g_running = false;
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
    std::lock_guard<std::mutex> l(g_lock);
    if (op == 0) {
        if (g_running) return g_game == game ? LEVEL_SYNC_RUNNING : LEVEL_SYNC_NONE;
        if (config(game).argv.empty()) return LEVEL_SYNC_NONE;
        g_game = game;
        g_running = g_started = true;
        g_result = LEVEL_SYNC_RUNNING;
        g_progress = Progress();
        g_note.clear();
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
    if (g_running) return LEVEL_SYNC_RUNNING;
    copy_note(g_note, note, cap);
    return g_result;
}

extern "C" int runtime_level_sync(int op, uint32_t *step, char *note, uint32_t cap) {
    return runtime_level_sync_game(3, op, step, note, cap);
}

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
