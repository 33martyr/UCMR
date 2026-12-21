// Discord "Playing" card (runtime_discord.h).
//
// Discord's desktop app listens on a local socket (Windows: the named pipe \\.\pipe\discord-ipc-N; Linux and macOS: a
// Unix socket discord-ipc-N in the runtime or temporary folder, N = 0..9). A program sends frames of {u32 opcode,
// u32 length, both little-endian} followed by that many bytes of JSON: first a handshake (opcode 0) naming its
// Discord application, then commands (opcode 1) such as SET_ACTIVITY; Discord answers each one, and may send a ping
// (opcode 3, answered with a pong, opcode 4) or close (opcode 2). The card disappears when the socket closes, so a
// game that ends (or switches to another game of the Collection) takes its card with it.
//
// The card's title is the name of the Discord application, so every game has its own application. Everything runs
// on one thread of its own and never waits for the game; without Discord it tries again every 20 seconds.
#include "runtime_discord.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace discord_presence {
namespace {

// The Discord applications (discord.com/developers/applications), one per game: the application's name is the title
// the card shows. The card also names the game itself (the activity's name), in the words of the launcher's game
// window title.
constexpr const char *kAppU1 = "1584604615788462303";   // Uncharted: Drake's Fortune Remastered
constexpr const char *kAppU2 = "1584604747384627422";   // Uncharted 2: Among Thieves Remastered
constexpr const char *kAppU3 = "1584604826468221021";   // Uncharted 3: Drake's Deception Remastered

constexpr const char *kLogo = "https://raw.githubusercontent.com/UC-Resurrected/UCMR/main/launcher-qt/assets/icon.png";
constexpr const char *kDiscordServer = "https://discord.com/invite/T545xWcpSw";
constexpr const char *kDownload = "https://github.com/UC-Resurrected/UCMR/releases/latest/";

enum : uint32_t { kHandshake = 0, kFrame = 1, kClose = 2, kPing = 3, kPong = 4 };

struct Status {
    Place place = Place::Campaign;
    std::string game_type, map;   // in a match, "" unknown
};
std::mutex g_lock;          // g_status, g_chapter
Status g_status;
std::string g_chapter;      // the campaign chapter of the last campaign save written or opened, "" none yet
std::atomic<void (*)()> g_sampler{nullptr};
std::atomic<bool> g_started{false};

void note(const char *text) {
    std::printf("Discord: %s\n", text);
    std::fflush(stdout);
}

// ---- the local socket: the only part that differs between the systems

class Socket {
public:
    ~Socket() { close(); }
    bool open() {
        close();
#ifdef _WIN32
        for (int i = 0; i < 10; ++i) {
            char name[32];
            std::snprintf(name, sizeof name, "\\\\.\\pipe\\discord-ipc-%d", i);
            h_ = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h_ != INVALID_HANDLE_VALUE) return true;
        }
        return false;
#else
        // where Discord puts it: the first of these folders that is set, and in it the Flatpak and Snap Discord's own
        // folders as well
        const char *bases[] = {std::getenv("XDG_RUNTIME_DIR"), std::getenv("TMPDIR"), std::getenv("TMP"),
                               std::getenv("TEMP"), "/tmp"};
        const char *subs[] = {"", "app/com.discordapp.Discord/", "snap.discord/"};
        for (const char *base : bases) {
            if (!base || !*base) continue;
            for (const char *sub : subs)
                for (int i = 0; i < 10; ++i) {
                    std::string path = std::string(base);
                    if (path.back() != '/') path += '/';
                    path += std::string(sub) + "discord-ipc-" + std::to_string(i);
                    sockaddr_un a{};
                    if (path.size() >= sizeof a.sun_path) continue;
                    a.sun_family = AF_UNIX;
                    std::memcpy(a.sun_path, path.c_str(), path.size() + 1);
                    fd_ = socket(AF_UNIX, SOCK_STREAM, 0);
                    if (fd_ < 0) return false;
#ifdef SO_NOSIGPIPE
                    const int one = 1;   // macOS: a closed socket gives an error, not SIGPIPE
                    setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
                    if (connect(fd_, reinterpret_cast<const sockaddr *>(&a), sizeof a) == 0) return true;
                    ::close(fd_);
                    fd_ = -1;
                }
        }
        return false;
#endif
    }
    void close() {
#ifdef _WIN32
        if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        h_ = INVALID_HANDLE_VALUE;
#else
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
#endif
    }
    bool is_open() const {
#ifdef _WIN32
        return h_ != INVALID_HANDLE_VALUE;
#else
        return fd_ >= 0;
#endif
    }
    // Discord has closed its end (quit or restarted)
    bool closed() {
#ifdef _WIN32
        DWORD avail = 0;
        return !PeekNamedPipe(h_, nullptr, 0, nullptr, &avail, nullptr);
#else
        pollfd f{fd_, POLLIN, 0};
        if (poll(&f, 1, 0) <= 0) return false;
        if (f.revents & (POLLHUP | POLLERR | POLLNVAL)) return true;
        char c;
        return recv(fd_, &c, 1, MSG_PEEK) == 0;
#endif
    }
    bool write(const void *data, size_t size) {
        const char *p = static_cast<const char *>(data);
        while (size) {
#ifdef _WIN32
            DWORD n = 0;
            if (!WriteFile(h_, p, DWORD(size), &n, nullptr) || !n) return false;
#else
#ifdef MSG_NOSIGNAL
            const ssize_t n = send(fd_, p, size, MSG_NOSIGNAL);   // Linux: no SIGPIPE when Discord has gone
#else
            const ssize_t n = send(fd_, p, size, 0);
#endif
            if (n <= 0) return false;
#endif
            p += n;
            size -= size_t(n);
        }
        return true;
    }
    // reads exactly `size` bytes, waiting at most `wait_ms` for the first part and 2 s for each further one; false on a
    // timeout or a closed socket
    bool read(void *data, size_t size, int wait_ms) {
        char *p = static_cast<char *>(data);
        for (bool first = true; size; first = false) {
            if (!first) wait_ms = 2000;
#ifdef _WIN32
            DWORD avail = 0;
            for (int waited = 0;; waited += 10) {
                if (!PeekNamedPipe(h_, nullptr, 0, nullptr, &avail, nullptr)) return false;
                if (avail) break;
                if (waited >= wait_ms) return false;
                Sleep(10);
            }
            DWORD n = 0;
            if (!ReadFile(h_, p, DWORD(size < avail ? size : avail), &n, nullptr) || !n) return false;
#else
            pollfd f{fd_, POLLIN, 0};
            if (poll(&f, 1, wait_ms) <= 0) return false;
            const ssize_t n = recv(fd_, p, size, 0);
            if (n <= 0) return false;
#endif
            p += n;
            size -= size_t(n);
        }
        return true;
    }

private:
#ifdef _WIN32
    HANDLE h_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};

