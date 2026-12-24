// account_test.cpp: the whole way of an account from the website, without a real server or a browser: rpcn_client.cpp
// (here as native code) -> relay.cpp (started by build.sh) -> a small RPCN server in this program (TLS by OpenSSL, so
// that BearSSL does not test itself).
//
//   account_test <relay port> <strict relay port>    runs the tests (the strict relay runs without --allow-private)
//   account_test --serve <port>                      only the RPCN server, for trying the page by hand
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define closesocket close
using SOCKET = int;
#endif
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern "C" {
char *rpcn_input();
uint8_t *rpcn_net();
int rpcn_net_size(), rpcn_state(), rpcn_field(), rpcn_begin(int, int), rpcn_prepare(), rpcn_take();
void rpcn_feed(int), rpcn_closed();
const char *rpcn_message(), *rpcn_target();
uint32_t rpcn_protocol();
void rpcn_random(void *out, unsigned size) { RAND_bytes(static_cast<unsigned char *>(out), int(size)); }
}

static int g_failed;
static void check(bool ok, const std::string &what) {
    std::printf("%s %s\n", ok ? "ok    " : "FAILED", what.c_str());
    g_failed += !ok;
}
static sockaddr_in local(int port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(uint16_t(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return a;
}

// ---- the RPCN server ----
struct Request { int command = -1; std::vector<std::string> parts; };
static std::mutex g_lock;
static Request g_last;

static SSL_CTX *server_tls(bool rsa) {
    EVP_PKEY *key = rsa ? EVP_RSA_gen(2048) : EVP_EC_gen("P-256");
    X509 *cert = X509_new();
    ASN1_INTEGER_set(X509_get_serialNumber(cert), 1);
    X509_gmtime_adj(X509_getm_notBefore(cert), 0);
    X509_gmtime_adj(X509_getm_notAfter(cert), 86400);
    X509_set_pubkey(cert, key);
    X509_NAME *n = X509_NAME_new();
    X509_NAME_add_entry_by_txt(n, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char *>("test"), -1, -1, 0);
    X509_set_subject_name(cert, n);
    X509_set_issuer_name(cert, n);
    X509_NAME_free(n);
    X509_sign(cert, key, EVP_sha256());
    SSL_CTX *c = SSL_CTX_new(TLS_server_method());
    SSL_CTX_use_certificate(c, cert);
    SSL_CTX_use_PrivateKey(c, key);
    return c;
}
static bool read_all(SSL *s, uint8_t *to, int size) {
    for (int at = 0; at < size;) {
        const int n = SSL_read(s, to + at, size - at);
        if (n <= 0) return false;
        at += n;
    }
    return true;
}
static void send_packet(SSL *s, uint8_t type, uint16_t command, uint64_t id, const std::string &body) {
    std::string p(15, 0);
    const uint32_t size = uint32_t(15 + body.size());
    p[0] = char(type);
    std::memcpy(&p[1], &command, 2);
    std::memcpy(&p[3], &size, 4);
    std::memcpy(&p[7], &id, 8);
    p += body;
    SSL_write(s, p.data(), int(p.size()));
}
static void serve_one(SSL_CTX *tls, SOCKET sock) {
    SSL *s = SSL_new(tls);
    SSL_set_fd(s, int(sock));
    if (SSL_accept(s) == 1) {
        const uint32_t protocol = 34;
        send_packet(s, 3, 0, 0, std::string(reinterpret_cast<const char *>(&protocol), 4));
        uint8_t h[15];
        while (read_all(s, h, 15)) {
            uint16_t command;
            uint32_t size;
            uint64_t id;
            std::memcpy(&command, h + 1, 2);
            std::memcpy(&size, h + 3, 4);
            std::memcpy(&id, h + 7, 8);
            std::string body(size - 15, 0);
            if (!body.empty() && !read_all(s, reinterpret_cast<uint8_t *>(body.data()), int(body.size()))) break;
            if (command == 1) break;
            Request r;
            r.command = command;
            for (size_t at = 0, end; (end = body.find('\0', at)) != std::string::npos; at = end + 1)
                r.parts.push_back(body.substr(at, end - at));
            const std::string name = r.parts.empty() ? "" : r.parts[0];
            std::printf("       server: command %d for %s\n", command, name.c_str());
            { std::lock_guard<std::mutex> l(g_lock); g_last = r; }
            if (name == "silent") break;
            send_packet(s, 2, 7, 0, "a notice in between");
            send_packet(s, 1, command, id, std::string(1, name == "taken" ? 11 : name == "used_mail" ? 13 : name == "odd" ? 99 : 0));
        }
        SSL_shutdown(s);
    }
    SSL_free(s);
    closesocket(sock);
}
static int start_server(int port, bool rsa) {   // 0: any free port. Returns the port.
    SOCKET door = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a = local(port);
    socklen_t n = sizeof a;
    if (bind(door, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || listen(door, 8) != 0) return -1;
    getsockname(door, reinterpret_cast<sockaddr *>(&a), &n);
    std::thread([door, tls = server_tls(rsa)] {
        for (;;) {
            SOCKET s = accept(door, nullptr, nullptr);
            std::thread(serve_one, tls, s).detach();
        }
    }).detach();
    return ntohs(a.sin_port);
}
static int start_echo() {   // answers, but is no TLS server
    SOCKET door = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a = local(0);
    socklen_t n = sizeof a;
    bind(door, reinterpret_cast<sockaddr *>(&a), sizeof a);
    listen(door, 4);
    getsockname(door, reinterpret_cast<sockaddr *>(&a), &n);
    std::thread([door] {
        for (;;) {
            SOCKET s = accept(door, nullptr, nullptr);
            send(s, "220 mail\r\n", 10, 0);
            char b[2048];
            recv(s, b, sizeof b, 0);
            closesocket(s);
        }
    }).detach();
    return ntohs(a.sin_port);
}

// ---- the page's part: a WebSocket to the relay ----
struct Page {
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
    std::string status;
    Page(int relay, const std::string &origin, const std::string &more = "") {
        sockaddr_in a = local(relay);
        connect(s, reinterpret_cast<sockaddr *>(&a), sizeof a);
        put("GET / HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nOrigin: " + origin + "\r\n" + more + "\r\n");
        char c;
        while (status.find("\r\n\r\n") == std::string::npos && recv(s, &c, 1, 0) == 1) status += c;
    }
    ~Page() { closesocket(s); }
    void put(const std::string &b) { send(s, b.data(), int(b.size()), 0); }
    void frame(int kind, const std::string &data) {
        std::string f(1, char(0x80 | kind));
        if (data.size() < 126) f += char(0x80 | data.size());
        else { f += char(0x80 | 126); f += char(data.size() >> 8); f += char(data.size()); }
        const char mask[4] = {1, 2, 3, 4};
        f.append(mask, 4);
        for (size_t i = 0; i < data.size(); i++) f += char(data[i] ^ mask[i & 3]);
        put(f);
    }
    bool exactly(std::string &to, size_t size) {
        to.resize(size);
        for (size_t at = 0; at < size;) {
            const int n = int(recv(s, &to[at], int(size - at), 0));
            if (n <= 0) return false;
            at += size_t(n);
        }
        return true;
    }
    bool next(std::string &data) {
        std::string h;
        if (!exactly(h, 2) || (h[0] & 15) == 8) return false;
        size_t size = uint8_t(h[1]);
        if (size == 126) { if (!exactly(h, 2)) return false; size = size_t(uint8_t(h[0])) << 8 | uint8_t(h[1]); }
        return exactly(data, size);
    }
};

static const std::string ORIGIN = "https://uc-resurrected.github.io";
static bool begin(int op, const std::vector<std::string> &fields) {
    std::string b;
    for (const auto &f : fields) b += f + '\0';
    std::memcpy(rpcn_input(), b.data(), b.size());
    return rpcn_begin(op, int(b.size()));
}
// As the page's worker does it. Returns the relay's word ("ok" or why not).
static std::string run(int relay) {
    if (!rpcn_prepare()) return "prepare";
    Page page(relay, ORIGIN);
    page.frame(1, rpcn_target());
    std::string word, data;
    if (!page.next(word) || word != "ok") return word;
    auto flush = [&] {
        for (int n; (n = rpcn_take()) > 0;) page.frame(2, std::string(reinterpret_cast<char *>(rpcn_net()), size_t(n)));
    };
    flush();
    while (rpcn_state() == 0) {
        if (!page.next(data)) { rpcn_closed(); break; }
        for (size_t at = 0; at < data.size(); at += 700) {   // in small pieces
            const size_t n = std::min<size_t>(700, data.size() - at);
            std::memcpy(rpcn_net(), data.data() + at, n);
            rpcn_feed(int(n));
        }
        flush();
    }
    return word;
}
static bool says(const char *text) { return std::strstr(rpcn_message(), text) != nullptr; }

int main(int argc, char **argv) {
#ifdef _WIN32
    WSADATA d;
    WSAStartup(MAKEWORD(2, 2), &d);
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc == 3 && std::string(argv[1]) == "--serve") {
        if (start_server(std::atoi(argv[2]), true) < 0) return 1;
        std::printf("RPCN test server on 127.0.0.1:%s (names: taken, used_mail, odd, silent)\n", argv[2]);
        for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
    }
    if (argc != 3) return 2;
    const int relay = std::atoi(argv[1]), strict = std::atoi(argv[2]);
    const std::string rsa = "127.0.0.1:" + std::to_string(start_server(0, true)),
                      ec = "127.0.0.1:" + std::to_string(start_server(0, false)),
                      echo = "127.0.0.1:" + std::to_string(start_echo());
    const std::string pw = "p\xc3\xa4ss word 1";

    // the fields
    struct { int field; std::vector<std::string> f; const char *what; } bad[] = {
        {1, {"", "Nate", pw, pw, "a@b.co"}, "no server"},
        {1, {"localhost", "Nate", pw, pw, "a@b.co"}, "server without a dot"},
        {1, {"rpcn.example.com:22", "Nate", pw, pw, "a@b.co"}, "low port"},
        {1, {"rpcn.example.com:70000", "Nate", pw, pw, "a@b.co"}, "port too high"},
        {1, {"a.b/c", "Nate", pw, pw, "a@b.co"}, "odd character in the server"},
        {2, {"rpcn.example.com", "ab", pw, pw, "a@b.co"}, "name too short"},
        {2, {"rpcn.example.com", "abcdefghijklmnopq", pw, pw, "a@b.co"}, "name too long"},
        {2, {"rpcn.example.com", "na te", pw, pw, "a@b.co"}, "space in the name"},
        {3, {"rpcn.example.com", "Nate", "12345", "12345", "a@b.co"}, "password too short"},
        {3, {"rpcn.example.com", "Nate", std::string(65, 'x'), std::string(65, 'x'), "a@b.co"}, "password too long"},
        {4, {"rpcn.example.com", "Nate", pw, pw + "x", "a@b.co"}, "passwords differ"},
        {5, {"rpcn.example.com", "Nate", pw, pw, "a@b"}, "email without a dot"},
        {5, {"rpcn.example.com", "Nate", pw, pw, "a@@b.co"}, "email with two @"},
        {5, {"rpcn.example.com", "Nate", pw, pw, "a@b."}, "email that ends with a dot"},
        {5, {"rpcn.example.com", "Nate", pw, pw, "a b@c.de"}, "space in the email"}};
    for (const auto &b : bad) check(!begin(1, b.f) && rpcn_field() == b.field && *rpcn_message(), std::string("refused: ") + b.what);
    check(begin(1, {"rpcn.example.com", "Nate", pw, pw, "a@b.co"}) && std::string(rpcn_target()) == "rpcn.example.com:31313",
          "the usual port is added");

    // a server is recognized
    for (const auto &server : {rsa, ec}) {
        begin(0, {server, "", "", "", ""});
        run(relay);
        check(rpcn_state() == 1 && rpcn_protocol() == 34, "server check, " + std::string(server == rsa ? "RSA" : "EC") + " certificate");
    }
    // an account is created, with exactly what RPCS3 would send
    for (const std::string &password : {pw, std::string(64, 'z')}) {
        begin(1, {rsa, "Nate_D-1", password, password, "nate@example.com"});
        run(relay);
        check(rpcn_state() == 1 && says("Account created"), "account created");
        unsigned char key[32];
        static const char salt[] = "No matter where you go, everybody's connected.";
        PKCS5_PBKDF2_HMAC(password.data(), int(password.size()), reinterpret_cast<const unsigned char *>(salt), sizeof salt - 1,
                          200000, EVP_sha3_256(), 32, key);
        std::string hex;
        for (unsigned char k : key) { char t[3]; std::snprintf(t, sizeof t, "%02X", k); hex += t; }
        std::lock_guard<std::mutex> l(g_lock);
        check(g_last.command == 2 && g_last.parts == std::vector<std::string>{"Nate_D-1", hex, "Nate_D-1",
              "https://rpcs3.net/cdn/netplay/DefaultAvatar.png", "nate@example.com"}, "the server got the right fields");
    }
    begin(2, {ec, "Nate", pw, "", ""});
    run(relay);
    { std::lock_guard<std::mutex> l(g_lock);
      check(rpcn_state() == 1 && g_last.command == 4 && g_last.parts.size() == 2, "token emailed again"); }
    // refusals
    begin(1, {rsa, "taken", pw, pw, "a@b.co"});
    run(relay);
    check(rpcn_state() == 2 && rpcn_field() == 2 && says("already taken"), "a taken name");
    begin(1, {rsa, "used_mail", pw, pw, "a@b.co"});
    run(relay);
    check(rpcn_state() == 2 && rpcn_field() == 5, "a used email address");
    begin(1, {rsa, "odd", pw, pw, "a@b.co"});
    run(relay);
    check(rpcn_state() == 2 && says("error 99"), "an unknown error number");
    begin(1, {rsa, "silent", pw, pw, "a@b.co"});
    run(relay);
    check(rpcn_state() == 2 && says("may exist already"), "the server leaves without an answer");

    // the relay's limits
    begin(0, {echo, "", "", "", ""});
    run(relay);
    check(rpcn_state() == 2, "a server without TLS is cut off");
    begin(0, {rsa, "", "", "", ""});
    check(run(strict).find("not a server address") != std::string::npos, "private addresses are closed");
    for (const char *host : {"10.1.2.3", "172.31.0.1", "192.168.1.1", "169.254.169.254", "100.64.0.1", "0.0.0.0", "224.0.0.1"}) {
        Page p(strict, ORIGIN);
        p.frame(1, std::string(host) + ":31313");
        std::string word;
        check(p.next(word) && word.find("not a server address") != std::string::npos, std::string("closed: ") + host);
    }
    { Page p(strict, ORIGIN); p.frame(1, "rpcn.example.com:25"); std::string word;
      check(p.next(word) && word.find("not a server address") != std::string::npos, "low ports are closed"); }
    { Page p(relay, "https://example.com"); check(p.status.find("403") != std::string::npos, "another website is refused"); }
    { Page p(relay, ORIGIN);
      check(p.status.find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos, "the WebSocket answer of RFC 6455");
      p.frame(1, rsa); std::string word; p.next(word); p.frame(2, "GET / HTTP/1.1\r\n\r\n");
      check(!p.next(word), "a visitor without TLS is cut off"); }
    bool limited = false;
    for (int i = 0; i < 6 && !limited; i++) {
        Page p(strict, ORIGIN);
        p.frame(1, "10.0.0.1:31313");
        std::string word;
        p.next(word);
        limited = word.find("Too many") != std::string::npos;
    }
    check(limited, "too many tries are stopped");
    { Page p(strict, ORIGIN, "X-Forwarded-For: 192.0.2.1, 192.0.2.2\r\n");
      p.frame(1, "10.0.0.1:31313");
      std::string word;
      check(p.next(word) && word.find("Too many") == std::string::npos, "another visitor behind the same proxy is not"); }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed != 0;
}
