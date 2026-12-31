/* The Last of Us Remastered online: the system calls its network code makes (sockets, web requests, sign-in, links to
 * players). Its servers are answered inside this process, so nothing goes to an address the game names: the small services
 * and the profile here, matchmaking and players in runtime_tlou_rooms.cpp. Without a sign-in to RPCN in the launcher none
 * of this is used and the game stays offline (runtime_services.cpp, runtime_tlou.cpp). */
#include "runtime.h"
#include "tlou/net_frame.h"
#include "tlou/online.h"
#include "tlou/psarc.h"
#include "u2mp/online_link.h"
#include <miniz.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <regex>
#include <string_view>
#include <thread>
#include <vector>

using namespace tlou;
namespace {
namespace fs = std::filesystem;
using Lock = std::unique_lock<std::mutex>;

constexpr int32_t code(uint32_t value) { return static_cast<int32_t>(value); }
ABI int32_t ok() { return 0; }
ABI int32_t next_id() { static std::atomic<int32_t> last{0x100}; return ++last; }

/* ---- sockets ---- */
enum Errno : int32_t {
    kBadDescriptor = 9, kFault = 14, kInvalid = 22, kWouldBlock = 35, kNoBroadcast = 49, kNotConnected = 57, kRefused = 61
};
thread_local int32_t net_error;
ABI int32_t *net_error_at() { return &net_error; }
int32_t failed(Errno error) {
    net_error = error;
    *runtime_errno() = error;
    return -1;
}

/* The game asks for a server by name and gets one address: this process. */
constexpr uint32_t kOwnAddress = 10u << 24 | 77u << 16 | 1, kServerAddress = 10u << 24 | 78u << 16 | 1;
constexpr int32_t kFirstSocket = 0x5000, kSockets = 0x400;
enum SocketType : int32_t { kStream = 1, kDatagram = 2, kPlayers = 6 /* datagrams between players */ };

struct Address { /* a PS4 socket address */
    uint8_t size, family;
    uint16_t port;    /* these three in network order */
    uint32_t address;
    uint16_t virtual_port;
    uint8_t zero[6];
};
static_assert(sizeof(Address) == 16);
Address make_address(uint32_t address, uint16_t port, uint16_t virtual_port) {
    return {16, 2, __builtin_bswap16(port), __builtin_bswap32(address), __builtin_bswap16(virtual_port), {}};
}

/* The small services: the game greets with a name, then sealed frames go both ways. */
struct Service {
    std::string name;
    uint32_t from_game = 0, to_game = 0; /* the number of the next frame each way */
};
enum class Kind { kNew, kService, kSessions };
struct Socket {
    int32_t type = kStream;
    bool connected = false, waits = true, reading = true;
    int64_t wait_us = 0; /* 0: for ever */
    uint16_t port = 0;
    Kind kind = Kind::kNew;
    Connection connection;
    Service service;
};
std::map<int32_t, std::shared_ptr<Socket>> sockets;
std::shared_ptr<Socket> socket_at(int32_t id) {
    const auto found = sockets.find(id);
    return found == sockets.end() ? nullptr : found->second;
}

/* The frames' key is in the game's own data; the first frame shows which 16 bytes it is. */
const unsigned char *game_image;
uint64_t game_image_size;
const uint8_t *frame_key;
const uint8_t *find_key(std::string_view frame, uint32_t counter) {
    for (uint64_t at = 0; at + 16 <= game_image_size; at += 16) {
        const unsigned char *key = game_image + at;
        if (std::count(key, key + 16, key[0]) != 16 && NetFrame::open(frame, counter, key)) return key;
    }
    online_log("services: the key was not found");
    return nullptr;
}

void answer_service(Socket &socket, const std::string &request) {
    Service &service = socket.service;
    const auto answer = [&](std::string_view text) { socket.connection.to_game += NetFrame::seal(text, service.to_game++, frame_key); };
    if (service.name == "ticket-server") {
        online_log("sign-in service: accepted");
        answer("ok");
    } else {
        const size_t text = request.find_first_of("abcdefghijklmnopqrstuvwxyz"); /* the command's name */
        const std::string command = text == request.npos ? "" : request.substr(text, request.find_first_of(" \n\0", text) - text);
        online_log("%s: %s", service.name.c_str(), command.c_str());
        answer(service.name == "report-server" ? "-" : "-\n"); /* not banned; no such list */
        if (service.name != "report-server") socket.connection.ended = true;
    }
}
void service_input(Socket &socket) {
    constexpr size_t kHelloSize = 0x58, kNameAt = 0x18;
    constexpr uint32_t kOurNumber = 0x55434d52;
    std::string &in = socket.connection.from_game;
    Service &service = socket.service;
    if (service.name.empty()) {
        if (in.size() < kHelloSize) return;
        in[kHelloSize - 1] = 0;
        service.name = in.c_str() + kNameAt;
        if (service.name.empty()) service.name = "?";
        service.to_game = be(reinterpret_cast<const uint8_t *>(in.data()) + 4, 4);
        service.from_game = kOurNumber;
        in.erase(0, kHelloSize);
        uint8_t hello[8] = {0x22};
        put_be(hello + 4, kOurNumber, 4);
        socket.connection.to_game.append(reinterpret_cast<const char *>(hello), sizeof hello);
    }
    while (in.size() >= NetFrame::kHeader) {
        const size_t size = NetFrame::length(reinterpret_cast<const uint8_t *>(in.data()));
        if (size && in.size() < size) return;
        const std::string frame = in.substr(0, size);
        if (size && !frame_key) frame_key = find_key(frame, service.from_game);
        const auto request = size && frame_key ? NetFrame::open(frame, service.from_game++, frame_key) : std::nullopt;
        if (!request) {
            online_log("%s: a frame that does not open", service.name.c_str());
            socket.connection.ended = true;
            in.clear();
            return;
        }
        in.erase(0, size);
        answer_service(socket, *request);
    }
}
void stream_input(Socket &socket) {
    const std::string &in = socket.connection.from_game;
    if (socket.kind == Kind::kNew) {
        if (in.empty()) return;
        if (in[0] == 0x11) socket.kind = Kind::kService;
        else if (in.size() < 4) return;
        else if (in.compare(0, 4, std::string_view("\0\0\x01\x2d", 4)) == 0) socket.kind = Kind::kSessions;
        else {
            online_log("a server we do not have: %02x%02x%02x%02x...", uint8_t(in[0]), uint8_t(in[1]), uint8_t(in[2]), uint8_t(in[3]));
            socket.connection.ended = true;
            return;
        }
    }
    if (socket.kind == Kind::kService) service_input(socket);
    else rooms_input(socket.connection);
}

int32_t open_socket(int32_t type) {
    online_start();
    const Lock lock(online_lock);
    static int32_t next;
    for (int i = 0; i < kSockets; ++i) {
        const int32_t id = kFirstSocket + next++ % kSockets;
        if (sockets.count(id)) continue;
        auto socket = std::make_shared<Socket>();
        socket->type = type;
        sockets[id] = std::move(socket);
        return id;
    }
    return failed(kNoBroadcast);
}
ABI int32_t net_socket(const char *, int32_t, int32_t type, int32_t) { return open_socket(type); }
ABI int32_t posix_socket(int32_t, int32_t type, int32_t) { return open_socket(type); }
ABI int32_t socket_close(int32_t id) {
    const Lock lock(online_lock);
    const auto found = sockets.find(id);
    if (found == sockets.end()) return failed(kBadDescriptor);
    if (found->second->kind == Kind::kSessions) rooms_closed(found->second->connection);
    found->second->connection.ended = true; /* another thread may wait on it */
    sockets.erase(found);
    online_changed.notify_all();
    return 0;
}
ABI int32_t socket_shutdown(int32_t id, int32_t) {
    const Lock lock(online_lock);
    const auto socket = socket_at(id);
    if (!socket) return failed(kBadDescriptor);
    if (!socket->connected) return failed(kNotConnected);
    socket->connection.ended = true;
    online_changed.notify_all();
    return 0;
}
ABI int32_t socket_connect(int32_t id, const Address *to, uint32_t) {
    const Lock lock(online_lock);
    const auto socket = socket_at(id);
    if (!socket) return failed(kBadDescriptor);
    if (!to) return failed(kFault);
    const uint16_t port = __builtin_bswap16(to->port);
    /* Only our own services; nothing at the ports of web servers (the game's usage statistics). */
    if (__builtin_bswap32(to->address) != kServerAddress || port == 80 || port == 443) return failed(kRefused);
    socket->connected = true;
    return 0;
}
ABI int32_t socket_bind(int32_t id, const Address *at, uint32_t) {
    const Lock lock(online_lock);
    const auto socket = socket_at(id);
    if (!socket) return failed(kBadDescriptor);
    if (at) socket->port = __builtin_bswap16(at->port);
    return 0;
}
ABI int32_t socket_listen(int32_t id, int32_t) {
    const Lock lock(online_lock);
    return socket_at(id) ? 0 : failed(kBadDescriptor);
}
ABI int32_t socket_accept(int32_t, Address *, uint32_t *) { return failed(kWouldBlock); } /* nobody connects to us */
ABI int32_t socket_name(int32_t id, Address *out, uint32_t *size) {
    const Lock lock(online_lock);
    const auto socket = socket_at(id);
    if (!socket) return failed(kBadDescriptor);
    if (out) *out = make_address(kOwnAddress, socket->port, socket->type == kPlayers);
    if (size) *size = sizeof(Address);
    return 0;
}
ABI int32_t peer_name(int32_t id, Address *out, uint32_t *size) {
    const Lock lock(online_lock);
    const auto socket = socket_at(id);
    if (!socket) return failed(kBadDescriptor);
    if (!socket->connected) return failed(kNotConnected);
    if (out) *out = make_address(kServerAddress, 0, 0);
    if (size) *size = sizeof(Address);
    return 0;
}
constexpr int32_t kSendWait = 0x1005, kReceiveWait = 0x1006, kNoWait = 0x1200, kSocketError = 0x1007;
ABI int32_t set_option(int32_t id, int32_t, int32_t option, const int32_t *value, uint32_t) {
    const Lock lock(online_lock);
    const auto socket = socket_at(id);
    if (!socket) return failed(kBadDescriptor);
    if (!value) return failed(kFault);
    if (option == kNoWait) socket->waits = !*value;
    if (option == kReceiveWait) socket->wait_us = *value;
    return 0;
}
ABI int32_t get_option(int32_t id, int32_t, int32_t option, int32_t *value, uint32_t *size) {
    const Lock lock(online_lock);
    const auto socket = socket_at(id);
    if (!socket) return failed(kBadDescriptor);
    if (!value) return failed(kFault);
    *value = option == kNoWait ? !socket->waits : option == kReceiveWait ? static_cast<int32_t>(socket->wait_us) : 0;
    if (size) *size = 4;
    return 0;
}

/* Waits for `ready`: not at all, `wait_us` long, or for ever (0). */
template <class Ready> bool wait_for(Lock &lock, bool waits, int64_t wait_us, Ready ready) {
    if (ready()) return true;
    if (!waits) return false;
    if (wait_us > 0) return online_changed.wait_for(lock, std::chrono::microseconds(wait_us), ready);
    online_changed.wait(lock, ready);
    return true;
}
constexpr int32_t kDoNotWait = 0x80, kPeek = 2;

int32_t receive_from_player(void *data, uint64_t size, Address *from, uint32_t *from_size) {
    char npid[20];
    const int got = u2mp::online_link::recv(1, static_cast<uint8_t *>(data), static_cast<uint32_t>(std::min<uint64_t>(size, 0x10000)), npid);
    if (got <= 0) return 0;
    if (from) *from = make_address(peer_address(npid), kPeerPort, 1);
    if (from_size) *from_size = sizeof(Address);
    return got;
}
ABI int64_t receive_from(int32_t id, void *data, uint64_t size, int32_t flags, Address *from, uint32_t *from_size) {
    Lock lock(online_lock);
    const auto socket = socket_at(id);
    if (!socket) return failed(kBadDescriptor);
    if (!data) return failed(kFault);
    const bool waits = socket->waits && !(flags & kDoNotWait);
    if (socket->type != kStream) {
        int32_t got = 0;
        wait_for(lock, waits, socket->wait_us, [&] {
            if (socket->type == kPlayers) got = receive_from_player(data, size, from, from_size);
            return got || socket->connection.ended;
        });
        return got ? got : failed(kWouldBlock);
    }
    if (!socket->connected) return failed(kNotConnected);
    std::string &in = socket->connection.to_game;
    if (!wait_for(lock, waits, socket->wait_us, [&] { return !in.empty() || socket->connection.ended; })) return failed(kWouldBlock);
    const size_t count = std::min<size_t>(in.size(), size);
    std::memcpy(data, in.data(), count);
    if (!(flags & kPeek)) in.erase(0, count);
    if (from_size) *from_size = 0;
    return static_cast<int64_t>(count);
}
ABI int64_t receive(int32_t id, void *data, uint64_t size, int32_t flags) { return receive_from(id, data, size, flags, nullptr, nullptr); }
ABI int64_t send_to(int32_t id, const void *data, uint64_t size, int32_t, const Address *to, uint32_t) {
    const Lock lock(online_lock);
    const auto socket = socket_at(id);
    if (!socket) return failed(kBadDescriptor);
    if (!data && size) return failed(kFault);
    if (socket->type != kStream) { /* to a player, or to nobody: as a datagram that gets lost */
        const std::string npid = to && socket->type == kPlayers ? peer_at(__builtin_bswap32(to->address)) : std::string();
        if (!npid.empty()) u2mp::online_link::send(npid.c_str(), 1, 1, static_cast<const uint8_t *>(data), static_cast<uint32_t>(size));
        return static_cast<int64_t>(size);
    }
    if (!socket->connected || socket->connection.ended) return failed(kNotConnected);
    socket->connection.from_game.append(static_cast<const char *>(data), size);
    stream_input(*socket);
    online_changed.notify_all();
    return static_cast<int64_t>(size);
}
ABI int64_t send(int32_t id, const void *data, uint64_t size, int32_t flags) { return send_to(id, data, size, flags, nullptr, 0); }

/* ---- waiting for several sockets ---- */
enum : uint32_t { kCanRead = 1, kCanWrite = 2, kError = 8, kHungUp = 16 };
struct EpollEvent { uint32_t events, reserved; uint64_t socket, data; };
static_assert(sizeof(EpollEvent) == 24);
std::map<int32_t, std::map<int32_t, EpollEvent>> epolls;
ABI int32_t epoll_create(const char *, int32_t) {
    const int32_t id = next_id();
    const Lock lock(online_lock);
    epolls[id];
    return id;
}
ABI int32_t epoll_destroy(int32_t id) {
    const Lock lock(online_lock);
    return epolls.erase(id) ? 0 : failed(kBadDescriptor);
}
ABI int32_t epoll_control(int32_t id, int32_t operation, int32_t socket, const EpollEvent *event) {
    const Lock lock(online_lock);
    const auto found = epolls.find(id);
    if (found == epolls.end()) return failed(kBadDescriptor);
    if (operation == 3) found->second.erase(socket);
    else if (event) found->second[socket] = *event;
    else return failed(kFault);
    return 0;
}
uint32_t socket_events(const Socket &socket) {
    if (socket.type != kStream) return kCanWrite;
    if (!socket.connected) return 0;
    return kCanWrite | (!socket.connection.to_game.empty() || socket.connection.ended ? kCanRead : 0);
}
ABI int32_t epoll_wait(int32_t id, EpollEvent *out, int32_t most, int32_t timeout_us) {
    Lock lock(online_lock);
    if (!out || most <= 0) return failed(kInvalid);
    if (!epolls.count(id)) return failed(kBadDescriptor);
    int32_t count = 0;
    const auto look = [&] {
        const auto found = epolls.find(id);
        if (found == epolls.end()) return true;
        for (const auto &[socket_id, wanted] : found->second) {
            const auto socket = socket_at(socket_id);
            const uint32_t events = socket ? socket_events(*socket) & (wanted.events | kError | kHungUp) : 0;
            if (events && count < most) out[count++] = {events, 0, static_cast<uint64_t>(socket_id), wanted.data};
        }
        return count > 0;
    };
    wait_for(lock, timeout_us != 0, std::max(timeout_us, 0), look);
    return count;
}

/* ---- names and this PC's address ---- */
ABI int32_t resolve_name(int32_t, const char *name, uint32_t *address, int32_t, int32_t, int32_t) {
    if (!name || !address) return failed(kFault);
    *address = __builtin_bswap32(kServerAddress);
    return 0;
}
ABI int32_t resolve_address(int32_t, const uint32_t *, char *name, int32_t size, int32_t, int32_t, int32_t) {
    if (!name || size <= 0) return failed(kFault);
    std::snprintf(name, static_cast<size_t>(size), "server");
    return 0;
}
ABI int32_t net_state(int32_t *state) {
    if (!state) return code(0x80412102);
    *state = 3; /* connected, with an address */
    return 0;
}
ABI int32_t net_info(int32_t what, void *info) {
    if (!info) return code(0x80412102);
    switch (what) {
    case 3: std::memset(info, 0, 4); static_cast<uint8_t *>(info)[0] = 0xdc; static_cast<uint8_t *>(info)[1] = 5; break; /* MTU 1500 */
    case 4: std::memset(info, 0, 4); static_cast<uint8_t *>(info)[0] = 1; break; /* the cable is in */
    case 14: std::strcpy(static_cast<char *>(info), "10.77.0.1"); break;
    case 15: std::strcpy(static_cast<char *>(info), "255.255.0.0"); break;
    case 16: std::strcpy(static_cast<char *>(info), "10.77.0.1"); break;
    default: std::memset(info, 0, 4); break;
    }
    return 0;
}
ABI int32_t nat_info(uint32_t *info) {
    if (!info) return code(0x80412102);
    info[1] = 2; /* the test passed */
    info[2] = 2; /* type 2 */
    info[3] = __builtin_bswap32(kOwnAddress);
    return 0;
}

/* ---- web requests: the profile is kept on this PC, every other file is missing ---- */
constexpr int32_t kHttpInvalidId = code(0x80431100), kHttpBefore = code(0x80431065);
struct WebRequest {
    enum Method { kGet = 0, kPost = 1, kHead = 2, kPut = 4, kDelete = 5 };
    int32_t method = kGet, epoll = 0, status = 0;
    std::string url, headers, body;
    size_t read = 0;
    bool sent = false;
};
std::map<int32_t, WebRequest> web_requests;

/* The file of a profile address (".../profiles/<player>/<name>", ".../userdata/<name>"), or nothing. */
std::optional<fs::path> profile_file(const std::string &url) {
    size_t at = url.find("/profiles/");
    if (at == url.npos) at = url.find("/userdata/");
    if (at == url.npos) return std::nullopt;
    const std::string name = url.substr(at + 1, url.find('?', at) - at - 1);
    const auto plain = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || std::strchr("_-./", c); };
    if (name.find("..") != name.npos || !std::all_of(name.begin(), name.end(), plain)) return std::nullopt;
    return fs::path(runtime_file_user_dir()) / "online" / name;
}
std::string http_date(fs::file_time_type time) {
    const auto system = std::chrono::system_clock::now() +
                        std::chrono::duration_cast<std::chrono::system_clock::duration>(time - fs::file_time_type::clock::now());
    const std::time_t seconds = std::chrono::system_clock::to_time_t(system);
    static constexpr const char *kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static constexpr const char *kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    std::tm parts{};
#ifdef _WIN32
    gmtime_s(&parts, &seconds);
#else
    gmtime_r(&seconds, &parts);
#endif
    char text[64];
    std::snprintf(text, sizeof text, "%s, %02d %s %d %02d:%02d:%02d GMT", kDays[parts.tm_wday], parts.tm_mday,
                  kMonths[parts.tm_mon], parts.tm_year + 1900, parts.tm_hour, parts.tm_min, parts.tm_sec);
    return text;
}
/* Written beside the old file and then put in its place: a crash leaves the old profile. */
bool write_file(const fs::path &file, const void *data, size_t size) {
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    fs::path fresh = file;
    fresh += ".new";
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size));
        if (!out.flush()) return false;
    }
    fs::rename(fresh, file, error);
    return !error;
}
/* The game wants its online settings (net<N>.bin) from its old server, but keeps a copy it has when the server's is just as
 * old. The game itself came with that version of the settings, so its own file is put there as that copy. */