// ---- frames

bool send_frame(Socket &s, uint32_t op, const std::string &json) {
    unsigned char head[8];
    const uint32_t len = uint32_t(json.size());
    for (int i = 0; i < 4; ++i) {
        head[i] = uint8_t(op >> (8 * i));
        head[4 + i] = uint8_t(len >> (8 * i));
    }
    return s.write(head, sizeof head) && s.write(json.data(), json.size());
}

bool read_frame(Socket &s, uint32_t &op, std::string &json, int wait_ms) {
    unsigned char head[8];
    if (!s.read(head, sizeof head, wait_ms)) return false;
    op = 0;
    uint32_t len = 0;
    for (int i = 0; i < 4; ++i) {
        op |= uint32_t(head[i]) << (8 * i);
        len |= uint32_t(head[4 + i]) << (8 * i);
    }
    if (len > (1u << 20)) return false;
    json.assign(len, '\0');
    return !len || s.read(json.data(), len, 2000);
}

// the next answer that is not a ping (pings are answered); false when none comes or Discord closes
bool answer(Socket &s, std::string &json, int wait_ms) {
    for (;;) {
        uint32_t op = 0;
        if (!read_frame(s, op, json, wait_ms)) return false;
        if (op == kPing) {
            if (!send_frame(s, kPong, json)) return false;
            continue;
        }
        if (op == kClose) {
            std::printf("Discord: closed by Discord: %.200s\n", json.c_str());
            std::fflush(stdout);
            return false;
        }
        return op == kFrame;
    }
}

// ---- the card

struct Game {
    const char *app, *title;
};
Game game() {
    const char *g = std::getenv("UNCHARTED_GAME");
    const std::string key = g ? g : "";
    if (key == "u1") return {kAppU1, "Uncharted: Drake's Fortune Remastered"};
    if (key == "u2") return {kAppU2, "Uncharted 2: Among Thieves Remastered"};
    if (key == "u3") return {kAppU3, "Uncharted 3: Drake's Deception Remastered"};
    return {"", ""};
}

// What the card says: Discord's two lines under the title ("details" and "state").
struct Lines {
    std::string details, state;
    bool operator!=(const Lines &o) const { return details != o.details || state != o.state; }
};

Lines lines_now() {
    std::lock_guard<std::mutex> l(g_lock);
    const Status &s = g_status;
    if (s.place == Place::Campaign) return {"Singleplayer", g_chapter};
    const bool custom = s.place == Place::Custom || s.place == Place::CustomMatch;
    switch (s.place) {
    case Place::Lobby: return {"Multiplayer", "In the lobby"};
    case Place::Matchmaking: return {"Multiplayer", "Matchmaking"};
    case Place::Custom: return {"Multiplayer", "Custom game lobby"};
    default: break;
    }
    // in a match: "Multiplayer: <game type>", "<map> (Matchmaking)"; what is unknown is left out
    const std::string kind = custom ? "Custom game" : "Matchmaking";
    return {s.game_type.empty() ? "Multiplayer" : "Multiplayer: " + s.game_type,
            s.map.empty() ? kind + ": in a match" : s.map + " (" + kind + ")"};
}

