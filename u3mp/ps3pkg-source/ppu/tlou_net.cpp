// tlou_net.cpp - The Last of Us: the game's own connections, all of which end here (see tlou.h).
//
// - Names: every name of a server has one address, ours. The game's web client asks DNS servers itself (UDP port 53);
//   its questions are answered on the spot.
// - Services: the game greets with a name, then sealed frames go both ways (gow3_pc/src/tlou/net_frame.h). Their key is
//   in the game's own data; the first frame shows which 16 bytes it is.
// - Web servers: the online settings (a file of the game's own update that the package maker put into USRDIR/ucmr) and the
//   player's profile, kept in USRDIR/ucmr. Every other file is missing.
// - The session server: tlou_rooms.cpp.
#include "tlou.h"

#include "../../../gow3_pc/src/tlou/net_frame.h"
#include "np_common.h"

namespace tlou {

rt::Lock lock;

// ============================================================================================ bytes
bool Bytes::add(const void *d, uint32_t n) {
    if (n > room - size) {
        uint32_t want = room ? room : 256;
        while (want - size < n) want *= 2;
        uint8_t *p = (uint8_t *)rt::alloc(want);
        if (!p) return false;
        if (size) rt::mem_copy(p, data, size);
        rt::release(data);
        data = p;
        room = want;
    }
    if (n) rt::mem_copy(data + size, d, n);
    size += n;
    return true;
}
void Bytes::drop(uint32_t n) {
    if (n >= size) return clear();
    size -= n;
    for (uint32_t i = 0; i < size; i++) data[i] = data[i + n];
}
void Bytes::clear() {
    rt::release(data);
    data = nullptr;
    size = room = 0;
}

namespace {

enum : int32_t { E_BADF = 9, E_MFILE = 24, E_WOULDBLOCK = 35, E_NOBUFS = 55, E_NOTCONN = 57, E_REFUSED = 61 };
constexpr uint32_t SERVER = 10u << 24 | 78u << 16 | 1;
constexpr uint16_t DNS_PORT = 53, SECURE_WEB_PORT = 443;

enum class Kind : uint8_t { NEW, SERVICE, SESSIONS, WEB };
struct Service {
    char name[32];
    uint32_t from_game, to_game;   // the number of the next frame each way
};
struct Web {
    uint32_t body_left;            // of the request being read
    bool storing, stored;          // its body is a file: goes to `file`.new first; every byte of it got there
    bool close;                    // after the answer
    char file[160];                // the file being sent or stored
    uint64_t at, left;             // the part of it still to send
};
struct Socket {
    bool used, connected, non_blocking;
    int32_t type;
    uint64_t receive_us;           // 0 = for ever
    uint32_t ip;                   // where it is connected to
    uint16_t port;
    Kind kind;
    Connection c;                  // (UDP: `out` holds the answers, each {u16 length, u32 address, u16 port, bytes})
    Service service;
    Web web;
};
Socket g_s[FDS];
constexpr uint32_t ANSWER_HEAD = 8;

Socket *at(int32_t fd) {
    if (fd < FIRST_FD || fd >= FIRST_FD + FDS) return nullptr;
    Socket *s = &g_s[fd - FIRST_FD];
    return s->used ? s : nullptr;
}
void say(Socket &s, const void *d, uint32_t n) { if (!s.c.out.add(d, n)) s.c.ended = true; }

// ============================================================================================ names
// An answer to a DNS question: the name's address is SERVER (nothing for other kinds of record).
void answer_dns(Socket &s, const uint8_t *q, uint32_t n, uint32_t ip) {
    uint32_t end = 12;
    while (end < n && q[end]) end += 1u + q[end];
    end += 5;   // the zero, type, class
    if (n < 12 || end > n || end > 300 || rt::get_be16(q + 4) != 1) return;
    const bool address = rt::get_be16(q + end - 4) == 1;
    uint8_t a[ANSWER_HEAD + 300 + 16];
    uint8_t *m = a + ANSWER_HEAD;
    rt::mem_copy(m, q, end);
    rt::put_be16(m + 2, 0x8180);   // an answer, recursion available
    rt::put_be16(m + 6, address);
    rt::put_be32(m + 8, 0);
    uint32_t k = end;
    if (address) {
        rt::put_be16(m + k, 0xc00c);   // the name in the question
        rt::put_be16(m + k + 2, 1);
        rt::put_be16(m + k + 4, 1);
        rt::put_be32(m + k + 6, 3600);
        rt::put_be16(m + k + 10, 4);
        rt::put_be32(m + k + 12, SERVER);
        k += 16;
    }
    rt::put_be16(a, (uint16_t)k);
    rt::put_be32(a + 2, ip);
    rt::put_be16(a + 6, DNS_PORT);
    say(s, a, ANSWER_HEAD + k);
}

// ============================================================================================ services
const uint8_t *g_key, *g_area;
uint32_t g_area_size;

const uint8_t *key_in(const uint8_t *first, uint32_t size, const uint8_t *frame, uint32_t n, uint32_t counter, uint8_t *scratch) {
    // from the end: a program's constants are behind its code
    for (uint32_t i = size / 16; i-- > 0;) {
        const uint8_t *k = first + 16 * i;
        uint32_t same = 1;
        while (same < 16 && k[same] == k[0]) same++;
        if (same < 16 && NetFrame::open(frame, n, counter, k, scratch) >= 0) return k;
    }
    return nullptr;
}
void find_key(const uint8_t *frame, uint32_t n, uint32_t counter, uint8_t *scratch) {
    if (g_area) {
        g_key = key_in(g_area, g_area_size, frame, n, counter, scratch);
    } else {   // the segments of the game's program, from its ELF header (mapped at the start of the first one)
        const uint8_t *elf = (const uint8_t *)rt::ptr(0x10000);
        const uint8_t *ph = elf + rt::get_be64(elf + 0x20);
        for (uint32_t i = 0; i < 2 && !g_key; i++, ph += 56) {
            if (rt::get_be32(ph) != 1) continue;
            const uint8_t *p = (const uint8_t *)rt::ptr(((uint32_t)rt::get_be64(ph + 0x10) + 15) & ~15u);
            g_key = key_in(p, (uint32_t)rt::get_be64(ph + 0x20) & ~15u, frame, n, counter, scratch);
        }
    }
    if (!g_key) rt::log("tlou: services: the key was not found");
}
void seal(Socket &s, const char *text) {
    uint8_t frame[64];
    const uint32_t n = (uint32_t)rt::str_len(text);
    NetFrame::seal(frame, (const uint8_t *)text, n, s.service.to_game++, g_key);
    say(s, frame, (uint32_t)NetFrame::sealed_length(n));
}
void answer_service(Socket &s, const uint8_t *request, uint32_t n) {
    const bool sign_in = !rt::str_cmp(s.service.name, "ticket-server"), report = !rt::str_cmp(s.service.name, "report-server");
    char command[24] = "";   // for the log: the first word
    uint32_t i = 0, k = 0;
    while (!sign_in && i < n && !(request[i] >= 'a' && request[i] <= 'z')) i++;
    while (!sign_in && i < n && request[i] > ' ' && request[i] < 0x7f && k + 1 < sizeof command) command[k++] = (char)request[i++];
    command[k] = 0;
    rt::log("tlou: %s: %s", s.service.name, sign_in ? "accepted" : command);
    seal(s, sign_in ? "ok" : report ? "-" : "-\n");   // signed in; not banned; no such list
    if (!sign_in && !report) s.c.ended = true;
}
void service_input(Socket &s) {
    constexpr uint32_t HELLO = 0x58, NAME = 0x18, OUR_NUMBER = 0x55434d52;
    Bytes &in = s.c.in;
    if (!s.service.name[0]) {
        if (in.size < HELLO) return;
        in.data[HELLO - 1] = 0;
        rt::str_copy(s.service.name, sizeof s.service.name, (const char *)in.data + NAME);
        if (!s.service.name[0]) rt::str_copy(s.service.name, sizeof s.service.name, "?");
        s.service.to_game = rt::get_be32(in.data + 4);
        s.service.from_game = OUR_NUMBER;
        in.drop(HELLO);
        uint8_t hello[8] = {0x22};
        rt::put_be32(hello + 4, OUR_NUMBER);
        say(s, hello, sizeof hello);
    }
    while (!s.c.ended && in.size >= NetFrame::kHeader) {
        const uint32_t n = (uint32_t)NetFrame::length(in.data);
        if (n && in.size < n) return;
        int64_t got = -1;
        uint8_t *text = n ? (uint8_t *)rt::alloc(n) : nullptr;
        if (text) {
            if (!g_key) find_key(in.data, n, s.service.from_game, text);
            if (g_key) got = NetFrame::open(in.data, n, s.service.from_game++, g_key, text);
        }
        if (got >= 0) {
            in.drop(n);
            answer_service(s, text, (uint32_t)got);
        } else {
            rt::log("tlou: %s: a frame that does not open", s.service.name);
            s.c.ended = true;
        }
        rt::release(text);
    }
}

// ============================================================================================ files
constexpr uint32_t CHUNK = 16 * 1024;

// The same bytes in both? / copies one to the other, a piece at a time (our memory is small).
bool files_equal(const char *a, const char *b, uint8_t *two_chunks) {
    for (uint64_t at = 0;; at += CHUNK) {
        const int32_t n = rt::file_read_at(a, at, two_chunks, CHUNK), k = rt::file_read_at(b, at, two_chunks + CHUNK, CHUNK);
        if (n < 0 || n != k || rt::mem_cmp(two_chunks, two_chunks + CHUNK, (uint32_t)n)) return false;
        if ((uint32_t)n < CHUNK) return true;
    }
}
bool file_copy(const char *from, const char *to, uint8_t *chunk) {
    for (uint64_t at = 0;; at += CHUNK) {
        const int32_t n = rt::file_read_at(from, at, chunk, CHUNK);
        if (n < 0 || !(at ? rt::file_append(to, chunk, (uint32_t)n) : rt::file_write(to, chunk, (uint32_t)n))) return false;
        if ((uint32_t)n < CHUNK) return true;
    }
}
bool put_in_place(const char *from, const char *to) {
    uint8_t *mem = (uint8_t *)rt::alloc(2 * CHUNK);
    const bool ok = mem && (files_equal(from, to, mem) || (file_copy(from, to, mem) && files_equal(from, to, mem)));
    rt::release(mem);
    return ok;
}

// The game keeps the online settings it has downloaded in its data folder and loads them from there when the server's
// date is the file's. So the package's copy goes to that place and the server gives the file's date. The folder is named
// after the disc version of the region.
bool settings_ready(int64_t *changed, uint64_t *size) {
    static const char *const discs[][2] = {{"BCES01584", "BCES01585"}, {"NPUA80960", "BCUS98174"}, {"NPEA00435", "BCES01585"},
                                           {"NPJA00096", "BCJS37010"}, {"NPHA80243", "BCAS20270"}};
    char title[11] = {}, from[160], to[96];
    rt::mem_copy(title, rt::config().title_id, sizeof rt::config().title_id);
    for (const auto &disc : discs) if (!rt::str_cmp(title, disc[0])) rt::str_copy(title, sizeof title, disc[1]);
    rt::snprintf(from, sizeof from, "%s/ucmr/net10.bin", rt::usrdir());
    rt::snprintf(to, sizeof to, "/dev_hdd0/game/%sDATA2/USRDIR/net10.bin", title);
    static bool placed;
    if (!placed) {
        placed = put_in_place(from, to);
        rt::log("tlou: online settings: %s", placed ? "in place" : "could not be written to the game's data folder");
    }
    return placed && rt::file_stat(to, size, changed);
}

// ============================================================================================ web servers
// "Sun, 06 Nov 1994 08:49:37 GMT"
void web_date(int64_t t, char out[32]) {
    static const char days[] = "ThuFriSatSunMonTueWed", months[] = "MarAprMayJunJulAugSepOctNovDecJanFeb";
    if (t < 0) t = 0;
    const uint32_t day = (uint32_t)(t / 86400), second = (uint32_t)(t % 86400);
    // years that start in March, so that a leap day is a year's last
    const uint32_t z = day + 719468, era = z / 146097, doe = z % 146097;
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), month = (5 * doy + 2) / 153;
    const uint32_t mday = doy - (153 * month + 2) / 5 + 1, year = era * 400 + yoe + (month >= 10);
    char d[4] = {}, m[4] = {};
    rt::mem_copy(d, days + 3 * (day % 7), 3);
    rt::mem_copy(m, months + 3 * month, 3);
    rt::snprintf(out, 32, "%s, %02u %s %04u %02u:%02u:%02u GMT", d, mday, m, year, second / 3600, second / 60 % 60, second % 60);
}
void web_answer(Socket &s, const char *status, uint64_t size, const int64_t *changed) {
    char head[256], date[32], line[64] = "";
    if (changed) {
        web_date(*changed, date);
        rt::snprintf(line, sizeof line, "Last-Modified: %s\r\n", date);
    }
    rt::snprintf(head, sizeof head, "HTTP/1.1 %s\r\nContent-Length: %llu\r\n%sConnection: %s\r\n\r\n", status,
                 (unsigned long long)size, line, s.web.close ? "close" : "keep-alive");
    say(s, head, (uint32_t)rt::str_len(head));
}
char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
bool starts(const char *p, const char *end, const char *with) {   // `with` in lower case
    for (; *with; p++, with++) if (p == end || lower(*p) != *with) return false;
    return true;
}
const char *find(const char *p, const char *end, const char *what) {
    for (; p < end; p++) if (starts(p, end, what)) return p;
    return nullptr;
}
// The value of a header line; the header starts at p, its name in lower case with the colon.
const char *header(const char *p, const char *end, const char *name) {
    while ((p = find(p, end, "\r\n")) != nullptr) {
        p += 2;
        if (!starts(p, end, name)) continue;
        p += rt::str_len(name);
        while (p < end && *p == ' ') p++;
        return p;
    }
    return nullptr;
}
// The place of the player's profile file in USRDIR/ucmr: the address behind ".../profiles/" or ".../userdata/".
bool profile_file(const char *path, const char *end, char *out, uint32_t cap) {
    const char *p = find(path, end, "/profiles/");
    if (!p) p = find(path, end, "/userdata/");
    if (!p) return false;
    p += 10;
    int n = rt::snprintf(out, cap, "%s/ucmr/tlou-", rt::usrdir());
    if (n < 0 || (uint32_t)n >= cap) return false;
    for (; p < end && *p != '?' && (uint32_t)n + 5 < cap; p++) {
        const char c = lower(*p);
        out[n++] = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ? *p : '_';
    }
    out[n] = 0;
    return true;
}
void new_name(const Socket &s, char out[176]) { rt::snprintf(out, 176, "%s.new", s.web.file); }

void web_finish(Socket &s) {   // the request's body is complete
    if (s.web.storing) {
        char fresh[176];
        new_name(s, fresh);
        s.web.storing = false;
        const bool ok = s.web.stored && put_in_place(fresh, s.web.file);
        rt::log("tlou: profile: %s", ok ? "saved" : "could not be saved");
        web_answer(s, ok ? "200 OK" : "500 Internal Server Error", 0, nullptr);
    } else {
        web_answer(s, "200 OK", 0, nullptr);
    }
    if (s.web.close) s.c.ended = true;
}
void web_request(Socket &s, const char *p, const char *end) {   // p..end: request line and headers
    Web &w = s.web;
    const char *method = p;
    while (p < end && *p != ' ') p++;
    const char *path = p < end ? p + 1 : p, *path_end = path;
    while (path_end < end && *path_end != ' ' && *path_end != '\r') path_end++;
    const char *v = header(path, end, "connection:");
    w.close = v && starts(v, end, "close");
    w.body_left = 0;
    v = header(path, end, "content-length:");
    while (v && v < end && *v >= '0' && *v <= '9' && w.body_left < 100000000) w.body_left = w.body_left * 10 + (uint32_t)(*v++ - '0');
    const bool get = starts(method, end, "get "), head = starts(method, end, "head "), put = starts(method, end, "put ");
    const bool profile = profile_file(path, path_end, w.file, sizeof w.file);
    if (get || head) {
        uint64_t size = 0;
        int64_t changed = 0;
        const bool settings = find(path, path_end, "/net10.bin");
        const bool ok = settings ? head && settings_ready(&changed, &size) : profile && rt::file_stat(w.file, &size, &changed);
        if (!settings) rt::log("tlou: %s: %s", profile ? "profile" : "web file", ok ? "sent" : "none here");
        web_answer(s, ok ? "200 OK" : "404 Not Found", ok ? size : 0, ok ? &changed : nullptr);
        w.at = 0;
        w.left = ok && get ? size : 0;
        w.body_left = 0;
        if (w.close && !w.left) s.c.ended = true;
        return;
    }
    v = header(path, end, "expect:");
    if (v && starts(v, end, "100-continue")) {
        static const char go_on[] = "HTTP/1.1 100 Continue\r\n\r\n";
        say(s, go_on, sizeof go_on - 1);
    }
    w.storing = put && profile;
    w.stored = w.storing;
    if (w.storing) {
        char fresh[176];
        new_name(s, fresh);
        w.stored = rt::file_write(fresh, "", 0);
    }
    if (!w.body_left) web_finish(s);
}
void web_input(Socket &s) {
    Bytes &in = s.c.in;
    while (!s.c.ended && !s.web.left && in.size) {
        if (s.web.body_left) {
            const uint32_t n = in.size < s.web.body_left ? in.size : s.web.body_left;
            if (s.web.storing && s.web.stored) {
                char fresh[176];
                new_name(s, fresh);
                s.web.stored = rt::file_append(fresh, in.data, n);
            }
            in.drop(n);
            s.web.body_left -= n;
            if (!s.web.body_left) web_finish(s);
            continue;
        }
        const char *p = (const char *)in.data, *end = find(p, p + in.size, "\r\n\r\n");
        if (!end) {
            if (in.size > 16 * 1024) s.c.ended = true;
            return;
        }
        web_request(s, p, end + 2);
        in.drop((uint32_t)(end + 4 - p));
    }
}
// The next piece of a file being sent.
void web_refill(Socket &s) {
    Web &w = s.web;
    if (s.c.out.size || !w.left) return;
    uint8_t *mem = (uint8_t *)rt::alloc(CHUNK);
    const uint32_t want = w.left < CHUNK ? (uint32_t)w.left : CHUNK;
    const int32_t n = mem ? rt::file_read_at(w.file, w.at, mem, want) : -1;
    if (n <= 0) {
        s.c.ended = true;
        w.left = 0;
    } else {
        say(s, mem, (uint32_t)n);
        w.at += (uint32_t)n;
        w.left -= (uint32_t)n;
    }
    rt::release(mem);
    if (w.left) return;
    if (w.close) s.c.ended = true;
    else web_input(s);   // what came in meanwhile
}

// ============================================================================================ any stream
void stream_input(Socket &s) {
    const Bytes &in = s.c.in;
    if (s.kind == Kind::NEW) {
        if (!in.size) return;
        if (in.data[0] == 0x11) s.kind = Kind::SERVICE;
        else if (in.size < 4) return;
        else if (rt::get_be32(in.data) == 0x12d) s.kind = Kind::SESSIONS;
        else if (in.data[0] >= 'A' && in.data[0] <= 'Z' && in.data[1] >= 'A' && in.data[1] <= 'Z') s.kind = Kind::WEB;
        else {
            rt::log("tlou: a server we do not have (%08x)", rt::get_be32(in.data));
            s.c.ended = true;
            return;
        }
    }
    if (s.kind == Kind::SERVICE) service_input(s);
    else if (s.kind == Kind::SESSIONS) rooms_input(s.c);
    else web_input(s);
}
bool can_read(const Socket &s) { return s.c.out.size || s.web.left || s.c.ended; }

}  // namespace

