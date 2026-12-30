// relay_signout_test.cpp - the launcher's relay while no session is signed in (no server needed):
//   relay_signout_test <u3_online library> <u2_online library>
// 1. the hand-off gives both games a relay although nothing is signed in (a saved login set not to connect: the game
//    always plays through the launcher);
// 2. a link made then (Uncharted 3's helper: key, then waits for ServerInfo) gets the relay's "signed out" notice
//    (type 2, command 0x7f01; its body the account's state text, here "Not connected", NUL-terminated) and then the end
//    of the stream, at the next tick;
// 3. Uncharted 2's u2_online library on such a link reports U2O_EV_SIGNED_OUT, then U2O_EV_LINK_LOST, state U2O_FAILED.
// The library runs with its own temporary settings folder and a made-up login that never connects: no server is asked.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#else
#include "online_port.h"
#include <dlfcn.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "../reloaded_server.h"

#include "online_link.h"

#ifndef _WIN32
// the ANSI file calls this test makes, on Linux ("\" is a folder separator there too)
static DWORD GetTempPathA(DWORD cap, char *out) { return (DWORD)std::snprintf(out, cap, "%s", "/tmp/"); }
static std::wstring wide(const char *p) { return ob_wide(p, std::strlen(p)); }
static BOOL CreateDirectoryA(const char *p, void *) { return CreateDirectoryW(wide(p).c_str(), nullptr); }
static HANDLE CreateFileA(const char *p, DWORD access, DWORD share, void *, DWORD disposition, DWORD flags, void *) {
    return CreateFileW(wide(p).c_str(), access, share, nullptr, disposition, flags, nullptr);
}
static BOOL DeleteFileA(const char *p) { return DeleteFileW(wide(p).c_str()); }
static BOOL RemoveDirectoryA(const char *p) { return RemoveDirectoryW(wide(p).c_str()); }
#endif

namespace L = u2mp::online_link;

static int failed = 0, checks = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        ++checks;                                                             \
        if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } \
    } while (0)

// the online library (u3_online.dll / .so / .dylib), loaded here as the launcher loads it
static char *(*call_fn)(const char *) = nullptr;
static void (*free_fn)(char *) = nullptr;
static void (*end_fn)(void) = nullptr;

static bool load(const char *path) {
#ifdef _WIN32
    HMODULE m = LoadLibraryA(path);
    auto sym = [&](const char *n) { return (void *)GetProcAddress(m, n); };
#else
    void *m = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    auto sym = [&](const char *n) { return dlsym(m, n); };
#endif
    if (!m) return false;
    call_fn = (char *(*)(const char *))sym("u3_online_call");
    free_fn = (void (*)(char *))sym("u3_online_free");
    end_fn = (void (*)(void))sym("u3_online_end");
    return call_fn && free_fn && end_fn;
}

static std::string request(const std::string &line) {
    if (!call_fn) return "";
    char *r = call_fn(line.c_str());
    std::string out = r ? r : "";
    free_fn(r);
    return out;
}

// the string value of "key" in a one-line JSON reply ("" if none; the values here have no escapes)
static std::string value_of(const std::string &json, const std::string &key) {
    const std::string k = "\"" + key + "\":";
    size_t at = json.find(k);
    if (at == std::string::npos) return "";
    at += k.size();
    while (at < json.size() && json[at] == ' ') ++at;
    if (at >= json.size() || json[at] != '"') return "";
    const size_t end = json.find('"', at + 1);
    return end == std::string::npos ? "" : json.substr(at + 1, end - at - 1);
}

static const char *const DNS = "192.0.2.53";   // a documentation address (RFC 5737): nothing is sent to it

