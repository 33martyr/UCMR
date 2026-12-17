// dns_check_test.cpp - each game's Community DNS check asks for that game's own server (no network needed):
//   dns_check_test   (linked with the library's objects: it points the DNS check at its own port, u3o_test_endpoints)
// A small DNS server on this PC answers only for Uncharted 2's live-data host (a DNS that serves Uncharted 2 only).
// Both games' boxes hold it: Uncharted 2's check line says the game server was found, Uncharted 3's that the DNS
// server does not know it; the server saw both games' names.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
typedef int socklen_t;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#define closesocket close
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>

#include "../json.h"
#include "../u3_online.h"

extern "C" char *u3_online_call(const char *request);
extern "C" void u3_online_free(char *reply);
extern "C" void u3_online_end(void);

using json::Value;

static const char U2_HOST[] = "u2livedata.final1.prod.s3.amazonaws.com";   // fetch_data_u2.cpp S3_HOST
static int failed = 0, checks = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        ++checks;                                                             \
        if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } \
    } while (0)

static Value request(const Value &req) {
    char *r = u3_online_call(json::dump(req, false).c_str());
    Value out;
    if (r) json::parse(r, out);
    if (r) u3_online_free(r);
    return out;
}
static Value obj(std::initializer_list<std::pair<const char *, Value>> fields) {
    Value o = Value::object();
    for (auto &f : fields) o.set(f.first, f.second);
    return o;
}
static Value text(const std::string &s) { return Value::text(s); }
static Value host() {
    return obj({{"game_alive", Value::boolean(false)}, {"game", text("u3")}, {"dns", text("127.0.0.1")},
                {"dns_u2", text("127.0.0.1")}});
}
static const Value *find(const Value &n, const std::string &id) {
    if (n.kind == Value::Object) {
        if (const Value *i = n.get("id"))
            if (i->kind == Value::String && i->s == id) return &n;
        for (auto &f : n.fields)
            if (const Value *r = find(f.second, id)) return r;
    } else if (n.kind == Value::Array) {
        for (auto &i : n.items)
            if (const Value *r = find(i, id)) return r;
    }
    return nullptr;
}
static std::string dns_line(const std::string &game) {   // the text of the game's "Community DNS" status line
    const Value page = request(obj({{"op", text("page")}, {"game", text(game)}}));
    const Value *out = page.get("out");
    const Value *n = out ? find(*out, "online:status:dns") : nullptr;
    const Value *t = n ? n->get("text") : nullptr;
    return t && t->kind == Value::String ? t->s : "";
}

// the DNS server: A 127.0.0.1 for Uncharted 2's host, "no such name" for every other
static std::atomic<bool> stop{false};
static std::mutex asked_m;
static std::set<std::string> asked;
static void serve(int s) {
    while (!stop) {
        unsigned char d[512];
        sockaddr_in from{};
        socklen_t fl = sizeof from;
        const int got = (int)recvfrom(s, (char *)d, sizeof d, 0, (sockaddr *)&from, &fl);
        if (got < 17) continue;
        std::string name;
        int o = 12;
        while (o < got && d[o]) {
            const int l = d[o];
            if (o + 1 + l > got) break;
            if (!name.empty()) name += '.';
            name.append((const char *)d + o + 1, l);
            o += 1 + l;
        }
        const int qend = o + 5;   // the 0 byte, type, class
        if (qend > got) continue;
        { std::lock_guard<std::mutex> l(asked_m); asked.insert(name); }
        unsigned char r[600];
        std::memcpy(r, d, qend);
        const bool known = name == U2_HOST;
        r[2] = 0x81;
        r[3] = known ? 0x80 : 0x83;
        r[4] = 0; r[5] = 1; r[6] = 0; r[7] = known ? 1 : 0; r[8] = r[9] = r[10] = r[11] = 0;
        int n = qend;
        if (known) {
            const unsigned char a[] = {0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 127, 0, 0, 1};
            std::memcpy(r + n, a, sizeof a);
            n += sizeof a;
        }
        sendto(s, (const char *)r, n, 0, (sockaddr *)&from, fl);
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // lines before a crash still show
#ifdef _WIN32
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
    char tmp[MAX_PATH];
    GetTempPathA(sizeof tmp, tmp);
    const std::string dir = std::string(tmp) + "dns_check_test_" + std::to_string(GetCurrentProcessId());
    CreateDirectoryA(dir.c_str(), nullptr);
#else
    const std::string dir = "/tmp/dns_check_test_" + std::to_string(getpid());
    mkdir(dir.c_str(), 0700);
#endif
    const int s = (int)socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(bind(s, (sockaddr *)&a, sizeof a) == 0);
    socklen_t al = sizeof a;
    getsockname(s, (sockaddr *)&a, &al);
#ifdef _WIN32
    DWORD tv = 200;
#else
    timeval tv{0, 200000};
#endif
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof tv);
    std::thread server(serve, s);
    {
        std::ofstream f(dir + "/u3-online.json", std::ios::binary);
        f << "{\"version\":2,\"dns\":\"127.0.0.1\",\"dns_u2\":\"127.0.0.1\",\"connect\":false}";
    }
    u3o_test_endpoints(nullptr, 0, nullptr, 0, ntohs(a.sin_port), 0);   // DNS questions go to the server above
    request(obj({{"op", text("open")}, {"user_dir", text(dir)},
                 {"state", obj({{"dns", text("127.0.0.1")}, {"dns_u2", text("127.0.0.1")}, {"direct", Value::boolean(false)}})}}));
    for (const char *game : {"u2", "u3"})
        request(obj({{"op", text("act")}, {"game", text(game)}, {"id", text("online:dns_check")}, {"kind", text("button")},
                     {"value", Value::null()}, {"host", host()}}));
    std::string u2, u3;
    for (int i = 0; i < 300; ++i) {   // up to 15 s: the game-server connection may wait for its time-out
        request(obj({{"op", text("tick")}, {"host", host()}}));
        u2 = dns_line("u2");
        u3 = dns_line("u3");
        if (u2.find("Checking") == std::string::npos && u3.find("Checking") == std::string::npos && !u2.empty() && !u3.empty())
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    std::printf("Uncharted 2: %s\nUncharted 3: %s\n", u2.c_str(), u3.c_str());
    CHECK(u2.rfind("Answered: game server found", 0) == 0);   // reachable or not: port 80 here may be closed
    CHECK(u3.find("does not know the game server") != std::string::npos);
    {
        std::lock_guard<std::mutex> l(asked_m);
        CHECK(asked.count(U2_HOST) == 1);
        CHECK(asked.size() == 2);   // and Uncharted 3's own name
    }
    u3_online_end();
    stop = true;
    server.join();
    closesocket(s);
#ifdef _WIN32
    DeleteFileA((dir + "\\u3-online.json").c_str());
    RemoveDirectoryA(dir.c_str());
#else
    unlink((dir + "/u3-online.json").c_str());
    rmdir(dir.c_str());
#endif
    std::printf("DNS check per game: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
