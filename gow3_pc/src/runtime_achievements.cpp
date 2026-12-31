// Recomp Achievements: RecompLauncher's achievements, fed from the games' own trophies.
//
// RecompLauncher starts the release with RL_SESSION set to a channel for that one start (a named pipe on Windows, a
// Unix socket on Linux and macOS); our launcher passes it on to the game. When it is set, the runtime connects once,
// says hello, waits briefly for the launcher's "quiet" (the launcher then shows the toast instead of our popup), and
// reports every trophy as a message, one JSON object per line (format 1 of the channel). Trophies already
// earned go first, marked "earlier"; each one earned afterwards follows as it happens.
//
// A trophy's achievement id is the game's list number times 100 plus the trophy id: Uncharted 1 is 101-153, Uncharted 2
// 201-252, Uncharted 3 301-358, The Last of Us Remastered (whose own list is number 0) 401-449. The platinum
// (trophy 0) is never sent: finishing the list counts as Mastered.
//
// The message follows the list the hub has: the Collection's list is hosted there as the game's own trophies ("native", by
// id); The Last of Us' list ships in recomplauncher.json, and such a list is unlocked by event names ("tlou_401").
//
// Without RL_SESSION nothing happens; a channel that fails or closes is dropped, and the game goes on as before.
#include "runtime.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {

// ---- the channel: one small platform layer ----------------------------------------------------------------------

#ifdef _WIN32
using Channel = HANDLE;
const Channel no_channel = INVALID_HANDLE_VALUE;

Channel channel_open(const std::string &name) {
    for (int attempt = 0; attempt < 10; ++attempt) {
        HANDLE h = CreateFileA(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) return h;
        if (GetLastError() != ERROR_PIPE_BUSY) return no_channel;
        WaitNamedPipeA(name.c_str(), 1000);   // the launcher keeps a spare instance ready
    }
    return no_channel;
}
bool channel_write(Channel c, const std::string &data) {
    DWORD done = 0;
    return WriteFile(c, data.data(), (DWORD)data.size(), &done, nullptr) && done == data.size();
}
// What has arrived, without waiting (a pending read would hold back the writes on a synchronous pipe).
bool channel_read_ready(Channel c, std::string &into) {
    DWORD avail = 0;
    if (!PeekNamedPipe(c, nullptr, 0, nullptr, &avail, nullptr)) return false;
    if (avail) {
        std::vector<char> buf(avail);
        DWORD got = 0;
        if (!ReadFile(c, buf.data(), avail, &got, nullptr)) return false;
        into.append(buf.data(), got);
    }
    return true;
}
void channel_close(Channel c) { CloseHandle(c); }
#else
using Channel = int;
const Channel no_channel = -1;

Channel channel_open(const std::string &name) {
    sockaddr_un addr{};
    if (name.size() >= sizeof(addr.sun_path)) return no_channel;
    const int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return no_channel;
#ifdef SO_NOSIGPIPE   // macOS: a closed launcher must not end the game with SIGPIPE
    const int one = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, name.c_str(), name.size() + 1);
    if (connect(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
        close(s);
        return no_channel;
    }
    return s;
}
bool channel_write(Channel c, const std::string &data) {
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    size_t at = 0;
    while (at < data.size()) {
        const ssize_t n = send(c, data.data() + at, data.size() - at, flags);
        if (n <= 0) return false;
        at += (size_t)n;
    }
    return true;
}
bool channel_read_ready(Channel c, std::string &into) {
    pollfd p{c, POLLIN, 0};
    if (poll(&p, 1, 0) <= 0) return true;
    char buf[1024];
    const ssize_t n = recv(c, buf, sizeof(buf), 0);
    if (n <= 0) return false;   // the launcher closed it
    into.append(buf, (size_t)n);
    return true;
}
void channel_close(Channel c) { close(c); }
#endif

// ---- the session ------------------------------------------------------------------------------------------------

std::mutex lock;
bool started = false;               // the connection was tried (once per run)
bool connected = false;             // hello sent; trophies go out as they come
bool ended = false;                 // no channel, or it closed: nothing more is sent this run
bool quiet = false;                 // the launcher shows the toast: no popup of our own
Channel channel = no_channel;
std::vector<int> waiting;           // trophies earned before the connection was ready (achievement ids)