static void tick(bool game_alive) {
    request(std::string("{\"op\":\"tick\",\"host\":{\"game_alive\":") + (game_alive ? "true" : "false") +
            ",\"game\":\"u3\",\"dns\":\"" + DNS + "\"}}");
}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::printf("usage: relay_signout_test <u3_online library> <u2_online library>\n");
        return 2;
    }
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
    char tmp[MAX_PATH];
    GetTempPathA(sizeof tmp, tmp);
    std::string dir = std::string(tmp) + "relay_signout_test_" + std::to_string(GetCurrentProcessId());
    CreateDirectoryA(dir.c_str(), nullptr);
    std::string jdir;
    for (char c : dir) jdir += c == '\\' ? std::string("\\\\") : std::string(1, c);
    {   // a saved login that is set not to connect (signed out in the launcher): never sent to any server here
        const std::string json = "{\"accounts\":{\"" + std::string(RELOADED_SERVER_IP) + ":" + std::to_string(RELOADED_RPCN_PORT) +
                                 "\":{\"user\":\"relaytest\",\"password\":\"dpapi:AAAA\",\"connect\":false}}}";
        HANDLE f = CreateFileA((dir + "\\u3-online.json").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD put = 0;
        CHECK(f != INVALID_HANDLE_VALUE && WriteFile(f, json.data(), (DWORD)json.size(), &put, nullptr));
        CloseHandle(f);
    }

    CHECK(load(argv[1]));
    CHECK(request("{\"op\":\"hello\"}").find("\"abi\"") != std::string::npos);
    CHECK(request("{\"op\":\"open\",\"user_dir\":\"" + jdir + "\",\"state\":{\"dns\":\"" + DNS + "\",\"direct\":false}}")
              .find("true") != std::string::npos);
    const std::string host = std::string("{\"game_alive\":false,\"game\":\"u3\",\"dns\":\"") + DNS + "\"}";
    const std::string h3 = request("{\"op\":\"handoff\",\"game\":\"u3\",\"host\":" + host + "}");
    const std::string h2 = request("{\"op\":\"handoff\",\"game\":\"u2\",\"host\":" + host + "}");
    const std::string r3 = value_of(h3, "U3MP_RELAY"), r2 = value_of(h2, "UNCHARTED_U2MP_RELAY");
    if (std::getenv("RELAY_TEST_VERBOSE")) std::printf("u3: %s\nu2: %s\n", h3.c_str(), h2.c_str());
    // 1. both relays, though nothing is signed in
    CHECK(r3.size() >= 34 && r3.find(':') != std::string::npos);
    CHECK(r2.size() >= 34 && r2.find(':') != std::string::npos);
    CHECK(value_of(h3, "U3MP_HANDOFF").empty());   // the made-up password is no DPAPI blob: nothing to hand over
    const unsigned short port = (unsigned short)std::atoi(r3.c_str());
    CHECK(port != 0 && port == (unsigned short)std::atoi(r2.c_str()));   // one account, one listener, two keys
    CHECK(r3.substr(r3.find(':') + 1) != r2.substr(r2.find(':') + 1));

    // 2. Uncharted 3's helper links: key, then the notice instead of ServerInfo, then the end
    {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = htons(port);
        CHECK(connect(s, (sockaddr *)&a, sizeof a) == 0);
        const std::string key = r3.substr(r3.find(':') + 1);
        CHECK(send(s, key.data(), (int)key.size(), 0) == (int)key.size());
        DWORD ms = 5000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof ms);
        tick(true);
        unsigned char p[15] = {};
        int got = 0;
        while (got < 15) {
            const int k = recv(s, (char *)p + got, 15 - got, 0);
            if (k <= 0) break;
            got += k;
        }
        uint16_t cmd = 0;
        uint32_t size = 0;
        std::memcpy(&cmd, p + 1, 2);
        std::memcpy(&size, p + 3, 4);
        CHECK(got == 15);
        CHECK(p[0] == 2);
        CHECK(cmd == 0x7f01);
        // the body: why no session runs, the account's state in the launcher (NUL-terminated), for the game's log
        std::string why;
        while (why.size() + 15 < size && size < 512) {
            char b[256];
            const int k = recv(s, b, (int)std::min<size_t>(sizeof b, size - 15 - why.size()), 0);
            if (k <= 0) break;
            why.append(b, (size_t)k);
        }
        CHECK(why.size() + 15 == size);
        CHECK(why == std::string("Not connected", sizeof "Not connected"));   // the text and its NUL
        char more;
        CHECK(recv(s, &more, 1, 0) == 0);   // closed after the notice (FIN, not a reset)
        closesocket(s);
        tick(true);   // the refused link is let go
    }

    // 3. Uncharted 2's u2_online library on such a link
    {
#ifdef _WIN32
        std::wstring exe;   // online_link's Path: UTF-16 on Windows, UTF-8 on Linux
        for (const char *c = argv[2]; *c; ++c) exe += (wchar_t)*c;
#else
        const std::string exe(argv[2]);
#endif
        std::string why;
        CHECK(L::start(exe, why));
        CHECK(L::open(r2.c_str(), "NPWR00462_00") != 0);
        bool signed_out = false, lost = false;
        for (int i = 0; i < 100 && !(signed_out && lost); ++i) {
            tick(true);
            U2oEvent e;
            while (std::memset(&e, 0, sizeof e), L::poll(&e) > 0) {
                if (e.kind == U2O_EV_SIGNED_OUT) signed_out = true;
                if (e.kind == U2O_EV_LINK_LOST) lost = signed_out;   // after the sign-out event
            }
            Sleep(50);
        }
        CHECK(signed_out);
        CHECK(lost);
        char text[128] = {};
        CHECK(L::state(text, sizeof text) == U2O_FAILED);
        CHECK(std::strstr(text, "Signed out") != nullptr);
        L::close();
    }

    end_fn();   // nothing linked any more: the end at once
    std::string settings = dir + "\\u3-online.json";
    DeleteFileA(settings.c_str());
    RemoveDirectoryA(dir.c_str());
    std::printf("relay sign-out: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