std::optional<fs::path> settings_file(const std::string &url) {
    static const std::regex address(".*/net([0-9]+)\\.bin\\.psarc\\.crypt");
    std::smatch match;
    if (!std::regex_match(url, match, address)) return std::nullopt;
    const std::string name = "dc1/net-" + match.str(1) + ".bin";
    const auto from = [](const char *archive, const std::string &entry) -> std::optional<std::string> {
        char path[4096];
        if (runtime_file_translate(archive, path, sizeof path) != 0) return std::nullopt;
        return Psarc(fs::path(path), [](const std::string &packed, std::string &plain) {
            auto size = static_cast<mz_ulong>(plain.size());
            return mz_uncompress(reinterpret_cast<unsigned char *>(plain.data()), &size, reinterpret_cast<const unsigned char *>(packed.data()),
                                 static_cast<mz_ulong>(packed.size())) == MZ_OK && size == plain.size();
        }).read(entry);
    };
    auto data = from("/app0/patch.psarc", "build/ps4/main/bin/" + name);
    if (!data) data = from("/app0/build/ps4/main/bin.psarc", name);
    char path[4096];
    const std::string copy = "/download0/net" + match.str(1) + ".bin";
    if (!data || runtime_file_translate(copy.c_str(), path, sizeof path) != 0) return std::nullopt;
    const fs::path file = fs::path(path);
    return write_file(file, data->data(), data->size()) ? std::optional(file) : std::nullopt;
}
void answer_web(WebRequest &request, const void *data, uint64_t size) {
    constexpr uint64_t kLargest = 16 << 20;
    const auto file = profile_file(request.url);
    std::error_code error;
    request.status = 404;
    request.headers = "HTTP/1.1 404 Not Found\r\n";
    std::string date;
    if (request.method == WebRequest::kPost || request.method == WebRequest::kDelete) {
        request.status = 200;
    } else if (request.method == WebRequest::kPut) {
        request.status = file && data && size <= kLargest && write_file(*file, data, size) ? 200 : 403;
    } else if (const auto settings = settings_file(request.url)) {
        date = "Last-Modified: " + http_date(fs::last_write_time(*settings, error)) + "\r\n";
        request.status = 200;
    } else if (file && fs::is_regular_file(*file, error)) {
        std::ifstream in(*file, std::ios::binary);
        request.body.assign(std::istreambuf_iterator<char>(in), {});
        date = "Last-Modified: " + http_date(fs::last_write_time(*file, error)) + "\r\n";
        request.status = 200;
    }
    if (request.status == 200) request.headers = "HTTP/1.1 200 OK\r\n" + date;
    request.headers += "Content-Length: " + std::to_string(request.body.size()) + "\r\n\r\n";
    if (request.method == WebRequest::kHead) request.body.clear();
    const size_t host = request.url.find("://"), path = host == request.url.npos ? 0 : request.url.find('/', host + 3);
    online_log("web request %d: %s: %d", request.method, path == request.url.npos ? "/" : request.url.c_str() + path, request.status);
}
WebRequest *web_at(int32_t id) {
    const auto found = web_requests.find(id);
    return found == web_requests.end() ? nullptr : &found->second;
}
ABI int32_t web_create(int32_t, int32_t method, const char *url, uint64_t) {
    const int32_t id = next_id();
    const Lock lock(online_lock);
    WebRequest &request = web_requests[id];
    request.method = method;
    request.url = url ? url : "";
    return id;
}
ABI int32_t web_delete(int32_t id) {
    const Lock lock(online_lock);
    return web_requests.erase(id) ? 0 : kHttpInvalidId;
}
ABI int32_t web_epoll_create(int32_t, uint64_t *epoll) {
    if (!epoll) return code(0x80431077);
    *epoll = static_cast<uint64_t>(next_id());
    return 0;
}
ABI int32_t web_set_epoll(int32_t id, uint64_t epoll, void *) {
    const Lock lock(online_lock);
    if (WebRequest *request = web_at(id)) request->epoll = static_cast<int32_t>(epoll);
    return 0;
}
/* No answer comes at once, as over a real network: the game notes that it started a transfer only after it started the
 * thread that does it, and would wait forever for one that was done before that. */
