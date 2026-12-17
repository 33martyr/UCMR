// ticket_check_test.cpp - Uncharted 2's ticket check (fetch_data_u2.cpp), with no server on the network:
//   ticket_check_test [net-patch9.bin]
// A small server list made here names a UDP port on this PC. The ticket goes there and the answer counts: a port that
// answers once, a port that answers only the third send, and a port that never answers (every send of the ticket is
// the same bytes). With a downloaded net-patch9.bin it also reads that file's ticket-check port (printed; the address
// is not).
#include "../fetch_data_u2.cpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

namespace {

int failures = 0;
void check(bool ok, const char *what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

void put32(std::string &d, size_t at, uint32_t v) {
    if (d.size() < at + 4) d.resize(at + 4, '\0');
    for (int i = 0; i < 4; i++) d[at + i] = (char)(v >> (24 - 8 * i));
}

// a DC module with one other symbol and the server list: {host, port} pairs, the third (+0x10) the ticket check's
std::string server_list(const char *host, uint32_t port) {
    std::string d = "DC00";
    d.resize(0x18, '\0');
    put32(d, 0x10, 0x18);              // root
    put32(d, 0x18 + 4, 2);             // two symbols
    put32(d, 0x18 + 8, 0x12345678);    // another one first
    put32(d, 0x18 + 12, 0);
    put32(d, 0x18 + 16, SERVER_LIST_SID);
    put32(d, 0x18 + 20, 0x40);
    put32(d, 0x40 + 0x10, 0x80);
    put32(d, 0x40 + 0x14, port);
    d.resize(0x80, '\0');
    d += host;
    d += '\0';
    return d;
}

// a UDP port on this PC that answers the n-th datagram (0: never); counts what it got and whether each was the ticket
struct Gate {
    SOCKET s = INVALID_SOCKET;
    uint16_t port = 0;
    std::atomic<int> got{0}, wrong{0};
    std::atomic<bool> stop{false};
    std::thread t;
    Gate(int answer_at, const std::string &ticket) {
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s, (sockaddr *)&a, sizeof a);
        socklen_t n = sizeof a;
        getsockname(s, (sockaddr *)&a, &n);
        port = ntohs(a.sin_port);
        t = std::thread([this, answer_at, ticket] {
            for (;;) {
                char b[2048];
                sockaddr_in from{};
                socklen_t fl = sizeof from;
                const int r = recvfrom(s, b, sizeof b, 0, (sockaddr *)&from, &fl);
                if (r < 0 || stop) return;
                if (std::string(b, (size_t)r) != ticket) wrong++;
                if (++got == answer_at) {
                    const std::string reply(272, 'r');
                    sendto(s, reply.data(), (int)reply.size(), 0, (sockaddr *)&from, fl);
                }
            }
        });
    }
    ~Gate() {   // a datagram of its own wakes the reader (closing the socket does not, on Linux)
        stop = true;
        SOCKET k = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = htons(port);
        sendto(k, "x", 1, 0, (sockaddr *)&a, sizeof a);
        t.join();
        closesocket(k);
        closesocket(s);
    }
};

}  // namespace

int main(int argc, char **argv) {
    WSADATA w;
    WSAStartup(MAKEWORD(2, 2), &w);
    const std::string ticket = std::string("\x21\x01\x00\x00", 4) + std::string(244, 't');

    std::string host;
    uint16_t port = 0;
    check(ticket_address(server_list("127.0.0.1", 3233), host, port) && host == "127.0.0.1" && port == 3233,
          "the list's third pair is the ticket check's address");
    check(!ticket_address(server_list("127.0.0.1", 3233).substr(0, 0x50), host, port), "a cut-off list names none");
    check(!ticket_address(server_list("127.0.0.1", 0), host, port), "port 0 is no address");
    check(!ticket_address(server_list("127.0.0.1", 70000), host, port), "a port above 65535 is no address");
    check(!ticket_address("DC00" + std::string(0x40, '\0'), host, port), "a module without the list names none");

    const uint32_t lo = htonl(INADDR_LOOPBACK);
    {
        Gate g(1, ticket);
        check(send_ticket(lo, g.port, ticket) && g.got == 1 && !g.wrong, "an answering check: one send, answered");
    }
    {
        Gate g(3, ticket);
        check(send_ticket(lo, g.port, ticket) && g.got == 3 && !g.wrong, "answered at the third send: sent again until then");
    }
    {
        Gate g(0, ticket);
        const auto t0 = std::chrono::steady_clock::now();
        const bool answered = send_ticket(lo, g.port, ticket);
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        check(!answered && g.got == TICKET_TRIES && !g.wrong, "a silent check: every try sent, unanswered");
        std::printf("     the silent check took %.1f s\n", s);
    }

    if (argc > 1) {
        std::string dc;
        const std::string p = argv[1];
        const bool read = read_file(std::wstring(p.begin(), p.end()), dc);
        check(read && ticket_address(dc, host, port), "the downloaded net-patch9.bin names a ticket check");
        if (read) std::printf("     its port: %u\n", port);
    }
    WSACleanup();
    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
