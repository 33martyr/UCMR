// handoff_test.cpp - Uncharted 3's hand-off (no server needed):
//   handoff_test <u3_online library> login|nologin
// login:   a saved login on the official RPCN server: the game gets the relay AND the login (U3MP_RELAY and U3MP_HANDOFF). The relay
//          answers the game's sign-in with the launcher's session, but the game starts one only with an account set;
//          with the relay alone it stayed signed out ("no connection" on Play Online).
// nologin: no saved login there, only one of another server (older launchers let players pick one): neither (the game
//          starts LAN only, and that login is never handed to it).
// One run per case: the library opens its settings once per process. The login is made up and set not to connect:
// nothing is sent anywhere.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#else
#include "online_port.h"
#include <dlfcn.h>
#endif

#include <cstdio>
#include <cstring>
#include <string>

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

static char *(*call_fn)(const char *) = nullptr;
static void (*free_fn)(char *) = nullptr;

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
    return call_fn && free_fn;
}

static std::string request(const std::string &line) {
    char *r = call_fn(line.c_str());
    std::string out = r ? r : "";
    free_fn(r);
    return out;
}

static bool has_key(const std::string &json, const char *key) {
    return json.find(std::string("\"") + key + "\":") != std::string::npos ||
           json.find(std::string("\"") + key + "\" :") != std::string::npos;
}

// the saved password as the online section keeps it: "dpapi:" + base64 of the protected bytes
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

int main(int argc, char **argv) {
    if (argc != 3 || (std::strcmp(argv[2], "login") != 0 && std::strcmp(argv[2], "nologin") != 0)) {
        std::printf("usage: handoff_test <u3_online library> login|nologin\n");
        return 2;
    }
    const bool login = std::strcmp(argv[2], "login") == 0;
    char tmp[MAX_PATH];
    GetTempPathA(sizeof tmp, tmp);
    std::string dir = std::string(tmp) + "handoff_test_" + std::to_string(GetCurrentProcessId());
    CreateDirectoryA(dir.c_str(), nullptr);
    std::string jdir;
    for (char c : dir) jdir += c == '\\' ? std::string("\\\\") : std::string(1, c);
    const char *const DNS = "192.0.2.53";   // a documentation address (RFC 5737): nothing is sent to it
    {
        const std::string pass = protect(std::string(64, 'a'));   // a derived password: 64 hex digits
        CHECK(!pass.empty());
        const std::string entry = "{\"default\":\"handofftest\",\"list\":[{\"user\":\"handofftest\",\"password\":\"" + pass + "\"}]}";
        const std::string json = std::string("{\"version\":2,\"dns\":\"") + DNS + "\",\"logins\":{\"" + (login ? "official" : "192.0.2.1:31313") +
                           "\":" + entry + "},\"connect\":false}";
        HANDLE f = CreateFileA((dir + "\\u3-online.json").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        DWORD put = 0;
        CHECK(f != INVALID_HANDLE_VALUE && WriteFile(f, json.data(), (DWORD)json.size(), &put, nullptr));
        CloseHandle(f);
    }

    CHECK(load(argv[1]));
    CHECK(request("{\"op\":\"open\",\"user_dir\":\"" + jdir + "\",\"state\":{\"dns\":\"" + DNS + "\",\"direct\":true}}")
              .find("true") != std::string::npos);
    const std::string host = "{\"game_alive\":false,\"game\":\"u3\"}";
    request("{\"op\":\"tick\",\"host\":" + host + "}");
    std::string h = request("{\"op\":\"handoff\",\"game\":\"u3\",\"host\":" + host + "}");
    const size_t set = h.find("\"set\"");
    const std::string set_part = set == std::string::npos ? "" : h.substr(set, h.find('}', set) - set);
    if (login) {
        CHECK(has_key(set_part, "U3MP_RELAY"));
        CHECK(has_key(set_part, "U3MP_HANDOFF"));   // before the fix: the relay alone, and the game never signed in
    } else {
        CHECK(!has_key(set_part, "U3MP_RELAY"));
        CHECK(!has_key(set_part, "U3MP_HANDOFF"));
    }
    std::memset(&h[0], 0, h.size());

    DeleteFileA((dir + "\\u3-online.json").c_str());
    RemoveDirectoryA(dir.c_str());
    // The Last of Us: the relay and the names its runtime reads, and nothing of Uncharted's own sign-in
    h = request("{\"op\":\"handoff\",\"game\":\"tlou\",\"host\":" + host + "}");
    const std::string tlou_set = h.substr(h.find("\"set\"") == std::string::npos ? h.size() : h.find("\"set\""),
                                          h.find("\"unset\"") - h.find("\"set\""));
    for (const char *key : {"UNCHARTED_TLOU_RELAY", "UNCHARTED_U2MP_NPID", "UNCHARTED_U2MP_RECENT"})
        CHECK(has_key(tlou_set, key) == (std::strcmp(argv[2], "login") == 0));
    CHECK(h.find("\"UNCHARTED_TLOU_RELAY\"", h.find("\"unset\"")) != std::string::npos);
    CHECK(!has_key(h, "U3MP_HANDOFF") && !has_key(h, "UNCHARTED_U2MP_RELAY"));
    std::printf("handoff_test %s: %d checks, %d failed\n", argv[2], checks, failed);
    return failed ? 1 : 0;
}