ABI int32_t web_send(int32_t id, const void *data, uint64_t size) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const Lock lock(online_lock);
    WebRequest *request = web_at(id);
    if (!request) return kHttpInvalidId;
    if (!request->sent) answer_web(*request, data, size);
    request->sent = true;
    return 0;
}
struct WebEvent { uint32_t events, detail; int32_t request; uint32_t reserved; void *argument; };
static_assert(sizeof(WebEvent) == 24);
ABI int32_t web_wait(uint64_t epoll, WebEvent *events, int32_t most, int32_t) {
    const Lock lock(online_lock);
    int32_t count = 0;
    for (const auto &[id, request] : web_requests)
        if (events && request.sent && request.epoll == static_cast<int32_t>(epoll) && count < most) events[count++] = {3, 0, id, 0, nullptr};
    return count;
}
ABI int32_t web_status(int32_t id, int32_t *status) {
    const Lock lock(online_lock);
    const WebRequest *request = web_at(id);
    if (!request || !status) return kHttpInvalidId;
    if (!request->sent) return kHttpBefore;
    *status = request->status;
    return 0;
}
ABI int32_t web_headers(int32_t id, const char **headers, uint64_t *size) {
    const Lock lock(online_lock);
    const WebRequest *request = web_at(id);
    if (!request || !headers || !size) return kHttpInvalidId;
    if (!request->sent) return kHttpBefore;
    *headers = request->headers.c_str();
    *size = request->headers.size();
    return 0;
}
ABI int32_t web_length(int32_t id, int32_t *result, uint64_t *length) {
    const Lock lock(online_lock);
    const WebRequest *request = web_at(id);
    if (!request || !result || !length) return kHttpInvalidId;
    if (!request->sent) return kHttpBefore;
    *result = 0; /* the length is known */
    *length = request->body.size();
    return 0;
}
ABI int32_t web_read(int32_t id, void *data, uint64_t size) {
    const Lock lock(online_lock);
    WebRequest *request = web_at(id);
    if (!request || !data) return kHttpInvalidId;
    if (!request->sent) return kHttpBefore;
    const size_t count = std::min<size_t>(request->body.size() - request->read, size);
    std::memcpy(data, request->body.data() + request->read, count);
    request->read += count;
    return static_cast<int32_t>(count);
}