uint32_t server_address() { return SERVER; }
void key_area(const uint8_t *first, uint32_t size) { g_key = nullptr; g_area = first; g_area_size = size; }

// ============================================================================================ sockets
int32_t net_open(int32_t type) {
    rt::Guard l(lock);
    for (int32_t i = 0; i < FDS; i++) {
        Socket &s = g_s[i];
        if (s.used) continue;
        rt::mem_set(&s, 0, sizeof s);
        s.used = true;
        s.type = type;
        return FIRST_FD + i;
    }
    return -E_MFILE;
}
int32_t net_close(int32_t fd) {
    rt::Guard l(lock);
    Socket *s = at(fd);
    if (!s) return -E_BADF;
    if (s->kind == Kind::SESSIONS) rooms_closed(s->c);
    s->c.in.clear();
    s->c.out.clear();
    s->used = false;
    return 0;
}
int32_t net_connect(int32_t fd, uint32_t ip, uint16_t port) {
    rt::Guard l(lock);
    Socket *s = at(fd);
    if (!s) return -E_BADF;
    // Only our own servers; no secure web server (the game's usage statistics).
    if (s->type == rt::NET_SOCK_STREAM && (ip != SERVER || port == SECURE_WEB_PORT)) return -E_REFUSED;
    s->connected = true;
    s->ip = ip;
    s->port = port;
    return 0;
}
int32_t net_accept(int32_t fd) {   // nobody connects to us
    for (;;) {
        {
            rt::Guard l(lock);
            const Socket *s = at(fd);
            if (!s) return -E_BADF;
            if (s->non_blocking) return -E_WOULDBLOCK;
        }
        rt::sleep_us(100000);
    }
}
int32_t net_send(int32_t fd, const uint8_t *d, uint32_t n, uint32_t ip, uint16_t port) {
    rt::Guard l(lock);
    Socket *s = at(fd);
    if (!s) return -E_BADF;
    if (s->type != rt::NET_SOCK_STREAM) {   // a question for a name, or a datagram that gets lost
        if (!ip) { ip = s->ip; port = s->port; }
        if (port == DNS_PORT) answer_dns(*s, d, n, ip);
        return (int32_t)n;
    }
    if (!s->connected || s->c.ended) return -E_NOTCONN;
    if (!s->c.in.add(d, n)) return -E_NOBUFS;
    stream_input(*s);
    return (int32_t)n;
}
int32_t net_recv(int32_t fd, uint8_t *d, uint32_t n, bool peek, bool wait, uint32_t *ip, uint16_t *port) {
    uint64_t end = 0;
    for (;;) {
        {
            rt::Guard l(lock);
            Socket *s = at(fd);
            if (!s) return -E_BADF;
            Bytes &out = s->c.out;
            *ip = SERVER;
            *port = s->port;
            if (s->type != rt::NET_SOCK_STREAM) {
                if (out.size) {
                    const uint32_t size = rt::get_be16(out.data), k = size < n ? size : n;
                    *ip = rt::get_be32(out.data + 2);
                    *port = rt::get_be16(out.data + 6);
                    rt::mem_copy(d, out.data + ANSWER_HEAD, k);
                    if (!peek) out.drop(ANSWER_HEAD + size);
                    return (int32_t)k;
                }
            } else {
                if (!s->connected) return -E_NOTCONN;
                web_refill(*s);
                if (out.size) {
                    const uint32_t k = out.size < n ? out.size : n;
                    rt::mem_copy(d, out.data, k);
                    if (!peek) out.drop(k);
                    return (int32_t)k;
                }
                if (s->c.ended) return 0;
            }
            const uint64_t now = rt::now_us();
            if (!end && s->receive_us) end = now + s->receive_us;
            if (!wait || s->non_blocking || (end && now >= end)) return -E_WOULDBLOCK;
        }
        rt::sleep_us(2000);
    }
}
int32_t net_shutdown(int32_t fd) {
    rt::Guard l(lock);
    Socket *s = at(fd);
    if (!s) return -E_BADF;
    if (!s->connected) return -E_NOTCONN;
    s->c.ended = true;
    return 0;
}
int32_t net_option(int32_t fd, bool non_blocking, uint64_t receive_us, bool set_wait, bool set_time) {
    rt::Guard l(lock);
    Socket *s = at(fd);
    if (!s) return -E_BADF;
    if (set_wait) s->non_blocking = non_blocking;
    if (set_time) s->receive_us = receive_us;
    return 0;
}
int32_t net_type(int32_t fd, bool *non_blocking) {
    rt::Guard l(lock);
    const Socket *s = at(fd);
    if (!s) return -E_BADF;
    *non_blocking = s->non_blocking;
    return s->type;
}
bool net_peer(int32_t fd, uint32_t *ip, uint16_t *port) {
    rt::Guard l(lock);
    const Socket *s = at(fd);
    if (!s || !s->connected) return false;
    *ip = s->ip;
    *port = s->port;
    return true;
}
uint32_t net_events(int32_t fd) {
    rt::Guard l(lock);
    const Socket *s = at(fd);
    if (!s) return NO_SOCKET;
    if (s->type != rt::NET_SOCK_STREAM) return CAN_WRITE | (s->c.out.size ? CAN_READ : 0);
    return s->connected ? CAN_WRITE | (can_read(*s) ? CAN_READ : 0) : 0;
}

}  // namespace tlou