constexpr int LAST = 4;   // The Last of Us Remastered: its list 0

int achievement_id(int list, int id) { return list * 100 + id; }

std::string trophy_line(int achievement, bool earlier) {
    char text[96];
    const char *had = earlier ? ",\"earlier\":true" : "";
    if (achievement > LAST * 100)
        std::snprintf(text, sizeof(text), "{\"t\":\"event\",\"name\":\"tlou_%d\",\"frame\":0%s}\n", achievement, had);
    else
        std::snprintf(text, sizeof(text), "{\"t\":\"native\",\"id\":%d%s}\n", achievement, had);
    return text;
}

// The trophies saved in earlier runs (<user>/trophy/trophyNN.txt, an "id time" line each), as achievement ids.
std::set<int> saved_trophies() {
    std::set<int> out;
    for (int list = 1; list <= LAST; ++list) {
        char path[700];
        std::snprintf(path, sizeof(path), "%s/trophy/trophy%02d.txt", runtime_file_user_dir(), list == LAST ? 0 : list);
        FILE *f = std::fopen(path, "r");
        if (!f) continue;
        int id;
        long long when;
        while (std::fscanf(f, "%d %lld", &id, &when) == 2)
            if (id > 0 && id < 100) out.insert(achievement_id(list, id));
        std::fclose(f);
    }
    return out;
}

void drop_channel() {   // lock held
    if (channel != no_channel) channel_close(channel);
    channel = no_channel;
    connected = false;
    ended = true;
    waiting.clear();
}

void connect_session(std::string name) {
    const Channel c = channel_open(name);
    if (c == no_channel) {
        std::printf("Runtime: Recomp Achievements: no channel at %s\n", name.c_str());
        std::fflush(stdout);
        std::lock_guard<std::mutex> guard(lock);
        drop_channel();
        return;
    }
    if (!channel_write(c, "{\"t\":\"hello\",\"sdk\":\"ucmr-1\",\"console\":\"ps3\",\"memory\":false}\n")) {
        std::lock_guard<std::mutex> guard(lock);
        channel = c;
        drop_channel();
        return;
    }
    // The launcher answers hello with "quiet" right away; give it up to two seconds.
    std::string got;
    bool open = true, heard = false;
    for (int i = 0; i < 40 && open && !heard; ++i) {
        open = channel_read_ready(c, got);
        heard = got.find("\"quiet\"") != std::string::npos;
        if (!heard) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    std::lock_guard<std::mutex> guard(lock);
    channel = c;
    quiet = heard;
    if (!open) {
        drop_channel();
        return;
    }
    // Earlier trophies first (all but the ones still waiting to be sent as new), then the new ones.
    std::string lines;
    const std::set<int> fresh(waiting.begin(), waiting.end());
    for (int a : saved_trophies())
        if (!fresh.count(a)) lines += trophy_line(a, true);
    for (int a : waiting) lines += trophy_line(a, false);
    waiting.clear();
    if (!channel_write(channel, lines)) {
        drop_channel();
        return;
    }
    connected = true;
    std::printf("Runtime: Recomp Achievements: connected%s\n", quiet ? " (the launcher shows the trophies)" : "");
    std::fflush(stdout);
}

}  // namespace

extern "C" {

void runtime_achievements_start(void) {
    std::lock_guard<std::mutex> guard(lock);
    if (started) return;
    started = true;
    const char *name = std::getenv("RL_SESSION");
    if (!name || !*name) return;
    std::thread(connect_session, std::string(name)).detach();
}

void runtime_achievements_trophy(int list, int id) {
    if (list == 0 && runtime_is_tlou()) list = LAST;
    if (list < 1 || list > LAST || id <= 0 || id >= 100) return;   // the platinum is not an achievement
    const int achievement = achievement_id(list, id);
    std::lock_guard<std::mutex> guard(lock);
    if (connected) {
        if (!channel_write(channel, trophy_line(achievement, false))) drop_channel();
    } else if (started && !ended && std::getenv("RL_SESSION")) {
        waiting.push_back(achievement);
    }
}

int runtime_achievements_quiet(void) {
    std::lock_guard<std::mutex> guard(lock);
    return connected && quiet;
}

}  // extern "C"