/* ---- the player's sign-in ---- */
constexpr int32_t kSignedOut = code(0x80550006), kNpInvalid = code(0x80550003);
struct OnlineId { char name[16], end, zero[3]; };
struct NpId { OnlineId id; uint8_t options[8], reserved[8]; };
static_assert(sizeof(NpId) == 36);
OnlineId online_id(const std::string &name) {
    OnlineId id{};
    std::memcpy(id.name, name.data(), std::min(name.size(), sizeof id.name));
    return id;
}
std::string name_of(const OnlineId &id) { return std::string(id.name, strnlen(id.name, sizeof id.name)); }

using StateCallback = void (ABI *)(int32_t user, int32_t state, NpId *npid, void *argument);
using SignalCallback = void (ABI *)(uint32_t context, uint32_t connection, int32_t event, int32_t error, void *argument);
struct { StateCallback call; void *argument; int32_t told; } state_callback;
struct { SignalCallback call; void *argument; } signal_callback;
constexpr int32_t kSignalContext = 1;
constexpr int32_t kStateOut = 1, kStateIn = 2;

int32_t sign_in_state() { return signed_in() ? kStateIn : kStateOut; }
ABI int32_t np_state(int32_t, int32_t *state) {
    if (!state) return kNpInvalid;
    online_start();
    const Lock lock(online_lock);
    *state = sign_in_state();
    return 0;
}
ABI int32_t np_id(int32_t, NpId *out) {
    if (!out) return kNpInvalid;
    if (own_npid().empty()) return kSignedOut;
    *out = {online_id(own_npid()), {}, {}};
    return 0;
}
ABI int32_t np_online_id(int32_t, OnlineId *out) {
    if (!out) return kNpInvalid;
    if (own_npid().empty()) return kSignedOut;
    *out = online_id(own_npid());
    return 0;
}
ABI int32_t np_register_state(StateCallback call, void *argument) {
    online_start();
    const Lock lock(online_lock);
    state_callback = {call, argument, sign_in_state()};
    return 0;
}
ABI int32_t np_unregister_state() {
    const Lock lock(online_lock);
    state_callback = {};
    return 0;
}
/* The game calls this every frame: here its callbacks run, on its own thread and without our lock. */
ABI int32_t np_callbacks() {
    decltype(state_callback) told{};
    decltype(signal_callback) signal{};
    std::vector<SignalEvent> events;
    {
        const Lock lock(online_lock);
        if (const int32_t state = sign_in_state(); state_callback.call && state != state_callback.told) {
            state_callback.told = state;
            told = state_callback;
        }
        signal = signal_callback;
        for (SignalEvent event; signal.call && events.size() < 32 && next_signal(event);) events.push_back(event);
    }
    if (told.call) {
        NpId npid{online_id(own_npid()), {}, {}};
        told.call(runtime_user_id(), told.told, &npid, told.argument);
    }
    for (const SignalEvent &event : events)
        signal.call(kSignalContext, static_cast<uint32_t>(event.connection), event.event, event.error, signal.argument);
    return 0;
}
ABI int32_t np_available(int32_t, const OnlineId *, void *) {
    const Lock lock(online_lock);
    return signed_in() ? 0 : kSignedOut;
}
ABI int32_t np_plus(int32_t, const void *, uint8_t *result) {
    if (!result) return kNpInvalid;
    result[0] = 1;
    return 0;
}
ABI int32_t np_parental(int32_t, const OnlineId *, int8_t *age, uint8_t *info) {
    if (age) *age = 0;
    if (info) std::memset(info, 0, 3); /* nothing is restricted */
    return 0;
}
ABI int32_t np_country(const OnlineId *, char *country) {
    if (!country) return kNpInvalid;
    std::memcpy(country, "us\0", 4);
    return 0;
}
ABI int32_t np_auth_code(int32_t, const void *, char *text, int32_t *issuer) {
    if (!text) return kNpInvalid;
    std::strcpy(text, "rpcn"); /* only our own sign-in service sees it */
    if (issuer) *issuer = 0;
    return 0;
}
ABI int32_t np_lookup(int32_t, const OnlineId *who, NpId *out, void *) {
    if (!who || !out) return kNpInvalid;
    *out = {online_id(name_of(*who)), {}, {}};
    return 0;
}

