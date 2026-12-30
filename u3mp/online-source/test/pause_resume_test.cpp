// pause_resume_test.cpp - a paused account signs in again, and a game linking through its relay is served (no server
// needed): pause_resume_test   (linked with the library's objects: it points the account server at a closed local port,
// u3o_test_endpoints, so every sign-in keeps retrying and nothing is sent anywhere)
// 1. the launcher opens while Uncharted 3 runs: the server's account waits ("Uncharted 3 is running and signs in
//    itself"), as before;
// 2. the game was handed the relay of that account: the account signs in again within seconds (the pause's 4 s timer
//    used to be pushed ahead at every second check, so it never ran out and the account stayed paused until the
//    launcher was restarted);
// 3. the game's link then waits for that sign-in instead of hearing "signed out" (which kept Play Online from working).
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <wincrypt.h>
typedef int socklen_t;
#else
#include "../online_port.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define closesocket close
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "../u3_online.h"

extern "C" char *u3_online_call(const char *request);
extern "C" void u3_online_free(char *reply);
extern "C" void u3_online_end(void);

#ifndef _WIN32
static DWORD GetTempPathA(DWORD cap, char *out) { return (DWORD)std::snprintf(out, cap, "%s", "/tmp/"); }
static std::wstring wide(const char *p) { return ob_wide(p, std::strlen(p)); }
static BOOL CreateDirectoryA(const char *p, void *) { return CreateDirectoryW(wide(p).c_str(), nullptr); }
static HANDLE CreateFileA(const char *p, DWORD access, DWORD share, void *, DWORD disposition, DWORD flags, void *) {
    return CreateFileW(wide(p).c_str(), access, share, nullptr, disposition, flags, nullptr);
}
static BOOL DeleteFileA(const char *p) { return DeleteFileW(wide(p).c_str()); }
static BOOL RemoveDirectoryA(const char *p) { return RemoveDirectoryW(wide(p).c_str()); }
#endif

