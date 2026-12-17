// online_port_test.cpp - Linux only: checks online_port.h, the Win32 / Winsock names of the online programs on Linux
// (build.sh --test on Linux). Known answers for the hashes (RFC 1321, FIPS 180-4, RFC 2202, RFC 4231), the text and
// time conversions, files (mode 0600), the instance lock (from a second process), events, sockets (timeouts in
// milliseconds, non-blocking connect, Winsock error numbers) and the argument block.
#include "online_port.h"

#include <sys/wait.h>

#include <string>

static int checks = 0, failed = 0;
#define CHECK(c)                                                                  \
    do {                                                                          \
        ++checks;                                                                 \
        if (!(c)) { ++failed; std::printf("FAIL line %d: %s\n", __LINE__, #c); } \
    } while (0)

static std::string hexs(const std::string &b) {
    static const char d[] = "0123456789abcdef";
    std::string s;
    for (unsigned char c : b) s += d[c >> 4], s += d[c & 15];
    return s;
}
static std::string dg(ob_hash::Kind k, const std::string &m) { return hexs(ob_hash::digest(k, m.data(), m.size())); }

int main() {
    online_port_init();
    using namespace ob_hash;
    // ---- hashes
    CHECK(dg(md5, "") == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(dg(md5, "abc") == "900150983cd24fb0d6963f7d28e17f72");
    CHECK(dg(md5, "12345678901234567890123456789012345678901234567890123456789012345678901234567890") ==
          "57edf4a22be3c955ac49da2e2107b67a");
    CHECK(dg(sha1, "abc") == "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(dg(sha1, "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") == "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    CHECK(dg(sha256, "") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(dg(sha256, "abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(dg(sha256, "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    {   // one million "a", fed in uneven pieces (the streamed path)
        const std::string a(1000000, 'a');
        for (Kind k : {md5, sha1, sha256}) {
            Hash h(k);
            size_t at = 0, step = 1;
            while (at < a.size()) {
                const size_t n = std::min(step, a.size() - at);
                h.update(a.data() + at, n);
                at += n;
                step = step * 7 % 131 + 1;
            }
            const std::string got = hexs(h.finish());
            CHECK(got == (k == md5 ? "7707d6ae4e027c70eea2a935c2296f21"
                          : k == sha1 ? "34aa973cd4c4daa4f61eeb2bdbad27316534016f"
                                      : "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
            CHECK(got == dg(k, a));
        }
    }
    {   // RFC 2202 (HMAC-SHA1) cases 1 and 6 (a key longer than the block), RFC 4231 case 1 (HMAC-SHA256), RFC 2104 MD5
        const std::string k1(20, '\x0b'), k6(80, '\xaa'), d1 = "Hi There";
        const std::string d6 = "Test Using Larger Than Block-Size Key - Hash Key First";
        CHECK(hexs(hmac(sha1, k1, d1.data(), d1.size())) == "b617318655057264e28bc0b6fb378c8ef146be00");
        CHECK(hexs(hmac(sha1, k6, d6.data(), d6.size())) == "aa4ae5e15272d00e95705637ce8a3b55ed402112");
        CHECK(hexs(hmac(sha256, k1, d1.data(), d1.size())) == "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
        const std::string kj = "Jefe", dj = "what do ya want for nothing?";
        CHECK(hexs(hmac(md5, kj, dj.data(), dj.size())) == "750c783e6ab0b503eaa86e310a5db738");
    }
    // ---- text
    {
        const std::string u8 = "Dr\xc3\xa1ke \xe2\x82\xac \xf0\x9f\x8e\xae";   // a, euro sign, a game pad (4 bytes)
        const std::wstring w = ob_wide(u8.data(), u8.size());
        CHECK(w.size() == 9 && w[2] == 0xe1 && w[6] == 0x20ac && (uint32_t)w[8] == 0x1f3ae);
        CHECK(ob_utf8(w.data(), w.size()) == u8);
        CHECK(ob_wide("\xff" "a", 2) == std::wstring(L"\xfffd" L"a"));
        CHECK(ob_path(L"a\\b/c") == "a/b/c");
        wchar_t buf[16];
        CHECK(MultiByteToWideChar(CP_UTF8, 0, "abc", 3, nullptr, 0) == 3);
        CHECK(MultiByteToWideChar(CP_UTF8, 0, "abc", 3, buf, 16) == 3 && buf[0] == L'a' && buf[2] == L'c');
        char nb[16];
        CHECK(WideCharToMultiByte(CP_UTF8, 0, L"\x20ac", 1, nullptr, 0, nullptr, nullptr) == 3);
        CHECK(WideCharToMultiByte(CP_UTF8, 0, L"\x20ac", 1, nb, 2, nullptr, nullptr) == 0);   // does not fit
        setenv("OB_TEST_VAR", "w\xc3\xa9rt", 1);
        CHECK(GetEnvironmentVariableW(L"OB_TEST_VAR", buf, 16) == 4 && buf[1] == 0xe9 && buf[4] == 0);
        CHECK(GetEnvironmentVariableW(L"OB_TEST_VAR", buf, 4) == 5);   // too small: the size it needs
        CHECK(GetEnvironmentVariableW(L"OB_TEST_NOT_SET", buf, 16) == 0);
    }
    // ---- time
    {
        SYSTEMTIME s{2000, 1, 6, 1, 0, 0, 0, 0};   // 2000-01-01 00:00:00 UTC
        FILETIME f{};
        CHECK(SystemTimeToFileTime(&s, &f) && (((uint64_t)f.dwHighDateTime << 32) | f.dwLowDateTime) == 125911584000000000ull);
        s.wMonth = 13;
        CHECK(!SystemTimeToFileTime(&s, &f));
        SYSTEMTIME now{};
        GetSystemTime(&now);
        CHECK(now.wYear >= 2026 && now.wMonth >= 1 && now.wMonth <= 12);
        FILETIME a{}, b{};
        GetSystemTimeAsFileTime(&a);
        Sleep(20);
        GetSystemTimeAsFileTime(&b);
        const uint64_t ta = ((uint64_t)a.dwHighDateTime << 32) | a.dwLowDateTime, tb = ((uint64_t)b.dwHighDateTime << 32) | b.dwLowDateTime;
        CHECK(tb > ta && tb - ta >= 150000 && tb - ta < 50000000);
        const unsigned long long t0 = GetTickCount64();
        Sleep(30);
        CHECK(GetTickCount64() - t0 >= 29);
    }
    // ---- files
    char dir[] = "/tmp/ob_test_XXXXXX";
    CHECK(mkdtemp(dir) != nullptr);
    const std::wstring wd = ob_wide(dir, std::strlen(dir));
    {
        const std::wstring sub = wd + L"\\sub", p = sub + L"\\f.txt", q = sub + L"\\g.txt";
        CHECK(CreateDirectoryW(sub.c_str(), nullptr));
        HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(h != INVALID_HANDLE_VALUE);
        DWORD put = 0;
        CHECK(WriteFile(h, "hello", 5, &put, nullptr) && put == 5);
        CloseHandle(h);
        struct stat st{};
        CHECK(::stat(ob_path(p.c_str()).c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
        h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        LARGE_INTEGER size{};
        char got[8] = {};
        DWORD n = 0;
        CHECK(GetFileSizeEx(h, &size) && size.QuadPart == 5);
        CHECK(ReadFile(h, got, sizeof got, &n, nullptr) && n == 5 && std::memcmp(got, "hello", 5) == 0);
        CHECK(ReadFile(h, got, sizeof got, &n, nullptr) && n == 0);   // the end
        CloseHandle(h);
        CHECK(CreateFileW((sub + L"\\none").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr) == INVALID_HANDLE_VALUE);
        CHECK(MoveFileExW(p.c_str(), q.c_str(), MOVEFILE_REPLACE_EXISTING));
        FILE *f = _wfopen(p.c_str(), L"wb");
        CHECK(f != nullptr);
        if (f) std::fclose(f);
        CHECK(::stat(ob_path(p.c_str()).c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
        CHECK(DeleteFileW(p.c_str()) && DeleteFileW(q.c_str()) && !DeleteFileW(q.c_str()));
        ::rmdir(ob_path(sub.c_str()).c_str());
    }
    // ---- DPAPI stand-in, random
    {
        BYTE secret[] = {1, 2, 3, 0, 5};
        DATA_BLOB in{5, secret}, out{}, back{};
        CHECK(CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out) && out.cbData == OB_BLOB_MARK_N + 5);
        CHECK(CryptUnprotectData(&out, nullptr, nullptr, nullptr, nullptr, 0, &back) && back.cbData == 5 &&
              std::memcmp(back.pbData, secret, 5) == 0);
        LocalFree(out.pbData);
        LocalFree(back.pbData);
        BYTE made_up[] = {0, 0, 0};   // "dpapi:AAAA" in a settings file: not made here, refused
        DATA_BLOB foreign{3, made_up}, none{};
        CHECK(!CryptUnprotectData(&foreign, nullptr, nullptr, nullptr, nullptr, 0, &none));
        uint8_t r1[32] = {}, r2[32] = {};
        CHECK(BCryptGenRandom(nullptr, r1, 32, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0);
        CHECK(BCryptGenRandom(nullptr, r2, 32, BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0 && std::memcmp(r1, r2, 32) != 0);
    }
    // ---- instance lock: a second process cannot take it while this one holds it, and can once it is released
    {
        setenv("XDG_RUNTIME_DIR", dir, 1);
        HANDLE m = CreateMutexW(nullptr, FALSE, L"Local\\ob_test_instance");
        CHECK(m != nullptr && WaitForSingleObject(m, 0) == WAIT_OBJECT_0);
        auto other = [] {
            const pid_t pid = fork();
            if (pid == 0) {
                HANDLE o = CreateMutexW(nullptr, FALSE, L"Local\\ob_test_instance");
                _exit(o && WaitForSingleObject(o, 0) == WAIT_OBJECT_0 ? 0 : 1);
            }
            int status = 0;
            waitpid(pid, &status, 0);
            return WIFEXITED(status) ? WEXITSTATUS(status) : 2;
        };
        CHECK(other() == 1);
        CHECK(ReleaseMutex(m));
        CHECK(other() == 0);
        CloseHandle(m);
        ::unlink((std::string(dir) + "/Local_ob_test_instance-" + std::to_string(getuid()) + ".lock").c_str());
    }
    // ---- events (auto-reset)
    {
        HANDLE e = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        const unsigned long long t0 = GetTickCount64();
        CHECK(WaitForSingleObject(e, 50) == WAIT_TIMEOUT && GetTickCount64() - t0 >= 49);
        std::thread([e] { Sleep(20); SetEvent(e); }).detach();
        CHECK(WaitForSingleObject(e, 2000) == WAIT_OBJECT_0);
        CHECK(WaitForSingleObject(e, 0) == WAIT_TIMEOUT);   // reset by the wait
        SetEvent(e);
        CHECK(WaitForSingleObject(e, INFINITE) == WAIT_OBJECT_0);
        CloseHandle(e);
    }
    // ---- sockets
    {
        WSADATA wsa{};
        CHECK(WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
        SOCKET u = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        BOOL excl = TRUE;
        CHECK(setsockopt(u, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof excl) == 0);
        CHECK(bind(u, (sockaddr *)&a, sizeof a) == 0);
        int len = sizeof a;
        CHECK(getsockname(u, (sockaddr *)&a, &len) == 0 && len == (int)sizeof a && a.sin_port != 0);
        DWORD ms = 150;
        CHECK(setsockopt(u, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof ms) == 0);
        char b[16];
        unsigned long long t0 = GetTickCount64();
        CHECK(recvfrom(u, b, sizeof b, 0, nullptr, nullptr) < 0 && GetTickCount64() - t0 >= 140 && GetTickCount64() - t0 < 1000);
        CHECK(sendto(u, "x", 1, 0, (sockaddr *)&a, sizeof a) == 1);
        sockaddr_in from{};
        int fl = sizeof from;
        CHECK(recvfrom(u, b, sizeof b, 0, (sockaddr *)&from, &fl) == 1 && fl == (int)sizeof from && from.sin_port == a.sin_port);
        u_long nb = 1;
        CHECK(ioctlsocket(u, FIONBIO, &nb) == 0);
        CHECK(recvfrom(u, b, sizeof b, 0, nullptr, nullptr) < 0 && WSAGetLastError() == WSAEWOULDBLOCK);
        DWORD reset = FALSE, ret = 0;
        CHECK(WSAIoctl(u, _WSAIOW(IOC_VENDOR, 12), &reset, sizeof reset, nullptr, 0, &ret, nullptr, nullptr) == 0);
        closesocket(u);
        // TCP: a non-blocking connect to a listener (WSAEWOULDBLOCK, then writable through select), keep-alive values,
        // accept, the peer's close, a send after it (no SIGPIPE) and a refused connect
        SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        a.sin_port = 0;
        CHECK(bind(l, (sockaddr *)&a, sizeof a) == 0 && listen(l, 4) == 0);
        len = sizeof a;
        getsockname(l, (sockaddr *)&a, &len);
        SOCKET c = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        CHECK(ioctlsocket(c, FIONBIO, &nb) == 0);
        const int r = connect(c, (sockaddr *)&a, sizeof a);
        CHECK(r == 0 || WSAGetLastError() == WSAEWOULDBLOCK);
        fd_set w;
        FD_ZERO(&w);
        FD_SET(c, &w);
        timeval tv{2, 0};
        CHECK(select(0, nullptr, &w, nullptr, &tv) == 1);
        int err = 1, el = sizeof err;
        CHECK(getsockopt(c, SOL_SOCKET, SO_ERROR, (char *)&err, &el) == 0 && err == 0);
        nb = 0;
        ioctlsocket(c, FIONBIO, &nb);
        tcp_keepalive k{1, 60000, 10000};
        DWORD got = 0;
        CHECK(WSAIoctl(c, SIO_KEEPALIVE_VALS, &k, sizeof k, nullptr, 0, &got, nullptr, nullptr) == 0);
        int idle = 0, intvl = 0;
        socklen_t il = sizeof idle;
        ::getsockopt(c, IPPROTO_TCP, TCP_KEEPIDLE, &idle, &il);
        ::getsockopt(c, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, &il);
        CHECK(idle == 60 && intvl == 10);
        sockaddr_in pa{};
        int pl = sizeof pa;
        SOCKET s = accept(l, (sockaddr *)&pa, &pl);
        CHECK(s != INVALID_SOCKET && pl == (int)sizeof pa);
        CHECK(send(s, "hi", 2, 0) == 2 && recv(c, b, sizeof b, 0) == 2);
        CHECK(shutdown(s, SD_BOTH) == 0);
        closesocket(s);
        CHECK(recv(c, b, sizeof b, 0) == 0);
        bool sent_failed = false;
        for (int i = 0; i < 50 && !sent_failed; ++i) {   // the first send may still be taken; a later one fails, quietly
            sent_failed = send(c, "x", 1, 0) < 0;
            Sleep(5);
        }
        const int send_error = errno;
        if (!sent_failed || WSAGetLastError() != WSAECONNRESET)
            std::printf("send after the peer closed: failed %d, errno %d\n", sent_failed ? 1 : 0, send_error);
        CHECK(sent_failed && WSAGetLastError() == WSAECONNRESET);
        closesocket(c);
        closesocket(l);
        SOCKET d = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        CHECK(connect(d, (sockaddr *)&a, sizeof a) != 0 && WSAGetLastError() == WSAECONNREFUSED);
        closesocket(d);
    }
    // ---- the argument block
    {
        char a0[] = "prog", a1[] = "--fetch-game-data", a2[] = "C:\\x \xc3\xa9";
        char *argv[] = {a0, a1, a2, nullptr};
        int argc = 0;
        wchar_t **w = ob_wide_args(3, argv, &argc);
        CHECK(w && argc == 3 && std::wcscmp(w[1], L"--fetch-game-data") == 0 && std::wcscmp(w[2], L"C:\\x \xe9") == 0 && !w[3]);
        LocalFree(w);
    }
    ::rmdir(dir);
    std::printf("online_port: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