/* ---- links to other players ---- */
constexpr int32_t kNoConnection = code(0x8055270e);
ABI int32_t signal_create(const NpId *, SignalCallback call, void *argument, uint32_t *context) {
    if (!call || !context) return kNpInvalid;
    const Lock lock(online_lock);
    signal_callback = {call, argument};
    *context = kSignalContext;
    return 0;
}
ABI int32_t signal_delete(uint32_t) {
    const Lock lock(online_lock);
    signal_callback = {};
    return 0;
}
ABI int32_t signal_activate(uint32_t, const NpId *who, uint32_t *connection) {
    if (!who || !connection) return kNpInvalid;
    const Lock lock(online_lock);
    *connection = static_cast<uint32_t>(peer_activate(name_of(who->id)));
    return 0;
}
ABI int32_t signal_terminate(uint32_t, int32_t connection) {
    const Lock lock(online_lock);
    return peer_terminate(connection) ? 0 : kNoConnection;
}
ABI int32_t signal_find(uint32_t, const NpId *who, uint32_t *connection) {
    if (!who || !connection) return kNpInvalid;
    const Lock lock(online_lock);
    *connection = static_cast<uint32_t>(peer_connection(name_of(who->id)));
    return *connection ? 0 : kNoConnection;
}
ABI int32_t signal_status(uint32_t, int32_t connection, int32_t *status, uint32_t *address, uint16_t *port) {
    if (!status) return kNpInvalid;
    const Lock lock(online_lock);
    std::string npid;
    uint32_t at = 0, rtt = 0;
    if (!peer_status(connection, npid, *status, at, rtt)) return kNoConnection;
    if (address) *address = __builtin_bswap32(at);
    if (port) *port = __builtin_bswap16(kPeerPort);
    return 0;
}
ABI int32_t signal_info(uint32_t, int32_t connection, int32_t what, void *out) {
    if (!out) return kNpInvalid;
    const Lock lock(online_lock);
    std::string npid;
    int32_t status;
    uint32_t address, rtt_us;
    if (!peer_status(connection, npid, status, address, rtt_us)) return kNoConnection;
    constexpr uint32_t kBandwidth = 100000000; /* as RPCS3 reports it */
    if (what == 1) std::memcpy(out, &rtt_us, 4);
    else if (what == 2) std::memcpy(out, &kBandwidth, 4);
    else if (what == 3) { const NpId id{online_id(npid), {}, {}}; std::memcpy(out, &id, sizeof id); }
    else std::memset(out, 0, 4);
    return 0;
}