static int failed = 0, checks = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        ++checks;                                                             \
        if (!(c)) { ++failed; std::printf("FAILED line %d: %s\n", __LINE__, #c); } \
    } while (0)

static std::string request(const std::string &line) {
    char *r = u3_online_call(line.c_str());
    std::string out = r ? r : "";
    if (r) u3_online_free(r);
    return out;
}
// the string value of "key" in a JSON reply ("" if none; the values here have no escapes)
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
// the saved password as the online section keeps it: "dpapi:" + base64 of the protected bytes (handoff_test.cpp)
static std::string protect(const std::string &text) {
    static const char ENTROPY[] = "U3MP launcher online settings v1";   // online_section.cpp
    DATA_BLOB data{(DWORD)text.size(), (BYTE *)text.data()}, entropy{(DWORD)(sizeof ENTROPY - 1), (BYTE *)ENTROPY}, out{};
    if (!CryptProtectData(&data, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return "";
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string b;
    for (DWORD i = 0; i < out.cbData; i += 3) {
        const unsigned v = out.pbData[i] << 16 | (i + 1 < out.cbData ? out.pbData[i + 1] << 8 : 0) |
                           (i + 2 < out.cbData ? out.pbData[i + 2] : 0);
        b += B64[v >> 18];
        b += B64[v >> 12 & 63];
        b += i + 1 < out.cbData ? B64[v >> 6 & 63] : '=';
        b += i + 2 < out.cbData ? B64[v & 63] : '=';
    }
    LocalFree(out.pbData);
    return "dpapi:" + b;
}

static const char *const DNS = "192.0.2.53";   // a documentation address (RFC 5737): nothing is sent to it
static const char *const PAUSED = "Waiting: Uncharted 3 is running and signs in itself";
static const char *const HELD = "Waiting for the running game's online session to end";

static void tick(int ms) {   // Uncharted 3 runs all along
    for (int t = 0; t < ms; t += 100) {
        request(std::string("{\"op\":\"tick\",\"host\":{\"game_alive\":true,\"game\":\"u3\",\"dns\":\"") + DNS + "\"}}");
        Sleep(100);
    }
}
static std::string page() { return request("{\"op\":\"page\",\"game\":\"u3\"}"); }

int main() {
#ifdef _WIN32
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
#endif
    // a local port nobody listens on: the account server of every client made from now on
    int dead = 0;
    {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t al = sizeof a;
        bind(s, (sockaddr *)&a, sizeof a);
        getsockname(s, (sockaddr *)&a, &al);
        dead = ntohs(a.sin_port);
        closesocket(s);
    }
    u3o_test_endpoints("127.0.0.1", dead, nullptr, 0, 0, 0);
    char tmp[MAX_PATH];
    GetTempPathA(sizeof tmp, tmp);
    std::string dir = std::string(tmp) + "pause_resume_test_" + std::to_string(GetCurrentProcessId());
    CreateDirectoryA(dir.c_str(), nullptr);
    std::string jdir;
    for (char c : dir) jdir += c == '\\' ? std::string("\\\\") : std::string(1, c);
    {   // a made-up login on the default server, meant to connect (its sign-ins only reach the closed port above)
        const std::string pw = protect(std::string(64, 'a'));
        const std::string json = "{\"version\":2,\"dns\":\"" + std::string(DNS) + "\",\"logins\":{\"127.0.0.1:" + std::to_string(dead) + "\":{"
                                 "\"default\":\"pausetest\",\"list\":[{\"user\":\"pausetest\",\"password\":\"" + pw + "\"}]}}}";
        HANDLE f = CreateFileA((dir + "\\u3-online.json").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD put = 0;
        CHECK(!pw.empty() && f != INVALID_HANDLE_VALUE && WriteFile(f, json.data(), (DWORD)json.size(), &put, nullptr));
        CloseHandle(f);
    }
    CHECK(request("{\"op\":\"open\",\"user_dir\":\"" + jdir + "\",\"state\":{\"dns\":\"" + DNS + "\",\"direct\":false}}")
              .find("true") != std::string::npos);

    // 1. opened while the game runs: the account waits
    tick(2500);
    CHECK(page().find(PAUSED) != std::string::npos);

    // 2. the game is handed the account's relay: the account signs in again
    const std::string h = request(std::string("{\"op\":\"handoff\",\"game\":\"u3\",\"host\":{\"game_alive\":true,\"game\":\"u3\",\"dns\":\"") +
                                  DNS + "\"}}");
    const std::string relay = value_of(h, "U3MP_RELAY");
    CHECK(relay.size() >= 34 && relay.find(':') != std::string::npos);
    bool resumed = false;
    for (int i = 0; i < 100 && !resumed; ++i) {
        tick(100);
        resumed = page().find(PAUSED) == std::string::npos;
    }
    CHECK(resumed);
    if (page().find(HELD) != std::string::npos) {   // a launcher on this PC has the online section: its sign-in waits
        std::printf("pause/resume: the rest skipped (another launcher's online section runs on this PC), %d checks, %d failed\n",
                    checks, failed);
        u3_online_end();
        DeleteFileA((dir + "\\u3-online.json").c_str());
        RemoveDirectoryA(dir.c_str());
        return failed ? 1 : 0;
    }

    // 3. the game's link waits for that sign-in: no "signed out" notice
    if (!relay.empty()) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = htons((unsigned short)std::atoi(relay.c_str()));
        CHECK(connect(s, (sockaddr *)&a, sizeof a) == 0);
        const std::string key = relay.substr(relay.find(':') + 1);
        CHECK(send(s, key.data(), (int)key.size(), 0) == (int)key.size());
#ifdef _WIN32
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
#else
        fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
#endif
        tick(1500);
        char b[16];
        CHECK(recv(s, b, sizeof b, 0) < 0);   // nothing yet (would block): the link waits in the listener's queue
        closesocket(s);
    }

    u3_online_end();
    DeleteFileA((dir + "\\u3-online.json").c_str());
    RemoveDirectoryA(dir.c_str());
    std::printf("pause/resume: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