// a JSON string of the text: quotes, backslashes and control characters escaped, a byte that is not part of valid
// UTF-8 replaced by '?', cut to Discord's 128 characters
std::string json_text(const std::string &t) {
    std::string out = "\"";
    size_t chars = 0;
    for (size_t i = 0; i < t.size() && chars < 128; ++chars) {
        const unsigned char c = (unsigned char)t[i];
        const size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        bool ok = n && i + n <= t.size();
        for (size_t k = 1; ok && k < n; ++k) ok = ((unsigned char)t[i + k] >> 6) == 2;
        if (!ok) {
            out += '?';
            ++i;
            continue;
        }
        if (c == '"' || c == '\\') out += '\\', out += char(c);
        else if (c < 0x20) out += ' ';
        else out.append(t, i, n);
        i += n;
    }
    return out + "\"";
}

long long process_id() {
#ifdef _WIN32
    return (long long)GetCurrentProcessId();
#else
    return (long long)getpid();
#endif
}

std::string activity(const Lines &lines, long long started, unsigned nonce) {
    std::string a = "{\"type\":0,\"name\":" + json_text(game().title) + ",\"details\":" + json_text(lines.details);
    if (lines.state.size() >= 2) a += ",\"state\":" + json_text(lines.state);   // Discord takes 2 characters or more
    a += ",\"timestamps\":{\"start\":" + std::to_string(started) + "}";
    a += std::string(",\"assets\":{\"large_image\":\"") + kLogo + "\",\"large_text\":\"UCMR\"}";
    a += std::string(",\"buttons\":[{\"label\":\"Join Discord Server\",\"url\":\"") + kDiscordServer +
         "\"},{\"label\":\"Download\",\"url\":\"" + kDownload + "\"}]}";
    return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(process_id()) + ",\"activity\":" + a +
           "},\"nonce\":\"" + std::to_string(nonce) + "\"}";
}

void run(const std::string app) {
    using clock = std::chrono::steady_clock;
    const long long started = (long long)std::time(nullptr);
    Socket s;
    Lines shown;
    bool sent = false;
    unsigned nonce = 0;
    bool told_missing = false;
    clock::time_point next_try = clock::now();
    for (;; std::this_thread::sleep_for(std::chrono::seconds(2))) {
        const Lines now = lines_now();
        std::string json;
        if (s.is_open() && s.closed()) {
            note("the connection ended");
            s.close();
        }
        if (!s.is_open()) {
            if (clock::now() < next_try) continue;
            next_try = clock::now() + std::chrono::seconds(20);
            if (!s.open()) {
                if (!told_missing) note("the Discord app is not running: no Playing card (tried again every 20 s)");
                told_missing = true;
                continue;
            }
            if (!send_frame(s, kHandshake, "{\"v\":1,\"client_id\":\"" + app + "\"}") || !answer(s, json, 5000)) {
                note("Discord did not take the connection");
                s.close();
                next_try = clock::now() + std::chrono::seconds(60);
                continue;
            }
            note("connected");
            told_missing = false;
            sent = false;
        }
        if (!sent || now != shown) {
            if (!send_frame(s, kFrame, activity(now, started, ++nonce)) || !answer(s, json, 5000)) {
                note("the connection ended");
                s.close();
                continue;
            }
            if (json.find("\"evt\":\"ERROR\"") != std::string::npos)
                std::printf("Discord: the card was refused: %.300s\n", json.c_str());
            else
                std::printf("Discord: Playing card: %s%s%s\n", now.details.c_str(), now.state.empty() ? "" : ", ",
                            now.state.c_str());
            std::fflush(stdout);
            shown = now;
            sent = true;
        }
        // what Discord sends on its own (pings); a closed socket is found here as well
        uint32_t op = 0;
        while (read_frame(s, op, json, 0)) {
            if (op == kPing && send_frame(s, kPong, json)) continue;
            if (op == kClose || op == kPing) {
                note("the connection ended");
                s.close();
                break;
            }
        }
    }
}

}  // namespace

void start() {
    if (g_started.exchange(true)) return;
    const std::string app = game().app;
    if (app.empty()) return;   // no Discord application for this game
    std::thread(run, app).detach();
}

void set(Place place, const std::string &game_type, const std::string &map) {
    std::lock_guard<std::mutex> l(g_lock);
    g_status.place = place;
    g_status.game_type = game_type;
    g_status.map = map;
}

void set_chapter_from_save(const char *subtitle) {
    // "<progress> - <chapter>": a campaign save; a profile save's subtitle has no " - "
    const std::string t = subtitle ? subtitle : "";
    const size_t dash = t.rfind(" - ");
    if (dash == std::string::npos || dash + 3 >= t.size()) return;
    std::lock_guard<std::mutex> l(g_lock);
    g_chapter = t.substr(dash + 3);
}

void set_sampler(void (*sampler)()) { g_sampler.store(sampler); }

void game_tick() {
    void (*sampler)() = g_sampler.load();
    if (!sampler || !g_started.load()) return;
    static std::chrono::steady_clock::time_point next;
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return;
    next = now + std::chrono::seconds(1);
    sampler();
}

}  // namespace discord_presence