/* ---- close(): files and sockets share it ---- */
using Close = int32_t (ABI *)(int32_t);
Close close_file;
ABI int32_t close_any(int32_t id) {
    return id >= kFirstSocket && id < kFirstSocket + kSockets ? socket_close(id) : close_file(id);
}

const RuntimeExport exports[] = {
    {"sceNetErrnoLoc", net_error_at}, {"sceNetSocket", net_socket}, {"socket", posix_socket},
    {"sceNetSocketClose", socket_close}, {"sceNetSocketAbort", ok}, {"close", close_any},
    {"sceNetShutdown", socket_shutdown}, {"shutdown", socket_shutdown},
    {"sceNetConnect", socket_connect}, {"connect", socket_connect}, {"sceNetBind", socket_bind}, {"bind", socket_bind},
    {"sceNetListen", socket_listen}, {"listen", socket_listen}, {"sceNetAccept", socket_accept}, {"accept", socket_accept},
    {"sceNetGetsockname", socket_name}, {"getsockname", socket_name}, {"sceNetGetpeername", peer_name}, {"getpeername", peer_name},
    {"sceNetSetsockopt", set_option}, {"setsockopt", set_option}, {"sceNetGetsockopt", get_option}, {"getsockopt", get_option},
    {"sceNetRecv", receive}, {"recv", receive}, {"sceNetRecvfrom", receive_from}, {"recvfrom", receive_from},
    {"sceNetSend", send}, {"send", send}, {"sceNetSendto", send_to}, {"sendto", send_to},
    {"sceNetEpollCreate", epoll_create}, {"sceNetEpollDestroy", epoll_destroy},
    {"sceNetEpollControl", epoll_control}, {"sceNetEpollWait", epoll_wait},
    {"sceNetResolverStartNtoa", resolve_name}, {"sceNetResolverStartAton", resolve_address},
    {"sceNetCtlGetState", net_state}, {"sceNetCtlGetInfo", net_info}, {"sceNetCtlGetNatInfo", nat_info},
    {"sceHttpCreateRequestWithURL", web_create}, {"sceHttpDeleteRequest", web_delete}, {"sceHttpSendRequest", web_send},
    {"sceHttpCreateEpoll", web_epoll_create}, {"sceHttpSetEpoll", web_set_epoll}, {"sceHttpWaitRequest", web_wait},
    {"sceHttpGetStatusCode", web_status}, {"sceHttpGetAllResponseHeaders", web_headers},
    {"sceHttpGetResponseContentLength", web_length}, {"sceHttpReadData", web_read},
    {"sceNpGetState", np_state}, {"sceNpGetNpId", np_id}, {"sceNpGetOnlineId", np_online_id},
    {"sceNpRegisterStateCallback", np_register_state}, {"sceNpUnregisterStateCallback", np_unregister_state},
    {"sceNpCheckCallback", np_callbacks}, {"sceNpCheckNpAvailability", np_available}, {"sceNpCheckPlus", np_plus},
    {"sceNpGetParentalControlInfo", np_parental}, {"sceNpGetAccountCountry", np_country},
    {"sceNpAuthGetAuthorizationCode", np_auth_code},
    {"sceNpLookupCreateTitleCtx", next_id}, {"sceNpLookupDeleteTitleCtx", ok}, {"sceNpLookupDeleteRequest", ok},
    {"sceNpLookupNpId", np_lookup},
    {"sceNpSignalingInitialize", ok}, {"sceNpSignalingTerminate", ok}, {"sceNpSignalingCreateContext", signal_create},
    {"sceNpSignalingDeleteContext", signal_delete}, {"sceNpSignalingActivateConnection", signal_activate},
    {"sceNpSignalingTerminateConnection", signal_terminate}, {"sceNpSignalingGetConnectionFromNpId", signal_find},
    {"sceNpSignalingGetConnectionStatus", signal_status}, {"sceNpSignalingGetConnectionInfo", signal_info},
    {"sceNpSignalingGetPeerNetInfoResult", ok},
};

}  // namespace

void runtime_tlou_online_install(const unsigned char *image, uint64_t size) {
    game_image = image;
    game_image_size = size;
}
uintptr_t runtime_tlou_online_resolve(const char *name) {
    if (!online_enabled()) return 0;
    const uintptr_t found = RUNTIME_LOOKUP(exports, name);
    if (!found) return runtime_tlou_voice_resolve(name);
    if (found == reinterpret_cast<uintptr_t>(close_any)) close_file = reinterpret_cast<Close>(runtime_file_resolve(name));
    return found;
}
