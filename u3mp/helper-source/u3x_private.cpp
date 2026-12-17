// u3x_private.cpp: the private part of the helper's C++ (maintainer only: never in the public repository, and never
// spliced into a u3_lan_profiles.c that goes public). u3x_splice compiles u3x_fixes.cpp followed by this file as ONE
// translation unit, so the shared tools and everything else of u3x_fixes.cpp are in scope here. Same rules as there.

// r2 G15 / G16 / S05 (p5): C-part exports the private groups call, declared hidden here once (the parts redeclare them).
extern "C" {
U3H_IMPORT int u3h_random(void *b, uint32_t n);
U3H_IMPORT uint64_t u3h_plat_sock_open(int family, int type, int protocol);
U3H_IMPORT int u3h_plat_sock_timeout(uint64_t f, int option, int32_t ms);
U3H_IMPORT int u3h_plat_sock_connect(uint64_t f, uint32_t ip, uint16_t port_network_order);
U3H_IMPORT int u3h_plat_sock_send(uint64_t f, const void *b, int n, int flags);
U3H_IMPORT int u3h_mp_natives_ok(uintptr_t base);
U3H_IMPORT int u3h_mp_load(uintptr_t base, void *s, uint32_t slot, uint8_t *lan_copy);
U3H_IMPORT void u3h_l01_apply(uintptr_t base, void *s, uint8_t *profile, uint32_t slot);
}

// ===== r2 private groups =====
// The private reimpl2 parts (G15, G16, G17, S05, S10), in the form of u3x_fixes.cpp's "r2 groups":
//   namespace r2_<group> {
//   // ===== r2 begin <group>/<part file> =====
//   <the part's text as tested, changed only by reimpl2/<group>/integration.diff>
//   // ===== r2 end <group>/<part file> =====
//   }  // namespace r2_<group>
namespace r2_G15 {
// ===== r2 begin G15/part_a.cpp =====
// G15 part A: the pure byte functions of the server sign-in (spec G15, sections 3.4, 3.7, 3.8 and 4).
// The server list of the player's data file, the session message field list, the session answer.
// Nothing here calls the game, the C part or a socket; no server detail is held here.

extern "C" {
uint32_t u3x_server_list(const uint8_t *file, uint32_t size);
int u3x_server_entry(const uint8_t *file, uint32_t size, uint32_t field, char *host, uint32_t *port);
int u3x_server_table(const uint8_t *file, uint32_t size, char *hosts, uint32_t *ports, char *invite_host,
                     uint32_t *invite_port);
uint32_t u3x_message_length(const uint8_t *message, uint32_t have);
int u3x_message_swap(uint8_t *message, uint32_t id, uint32_t length);
uint32_t u3x_session_answer(const uint8_t *key, uint32_t challenge, const uint8_t *player_id);
}

namespace g15a {

[[gnu::always_inline]] inline uint32_t be16(const uint8_t *p) { return static_cast<uint32_t>(p[0]) << 8 | p[1]; }
[[gnu::always_inline]] inline uint32_t be32(const uint8_t *p) { return be16(p) << 16 | be16(p + 2); }
[[gnu::always_inline]] inline uint32_t le32(const uint8_t *p) {
    return p[0] | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}

// ---- the server list file (3.4)

constexpr uint32_t SYMBOLS = 0x18;            // first symbol; the symbol count is the word before it
constexpr uint32_t SYMBOL_SIZE = 12;          // id, type, data offset
constexpr uint32_t LIST_ID = 0x1d38f2f9u;     // the symbol that is the server list
constexpr uint32_t LIST_SIZE = 0xa0;
constexpr uint32_t REF_TICKET = 0x7c, REF_REPORT = 0x78, REF_SESSION = 0x5c, REF_INVITE = 0x40;
constexpr uint32_t HOST_FIELD = 64;           // a host field: 63 characters and the 0

// ---- session messages (3.7)

constexpr uint32_t FIRST_ROOM_MESSAGE = 303, LAST_ROOM_MESSAGE = 325;

// bytes of the fixed part of a room message; 0 = not a room message
U3X_FN uint32_t fixed_size(uint32_t id) {
    if (id < FIRST_ROOM_MESSAGE || id > LAST_ROOM_MESSAGE) return 0;
    switch (id) {
    case 303: return 232;
    case 304: return 88;
    case 305: return 160;
    case 306: return 120;
    case 308: return 24;
    case 309: return 36;
    case 314: case 315: return 80;
    case 323: case 324: return 144;
    case 325: return 4;
    default: return 16;
    }
}

// bytes of one record after the fixed part; 0 = the message has no records
[[gnu::always_inline]] inline uint32_t record_size(uint32_t id) {
    return id == 305 ? 104 : id == 310 ? 56 : id == 322 ? 2 : 0;
}

// reverses integer fields in place, at offsets from one start (a message or a record)
struct Reverse {
    uint8_t *start;
    [[gnu::always_inline]] Reverse &field(uint32_t offset, uint32_t width) {
        uint8_t *a = start + offset, *b = a + width - 1;
        for (; a < b; ++a, --b) {
            const uint8_t t = *a;
            *a = *b;
            *b = t;
        }
        return *this;
    }
    [[gnu::always_inline]] Reverse &u16(uint32_t offset) { return field(offset, 2); }
    [[gnu::always_inline]] Reverse &u32(uint32_t offset) { return field(offset, 4); }
    [[gnu::always_inline]] Reverse &u64(uint32_t offset) { return field(offset, 8); }
};

// the integer fields of the fixed part of room message `id`
U3X_FN void reverse_header(uint8_t *message, uint32_t id) {
    Reverse r{message};
    r.u32(0);   // the id itself
    switch (id) {
    case 303: r.u32(8).u32(12).u32(16).u32(20).u16(24).u16(26).u16(28).u16(32).u16(34).u16(36); break;
    case 304: r.u32(8).u64(16); break;
    case 305: r.u32(8).u16(12).u16(14).u64(16).u16(24).u16(26); break;
    case 306: r.u64(8).u16(52); break;
    case 308: r.u64(8).u16(16); break;
    case 309: r.u32(8).u32(12).u32(16).u16(20).u16(22).u16(24).u16(28).u16(30).u32(32); break;
    case 310: r.u32(8).u32(12); break;
    case 311: r.u16(4).u16(6).u64(8); break;
    case 315: case 316: case 317: case 320: case 321: case 322: r.u16(4).u64(8); break;
    case 325: break;
    default: r.u64(8); break;   // 307, 312, 313, 314, 318, 319, 323, 324
    }
}

// the integer fields of one record of room message `id` (305, 310 or 322)
[[gnu::always_inline]] inline void reverse_record(uint8_t *record, uint32_t id) {
    Reverse r{record};
    if (id == 305) r.u16(36);
    else if (id == 310) r.u64(0).u16(12).u16(16);
    else r.u16(0);
}

// ---- the session answer (3.8, 4.6)

constexpr uint32_t K1 = 0x5b3aa654u, K2 = 0x75970a4du;

[[gnu::always_inline]] inline uint32_t rotl(uint32_t v, uint32_t bits) { return v << bits | v >> (32 - bits); }

struct Answer {
    uint32_t w[4];
    [[gnu::always_inline]] void take(uint32_t v) {
        w[3] ^= K1;
        w[2] = rotl(w[2] + w[0] + w[3], 7);
        w[1] = rotl(w[1] + w[3] + w[2], 11);
        w[2] ^= K2;
        w[0] = rotl(w[0] + w[2] + w[1], 17);
        w[3] += (w[0] & w[1]) | (w[2] & ~w[1]);
        w[0] = ~w[0];
        w[1] = ~w[1];   // both words are inverted, as in the frame cipher's step (G16 stir)
        w[3] ^= v;
    }
};

}  // namespace g15a

// File offset of the server list in the data file; 0 = file or list not usable.
extern "C" U3X_FN uint32_t u3x_server_list(const uint8_t *file, uint32_t size) {
    using namespace g15a;
    if (size < SYMBOLS) return 0;
    if (file[0] != 'D' || file[1] != 'C' || file[2] != '0' || file[3] != '0') return 0;
    const uint32_t count = be32(file + SYMBOLS - 4);
    if (count > 4096) return 0;
    if (SYMBOLS + SYMBOL_SIZE * count > size) return 0;

    // the first symbol with the list's id and a data offset (one without an offset is passed over)
    uint32_t list = 0;
    for (uint32_t i = 0; i < count && !list; ++i) {
        const uint8_t *symbol = file + SYMBOLS + SYMBOL_SIZE * i;
        if (be32(symbol) == LIST_ID) list = be32(symbol + 8);
    }
    if (!list) return 0;
    if (static_cast<uint32_t>(list + LIST_SIZE) > size) return 0;
    return list;
}

// Host text and port of the first entry of the server whose reference is at file offset `field`.
extern "C" U3X_FN int u3x_server_entry(const uint8_t *file, uint32_t size, uint32_t field, char *host, uint32_t *port) {
    using namespace g15a;
    const uint32_t reference = be32(file + field);           // -> {count, first entry}
    if (static_cast<uint32_t>(reference + 8) > size) return 0;
    if (be32(file + reference) == 0) return 0;
    const uint32_t entry = be32(file + reference + 4);       // -> {host text, port}
    if (static_cast<uint32_t>(entry + 8) > size) return 0;
    const uint32_t text = be32(file + entry);
    const uint32_t number = be32(file + entry + 4);
    if (text >= size || number > 0xffff) return 0;

    uint32_t n = 0;
    while (n < HOST_FIELD - 1 && text + n < size && file[text + n]) {
        host[n] = static_cast<char>(file[text + n]);
        ++n;
    }
    host[n] = 0;
    *port = number;
    return 1;
}

// The ticket, report and session servers (all three needed) and the invite service (optional).
extern "C" U3X_FN int u3x_server_table(const uint8_t *file, uint32_t size, char *hosts, uint32_t *ports,
                                       char *invite_host, uint32_t *invite_port) {
    using namespace g15a;
    const uint32_t list = u3x_server_list(file, size);
    if (!list) return 0;
    if (!u3x_server_entry(file, size, list + REF_TICKET, hosts, ports)) return 0;
    if (!u3x_server_entry(file, size, list + REF_REPORT, hosts + HOST_FIELD, ports + 1)) return 0;
    if (!u3x_server_entry(file, size, list + REF_SESSION, hosts + 2 * HOST_FIELD, ports + 2)) return 0;

    invite_host[0] = 0;
    *invite_port = 0;
    u3x_server_entry(file, size, list + REF_INVITE, invite_host, invite_port);
    return 1;
}

// Bytes the session message at the start of `message` needs in all (wire form); 0 = not a room message.
extern "C" U3X_FN uint32_t u3x_message_length(const uint8_t *message, uint32_t have) {
    using namespace g15a;
    const uint32_t id = be32(message);
    const uint32_t fixed = fixed_size(id);
    // the two messages whose record count is known here; it is read once enough of the header is there
    if (id == 305 && have >= 28) return fixed + record_size(id) * be16(message + 26);
    if (id == 310 && have >= 16) return fixed + record_size(id) * be32(message + 12);
    return fixed;
}

// Converts a room message between the wire's big-endian form and the little-endian form (its own inverse).
extern "C" U3X_FN int u3x_message_swap(uint8_t *message, uint32_t id, uint32_t length) {
    using namespace g15a;
    const uint32_t fixed = fixed_size(id);
    if (!fixed) return 0;
    reverse_header(message, id);

    // whole records that fit in `length`; the count in the header is not looked at
    const uint32_t record = record_size(id);
    if (record)
        for (uint64_t at = fixed; at + record <= length; at += record) reverse_record(message + at, id);
    return 1;
}

// The answer word to the session server's challenge.
extern "C" U3X_FN uint32_t u3x_session_answer(const uint8_t *key, uint32_t challenge, const uint8_t *player_id) {
    using namespace g15a;
    Answer a;
    for (uint32_t i = 0; i < 4; ++i) a.w[i] = le32(key + 4 * i);
    a.take(challenge);

    // the state as it is now, taken in word by word
    const uint32_t s0 = a.w[0], s1 = a.w[1], s2 = a.w[2], s3 = a.w[3];
    a.take(s0);
    a.take(s1);
    a.take(s2);
    a.take(s3);

    for (uint32_t i = 0; i < 36; i += 4) a.take(le32(player_id + i));
    return a.w[0] + a.w[1] + a.w[2] + a.w[3];
}
// ===== r2 end G15/part_a.cpp =====
}  // namespace r2_G15

namespace r2_G15 {
// ===== r2 begin G15/part_b.cpp =====
// G15 part B: the socket exchanges of the server sign-in (spec G15_server_signin.md, section 5).
//   u3x_hello    greets one service on a connected socket
//   u3x_xchg     sends one framed request and reads the framed reply
//   u3x_session  the session server's hello; leaves a live, non-blocking socket for the game thread
// Written from the behaviour description only. No server detail is held here: addresses, ports and the session value
// come at run time from the online memory block (u3h_rc) and the extension state (u3h_ext).

extern "C" {
// the C part
uint8_t *u3h_ext(void);
void *u3h_rc(void *m, int field);
uint64_t u3h_net_connect(uint32_t ip, uint32_t port);
int u3h_net_sendall(uint64_t f, const uint8_t *p, int n);
int u3h_net_recv(uint64_t f, void *b, int n, int flags);
int u3h_net_error(void);
void u3h_net_close(uint64_t f);
void u3h_net_nonblock(uint64_t f, uint32_t on);
int u3h_sm_recv(void *m, uint64_t f, uint8_t *b, int want, int all);
int u3h_random(void *b, uint32_t n);
// G16: frames
int u3x_frame_seal(uint8_t *out, const uint8_t *data, uint32_t length, uint32_t counter, const uint8_t *key);
int u3x_frame_open(uint8_t *frame, uint32_t total, uint32_t counter, const uint8_t *key);
// G15 part A
uint32_t u3x_session_answer(const uint8_t *key, uint32_t challenge, const uint8_t *player_id);
// this part
int u3x_hello(void *m, uint64_t f, const char *name);
int u3x_xchg(void *m, uint64_t f, const uint8_t *d, uint32_t n, uint8_t *o, uint32_t cap);
void u3x_session(void *m);
}

namespace g15b {

// u3h_rc field numbers (spec 3.2)
enum : int {
    ACCOUNT_NAME = 0,        // char[0x24]
    SESSION_ADDRESS = 8,     // u32
    SESSION_PORT = 9,        // u32
    SESSION_STATE = 10,      // s32, two threads
    SESSION_SOCKET = 11,     // u64
    SESSION_REPLY = 12,      // u8[16]
    SEND_WAITING = 13,       // u32
    RECONNECT_TRIES = 14,    // u32
    NEXT_PING = 15,          // s32
    HANDSHAKES = 16,         // u32
    REPORT_MARK = 17,        // u8, two threads
    WRITE_BUFFER = 20,       // u8[0x4400]
    HELLO_REPLY = 27,        // u8[8]
    HELLO_VALUE = 28,        // u32
    KEY_PRESENT = 30,        // u8
    KEY = 31,                // u8[16]
};

constexpr uint64_t NO_SOCKET = ~0ull;
constexpr uint32_t FRAME_HEADER = 0x14;

// the diagnostic words ec[] (spec 3.3)
U3X_FN uint32_t *diagnostics() { return reinterpret_cast<uint32_t *>(u3h_ext() + 0x4450); }

U3X_FN uint8_t *bytes(void *m, int field) { return static_cast<uint8_t *>(u3h_rc(m, field)); }
U3X_FN uint32_t *word(void *m, int field) { return static_cast<uint32_t *>(u3h_rc(m, field)); }

U3X_FN uint32_t big32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}
U3X_FN uint32_t little32(const uint8_t *p) {
    return static_cast<uint32_t>(p[3]) << 24 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[1]) << 8 | p[0];
}
U3X_FN void put_big32(uint8_t *p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}
U3X_FN void clear(uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) p[i] = 0;
}

// Receives into b, which already holds `have` bytes, until it holds `want`. The first receive that answers 0 or less
// ends it; *last is that answer (positive when everything arrived). Result: the bytes b holds now.
U3X_FN int receive(uint64_t f, uint8_t *b, int have, int want, int *last) {
    int answer = 1;
    while (have < want) {
        answer = u3h_net_recv(f, b + have, want - have, 0);
        if (answer <= 0) break;
        have += answer;
    }
    *last = answer;
    return have;
}

// One failure exit of the session hello: the outcome word, the socket closed when there is one, state "failed".
U3X_FN void session_failed(void *m, uint32_t outcome, uint64_t f, bool socket_error) {
    uint32_t *ec = diagnostics();
    if (socket_error) ec[95] = ec[67];
    ec[87] = outcome;
    if (f != NO_SOCKET) u3h_net_close(f);
    *static_cast<volatile int32_t *>(u3h_rc(m, SESSION_STATE)) = 2;
}

}  // namespace g15b

// Service hello (5.1): 1 = greeted, 0 = no answer or another answer, -1 = the hello could not be sent.
U3X_FN int u3x_hello(void *m, uint64_t f, const char *name) {
    using namespace g15b;
    uint32_t *ec = diagnostics();

    // the hello value: mixed from the block address, the attempt count and the server address word, then random
    const uint32_t server_address = rd<uint32_t>(u3h_ext(), 0xbe4);
    uint32_t value = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(m)) * 2654435761u ^ ec[83] * 0x9e3779b9u ^ server_address;
    uint32_t random = 0;
    if (u3h_random(&random, 4) >= 0) value ^= random;
    value |= 1;
    *word(m, HELLO_VALUE) = value;

    uint8_t request[88];
    clear(request, sizeof request);
    request[0] = 0x11;
    put_big32(request + 4, value);
    for (int i = 0; i < 63 && name[i]; ++i) request[24 + i] = static_cast<uint8_t>(name[i]);
    if (!u3h_net_sendall(f, request, sizeof request)) return -1;
    ec[72] = sizeof request;

    uint8_t *reply = bytes(m, HELLO_REPLY);
    clear(reply, 8);
    int last;
    const int got = receive(f, reply, 0, 8, &last);
    if (last < 0) ec[67] = static_cast<uint32_t>(u3h_net_error());
    ec[73] = static_cast<uint32_t>(got);
    ec[74] = got >= 1 ? little32(reply) : 0;
    ec[75] = got == 8 ? big32(reply + 4) : 0;
    return got >= 1 && reply[0] == 0x22;
}

// Framed exchange (5.2): the length of the reply's data (can be above cap), -1 = failed.
U3X_FN int u3x_xchg(void *m, uint64_t f, const uint8_t *d, uint32_t n, uint8_t *o, uint32_t cap) {
    using namespace g15b;
    uint8_t *frame = bytes(m, WRITE_BUFFER);
    const uint8_t *key = bytes(m, KEY);

    // the request is keyed with the service's value from the hello reply
    const uint32_t service_value = big32(bytes(m, HELLO_REPLY) + 4);
    const int request = u3x_frame_seal(frame, d, n, service_value, key);
    if (!u3h_net_sendall(f, frame, request)) return -1;

    // the reply's clear header word says how much follows
    int last;
    if (receive(f, frame, 0, 4, &last) < 4) return -1;
    const uint32_t pad = frame[1];
    const uint32_t announced = static_cast<uint32_t>(frame[2]) << 8 | frame[3];
    if (frame[0] != 0x33 || pad > 3 || announced > 0x400) return -1;
    const int total = static_cast<int>(FRAME_HEADER + ((announced + pad + 3) & ~3u));
    if (receive(f, frame, 4, total, &last) < total) return -1;

    // the reply is keyed with the hello value this machine sent
    const int length = u3x_frame_open(frame, static_cast<uint32_t>(total), *word(m, HELLO_VALUE), key);
    if (length < 0) return -1;
    for (uint32_t i = 0; i < static_cast<uint32_t>(length) && i < cap; ++i) o[i] = frame[FRAME_HEADER + i];
    return length;
}

// Session hello (5.3): messages 301 -> 302 -> 326, then the socket goes to the game thread (state 1).
U3X_FN void u3x_session(void *m) {
    using namespace g15b;
    const uint32_t address = *word(m, SESSION_ADDRESS);
    const uint32_t port = *word(m, SESSION_PORT);
    volatile int32_t *state = static_cast<volatile int32_t *>(u3h_rc(m, SESSION_STATE));
    uint64_t *socket = static_cast<uint64_t *>(u3h_rc(m, SESSION_SOCKET));
    uint8_t *reply = bytes(m, SESSION_REPLY);
    uint32_t *ec = diagnostics();

    // a live socket of an earlier sign-in goes first
    if (*state == 1) {
        *state = 0;
        u3h_net_close(*socket);
        *socket = 0;
    }
    *state = 3;
    for (int k = 86; k <= 91; ++k) ec[k] = 0;
    clear(reply, 16);

    if (!*bytes(m, KEY_PRESENT)) return session_failed(m, 7, NO_SOCKET, false);

    ec[86] = 1;
    const uint64_t f = u3h_net_connect(address, port);
    if (f == NO_SOCKET) return session_failed(m, 2, NO_SOCKET, true);

    // 301 client hello: the id and the first 16 characters of the account name
    uint8_t hello[48];
    clear(hello, sizeof hello);
    put_big32(hello, 301);
    const uint8_t *account = bytes(m, ACCOUNT_NAME);
    for (int i = 0; i < 16 && account[i]; ++i) hello[8 + i] = account[i];
    if (!u3h_net_sendall(f, hello, sizeof hello)) return session_failed(m, 3, f, true);

    // 302 server hello: the challenge
    ec[86] = 2;
    const int got = u3h_sm_recv(m, f, reply, 16, 1);
    ec[88] = static_cast<uint32_t>(got);
    ec[89] = got >= 4 ? big32(reply) : 0;
    if (got < 16) return session_failed(m, 4, f, false);
    if (ec[89] != 302) return session_failed(m, 5, f, false);

    ec[86] = 3;
    const uint32_t challenge = big32(reply + 8);
    ec[90] = challenge;
    const uint32_t answer = u3x_session_answer(bytes(m, KEY), challenge, hello + 8);
    ec[91] = answer;

    // 326 client answer
    uint8_t reply_message[8];
    put_big32(reply_message, 326);
    put_big32(reply_message + 4, answer);
    if (!u3h_net_sendall(f, reply_message, sizeof reply_message)) return session_failed(m, 6, f, true);

    // live: every field is in place before the game thread can see state 1
    ec[86] = 4;
    ec[87] = 1;
    u3h_net_nonblock(f, 1);
    *socket = f;
    *word(m, SEND_WAITING) = 0;
    *word(m, RECONNECT_TRIES) = 0;
    *static_cast<int32_t *>(u3h_rc(m, NEXT_PING)) = 0;
    uint32_t *handshakes = word(m, HANDSHAKES);
    *handshakes += 1;
    ec[92] = *handshakes;
    *bytes(m, REPORT_MARK) = 1;
    __atomic_store_n(state, 1, __ATOMIC_RELEASE);
    ec[86] = 100;
}
// ===== r2 end G15/part_b.cpp =====
}  // namespace r2_G15

namespace r2_G15 {
// ===== r2 begin G15/part_c.cpp =====
// G15 part C: the server sign-in sequence (spec G15_server_signin.md, section 6.1).
// Written from the behaviour description only. No server name, address, port, key or session value is in this
// file: they come at run time from the server list fields, the server address word and u3h_default_port.

extern "C" {
// the C part
void *u3h_rc(void *m, int field);
uint64_t u3h_net_connect(uint32_t ip, uint32_t port);
void u3h_net_close(uint64_t f);
uint32_t u3h_dns(void);
void u3h_sleep_ms(uint32_t ms);
uint32_t u3h_parse_ipv4(const char *text);
int u3h_resolve(const char *host, uint32_t *ip);
int u3h_hello(void *m, uint64_t f, const char *name);
int u3h_xchg(void *m, uint64_t f, const uint8_t *d, uint32_t n, uint8_t *o, uint32_t cap);
void u3h_so_note(const char *a, const char *name, int32_t v, const char *b);
void u3h_pf_fetch(void *m, uint32_t ip);
void u3h_pf_note(void *m, const char *why);
uint32_t u3h_default_port(int which);
// part B
void u3x_session(void *m);
// this part
int u3x_sign_in(void *m);
}

namespace g15c {

// texts of the protocol and of the session log (spec 3.9)
U3X_RO const char service_ticket[] = "ticket-server";
U3X_RO const char service_report[] = "report-server";
U3X_RO const char ban_question[] = "is-banned ";
U3X_RO const char note_accepted[] = "server sign-in accepted (ticket-server reply byte ";
U3X_RO const char note_close[] = ")";
U3X_RO const char note_refused[] = "server sign-in refused: the ticket-server's reply was not valid";
U3X_RO const char note_when[] = "at sign-in";

static_assert(sizeof(ban_question) - 1 == 10 && sizeof(note_accepted) - 1 == 50 && sizeof(note_refused) - 1 == 63);

// u3h_rc field numbers used here (spec 3.2)
enum : int {
    RC_NAME = 0,
    RC_SESSION_ADDRESS = 8,
    RC_SESSION_PORT = 9,
    RC_TICKET_LENGTH = 18,
    RC_TICKET = 19,
    RC_WRITE_BUFFER = 20,
    RC_TICKET_REPLY = 21,
    RC_BAN_LENGTH = 22,
    RC_BAN_REPLY = 23,
    RC_LIST_STATE = 24,
    RC_HOSTS = 25,
    RC_PORTS = 26,
    RC_KEY_PRESENT = 30,
    RC_LOOKUP_STATE = 32,
    RC_LOOKUP_TRIES = 33,
    RC_TICKET_MARK = 34,
    RC_REPORT_ADDRESS = 35,
    RC_REPORT_PORT = 36,
};

constexpr uint64_t NO_SOCKET = ~0ull;
constexpr uint32_t LOOKUP_KNOWN = 10;      // address known and server reachable
constexpr uint32_t TICKET_REQUEST_MAX = 0x200;
constexpr uint32_t QUESTION_MAX = 60;      // the name stops when the ban question has this many bytes

struct Server {
    uint32_t address, port;
};

template <typename T> [[gnu::always_inline]] inline T *field(void *m, int k) {
    return static_cast<T *>(u3h_rc(m, k));
}
// the diagnostic words ec[]
[[gnu::always_inline]] inline uint32_t *diagnostics() {
    return reinterpret_cast<uint32_t *>(u3h_ext() + 0x4450);
}
// the server address word and the lookup state are shared with the game thread: every use reads memory again
[[gnu::always_inline]] inline volatile uint32_t &server_address() {
    return *reinterpret_cast<volatile uint32_t *>(u3h_ext() + 0xbe4);
}
[[gnu::always_inline]] inline volatile uint32_t &lookup_state(void *m) {
    return *field<volatile uint32_t>(m, RC_LOOKUP_STATE);
}
// the server list state is published by the game thread
[[gnu::always_inline]] inline uint32_t list_state(void *m) {
    return __atomic_load_n(field<uint32_t>(m, RC_LIST_STATE), __ATOMIC_ACQUIRE);
}

// Steps 3 to 5: restart a lookup that found nothing, ask the DNS when the address is not known yet, then wait
// (25 s at most) until the address and the server list are settled.
U3X_FN static void settle_address(void *m) {
    volatile uint32_t &lookup = lookup_state(m);

    uint32_t state = lookup;
    if (state == 11 || state == 12) {
        *field<uint32_t>(m, RC_LOOKUP_TRIES) = 0;
        lookup = 1;
    }

    if (lookup != LOOKUP_KNOWN) {
        const uint32_t found = u3h_dns();
        if (found != 0) {
            server_address() = found;
            lookup = LOOKUP_KNOWN;
        }
    }

    for (int pass = 0; pass < 250; pass++) {
        state = lookup;
        const bool waiting = (state != LOOKUP_KNOWN && state != 0) || list_state(m) == 0;
        if (!waiting) break;
        if (lookup >= 11) break;   // the lookup failed: no point in waiting
        u3h_sleep_ms(100);
    }
}

// Step 7: the three servers (0 ticket, 1 report, 2 session), from the list file's table or the fallback.
U3X_FN static void choose_servers(void *m, uint32_t *ec, Server *servers) {
    if (list_state(m) == 1) {
        ec[68] = 1;
        const char *hosts = field<char>(m, RC_HOSTS);
        const uint32_t *ports = field<uint32_t>(m, RC_PORTS);
        for (int k = 0; k < 3; k++) {
            const char *host = hosts + 64 * k;
            uint32_t address = u3h_parse_ipv4(host);
            if (address == 0) u3h_resolve(host, &address);
            if (address == 0) address = server_address();
            servers[k].address = address;
            servers[k].port = ports[k];
        }
    } else {
        ec[68] = 2;
        const uint32_t address = server_address();
        const uint32_t service_port = u3h_default_port(0);
        const uint32_t session_port = u3h_default_port(1);
        servers[0].address = servers[1].address = servers[2].address = address;
        servers[0].port = servers[1].port = service_port;
        servers[2].port = session_port;
    }
    ec[70] = servers[0].address;
    ec[71] = servers[0].port;
    ec[85] = servers[2].port;
}

// Step 9, after an accepted hello: hands the sign-in ticket to the ticket service. false = the ticket is too long.
// A refused or unreadable reply is only marked (for the log note): the sign-in goes on.
U3X_FN static bool send_ticket(void *m, uint32_t *ec, uint64_t f) {
    const uint32_t length = *field<uint32_t>(m, RC_TICKET_LENGTH);
    const uint8_t *ticket = field<uint8_t>(m, RC_TICKET);
    uint8_t *scratch = field<uint8_t>(m, RC_WRITE_BUFFER);
    const uint32_t total = length + 2;

    // the request: the length as a big-endian u16, then the ticket (written before the length is checked)
    scratch[0] = static_cast<uint8_t>(length >> 8);
    scratch[1] = static_cast<uint8_t>(length);
    for (uint32_t i = 0; i < length; i++) scratch[2 + i] = ticket[i];

    if (total > TICKET_REQUEST_MAX) {
        ec[66] = 6;
        return false;
    }

    // the exchange builds its frames in the write buffer, so it gets a copy
    uint8_t request[TICKET_REQUEST_MAX];
    for (uint32_t i = 0; i < total; i++) request[i] = scratch[i];

    ec[76] = total;
    ec[65] = 7;
    uint8_t *reply = field<uint8_t>(m, RC_TICKET_REPLY);
    for (int i = 0; i < 16; i++) reply[i] = 0;

    const int got = u3h_xchg(m, f, request, total, reply, 16);
    uint8_t *mark = field<uint8_t>(m, RC_TICKET_MARK);
    if (got < 0) {
        ec[77] = 0;
        *mark = 2;
    } else {
        ec[77] = static_cast<uint32_t>(got);
        ec[78] = rd<uint32_t>(reply, 0);
        *mark = 1;
    }
    return true;
}

// Steps 8 to 11: the ticket service. true = the step passed.
U3X_FN static bool ticket_service(void *m, uint32_t *ec, const Server *server) {
    ec[65] = 3;
    const uint64_t f = u3h_net_connect(server->address, server->port);
    if (f == NO_SOCKET) {
        ec[66] = 3;
        return false;
    }

    ec[65] = 4;
    bool passed = false;
    const int greeted = u3h_hello(m, f, service_ticket);
    if (greeted < 0) {
        ec[66] = 4;
    } else if (greeted == 0) {
        ec[66] = 5;
    } else {
        ec[65] = 6;
        passed = send_ticket(m, ec, f);
    }
    u3h_net_close(f);

    // the log note follows the mark as it is now (it is never reset, so it can repeat an earlier attempt's note)
    const uint8_t mark = *field<uint8_t>(m, RC_TICKET_MARK);
    if (mark == 1)
        u3h_so_note(note_accepted, nullptr, *field<uint8_t>(m, RC_TICKET_REPLY), note_close);
    else if (mark == 2)
        u3h_so_note(note_refused, nullptr, -1, nullptr);
    return passed;
}

// Step 12: asks the report service whether the account is banned. Nothing here can fail the sign-in.
U3X_FN static void report_service(void *m, uint32_t *ec, const Server *server) {
    *field<uint32_t>(m, RC_REPORT_ADDRESS) = server->address;
    *field<uint32_t>(m, RC_REPORT_PORT) = server->port;
    ec[65] = 8;
    uint32_t *ban_length = field<uint32_t>(m, RC_BAN_LENGTH);
    *ban_length = 0;

    const uint64_t f = u3h_net_connect(server->address, server->port);
    if (f == NO_SOCKET) {
        ec[79] = 1;
        return;
    }

    ec[65] = 9;
    if (u3h_hello(m, f, service_report) <= 0) {
        ec[79] = 2;
    } else {
        // the question: the question word, the account name, a line feed
        uint8_t question[QUESTION_MAX + 1];
        uint32_t n = 0;
        for (const char *t = ban_question; *t; t++) question[n++] = static_cast<uint8_t>(*t);
        for (const char *name = field<char>(m, RC_NAME); *name && n < QUESTION_MAX; name++)
            question[n++] = static_cast<uint8_t>(*name);
        question[n++] = 10;

        ec[79] = 3;
        ec[65] = 11;
        uint8_t *reply = field<uint8_t>(m, RC_BAN_REPLY);
        for (int i = 0; i < 0x100; i++) reply[i] = 0;

        const int got = u3h_xchg(m, f, question, n, reply, 0xff);
        if (got > 0) {
            *ban_length = got < 0xff ? static_cast<uint32_t>(got) : 0xffu;
            ec[79] = 4;
            ec[80] = static_cast<uint32_t>(got);
            ec[81] = reply[0];
        } else {
            ec[80] = 0;
        }
    }
    u3h_net_close(f);
}

}  // namespace g15c

// The whole server sign-in: 1 = signed in, 0 = failed (the reason is in ec[66]).
U3X_FN int u3x_sign_in(void *m) {
    using namespace g15c;
    uint32_t *ec = diagnostics();

    ec[83] += 1;
    ec[65] = 1;
    ec[66] = 0;
    ec[79] = 0;
    ec[84] = *field<uint32_t>(m, RC_TICKET_LENGTH);

    if (*field<uint8_t>(m, RC_KEY_PRESENT) == 0) {
        ec[66] = 8;
        return 0;
    }

    settle_address(m);
    if (server_address() == 0 || lookup_state(m) != LOOKUP_KNOWN) {
        ec[66] = 2;
        return 0;
    }

    Server servers[3];
    choose_servers(m, ec, servers);

    if (!ticket_service(m, ec, &servers[0])) return 0;
    report_service(m, ec, &servers[1]);

    u3h_pf_fetch(m, server_address());
    u3h_pf_note(m, note_when);

    // the session server; its outcome is in ec[87] and the session state, not in the result
    *field<uint32_t>(m, RC_SESSION_ADDRESS) = servers[2].address;
    *field<uint32_t>(m, RC_SESSION_PORT) = servers[2].port;
    u3x_session(m);

    ec[65] = 100;
    ec[66] = 1;
    return 1;
}
// ===== r2 end G15/part_c.cpp =====
}  // namespace r2_G15

namespace r2_G16 {
// ===== r2 begin G16/part_a.cpp =====
// G16 part A: pure byte functions of the online services (no state, no platform call): the SHA-1 object, the
// service frame (build / open) with its stream cipher, the base64 character value and the invite list reader.

extern "C" {
int u3x_frame_seal(uint8_t *out, const uint8_t *data, uint32_t length, uint32_t counter, const uint8_t *key);
int u3x_frame_open(uint8_t *frame, uint32_t total, uint32_t counter, const uint8_t *key);
uint8_t u3x_base64_value(char c);
uint32_t u3x_invite_rows(const char *text, uint8_t (*rows)[0x30], uint32_t max);
}

namespace {

// SHA-1 as FIPS 180-4 defines it, streaming: a new object is in the start state; add() any number of times, then
// finish() once.
struct Sha1 {
    uint32_t h[5];       // the hash value so far
    uint64_t total;      // bytes taken so far
    uint8_t block[64];   // the block that is being filled

    [[gnu::always_inline]] Sha1() {   // FIPS 180-4 5.3.1
        h[0] = 0x67452301u;
        h[1] = 0xefcdab89u;
        h[2] = 0x98badcfeu;
        h[3] = 0x10325476u;
        h[4] = 0xc3d2e1f0u;
        total = 0;
    }

    // the next message bytes
    U3X_FN void add(const uint8_t *data, uint32_t length) {
        for (uint32_t i = 0; i < length; ++i) put(data[i]);
    }

    // the padding (FIPS 180-4 5.1.1) and the 20-byte digest, each word most significant byte first
    U3X_FN void finish(uint8_t *digest) {
        const uint64_t bits = total * 8;
        put(0x80);
        while ((total & 63) != 56) put(0);
        for (int shift = 56; shift >= 0; shift -= 8) put(static_cast<uint8_t>(bits >> shift));
        for (int i = 0; i < 20; ++i) digest[i] = static_cast<uint8_t>(h[i / 4] >> (24 - 8 * (i % 4)));
    }

    // one byte into the block; a full block is hashed
    [[gnu::always_inline]] void put(uint8_t byte) {
        block[total++ & 63] = byte;
        if ((total & 63) == 0) hash_block();
    }

    // FIPS 180-4 6.1.2 for the full block, with the functions and constants of its 4.1.1 and 4.2.1
    U3X_FN void hash_block() {
        uint32_t w[80];
        for (int t = 0; t < 16; ++t) {
            const uint8_t *p = block + 4 * t;
            w[t] = static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 |
                   static_cast<uint32_t>(p[2]) << 8 | p[3];
        }
        for (int t = 16; t < 80; ++t) {
            const uint32_t x = w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16];
            w[t] = x << 1 | x >> 31;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int t = 0; t < 80; ++t) {
            uint32_t f, k;
            if (t < 20) {
                f = (b & c) | (~b & d);
                k = 0x5a827999u;
            } else if (t < 40) {
                f = b ^ c ^ d;
                k = 0x6ed9eba1u;
            } else if (t < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8f1bbcdcu;
            } else {
                f = b ^ c ^ d;
                k = 0xca62c1d6u;
            }
            const uint32_t next = (a << 5 | a >> 27) + f + e + k + w[t];
            e = d;
            d = c;
            c = b << 30 | b >> 2;
            b = a;
            a = next;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
};

}  // namespace

namespace g16a {

// The frame cipher: a stream cipher with cipher-text feedback on four state words and 32-bit data words (a data
// word is the little-endian u32 of 4 body bytes). K1 and K2 are the two fixed constants of the wire protocol.
constexpr uint32_t K1 = 0x5b3aa654u;
constexpr uint32_t K2 = 0x75970a4du;

struct Cipher {
    uint32_t w0, w1, w2, w3;
};

[[gnu::always_inline]] inline uint32_t rotl(uint32_t x, int n) { return x << n | x >> (32 - n); }

[[gnu::always_inline]] inline uint32_t le32(const uint8_t *p) {
    return p[0] | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}

[[gnu::always_inline]] inline void put_le32(uint8_t *p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

// one step of the state, up to the point where the data word comes in
[[gnu::always_inline]] inline void stir(Cipher &c) {
    c.w3 ^= K1;
    c.w2 = rotl(c.w2 + c.w0 + c.w3, 7);
    c.w1 = rotl(c.w1 + c.w3 + c.w2, 11);
    c.w2 ^= K2;
    c.w0 = rotl(c.w0 + c.w2 + c.w1, 17);
    c.w3 += (c.w0 & c.w1) | (c.w2 & ~c.w1);   // per bit: w0 where w1 is 1, w2 where w1 is 0
    c.w0 = ~c.w0;
    c.w1 = ~c.w1;
}

// one step that takes a plain word in; afterwards w3 is that word's cipher word
[[gnu::always_inline]] inline void absorb(Cipher &c, uint32_t plain) {
    stir(c);
    c.w3 ^= plain;
}

// the start state of a frame: the key, the counter, then the state's own four words
U3X_FN void key_setup(Cipher &c, const uint8_t *key, uint32_t counter) {
    c.w0 = le32(key);
    c.w1 = le32(key + 4);
    c.w2 = le32(key + 8);
    c.w3 = le32(key + 12);
    absorb(c, counter);
    const uint32_t s0 = c.w0, s1 = c.w1, s2 = c.w2, s3 = c.w3;
    absorb(c, s0);
    absorb(c, s1);
    absorb(c, s2);
    absorb(c, s3);
}

// the 16-byte check value of a plain body (whole words)
U3X_FN void check_value(uint8_t *check, const uint8_t *body, uint32_t bytes, uint32_t counter, const uint8_t *key) {
    Cipher c;
    key_setup(c, key, counter);
    for (uint32_t i = 0; i < bytes; i += 4) absorb(c, le32(body + i));
    const uint32_t all = c.w0 ^ c.w1 ^ c.w2 ^ c.w3;
    put_le32(check, all ^ c.w0);
    put_le32(check + 4, all ^ c.w1);
    put_le32(check + 8, all ^ c.w2);
    put_le32(check + 12, all ^ c.w3);
}

// plain body to cipher body, in place
U3X_FN void encipher(uint8_t *body, uint32_t bytes, uint32_t counter, const uint8_t *key) {
    Cipher c;
    key_setup(c, key, counter);
    for (uint32_t i = 0; i < bytes; i += 4) {
        absorb(c, le32(body + i));
        put_le32(body + i, c.w3);
    }
}

// cipher body to plain body, in place; the state goes on from the cipher word
U3X_FN void decipher(uint8_t *body, uint32_t bytes, uint32_t counter, const uint8_t *key) {
    Cipher c;
    key_setup(c, key, counter);
    for (uint32_t i = 0; i < bytes; i += 4) {
        const uint32_t cipher_word = le32(body + i);
        stir(c);
        put_le32(body + i, c.w3 ^ cipher_word);
        c.w3 = cipher_word;
    }
}

// One invite record from its base64 text [from, end): stops at '=' or after 0x30 bytes, skips carriage returns. A
// character without a value counts as a group of value -1 (all ones, running over into the bits above its place).
U3X_FN void decode_row(uint8_t *row, const char *from, const char *end) {
    for (int i = 0; i < 0x30; ++i) row[i] = 0;
    uint32_t groups = 0;   // 6-bit groups taken so far; four of them fill three bytes
    for (const char *p = from; p != end && *p != '=' && groups < 0x30 / 3 * 4; ++p) {
        if (*p == '\r') continue;
        const uint8_t value = u3x_base64_value(*p);
        const int32_t v = value == 0xff ? -1 : value;
        uint8_t *triple = row + groups / 4 * 3;
        const uint32_t place = groups & 3;
        if (place == 0) {
            triple[0] = static_cast<uint8_t>(v << 2);
        } else if (place == 1) {
            triple[0] |= static_cast<uint8_t>(v >> 4);
            triple[1] = static_cast<uint8_t>(v << 4);
        } else if (place == 2) {
            triple[1] |= static_cast<uint8_t>(v >> 2);
            triple[2] = static_cast<uint8_t>(v << 6);
        } else {
            triple[2] |= static_cast<uint8_t>(v);
        }
        ++groups;
    }
}

}  // namespace g16a

// Builds a frame at out: header, check value of the plain padded body, the body enciphered. Result: its length.
U3X_FN int u3x_frame_seal(uint8_t *out, const uint8_t *data, uint32_t length, uint32_t counter, const uint8_t *key) {
    const uint32_t pad = (4 - length % 4) % 4;
    out[0] = 0x33;
    out[1] = static_cast<uint8_t>(pad);
    out[2] = static_cast<uint8_t>(length >> 8);   // only the low 16 bits of the length go into the header
    out[3] = static_cast<uint8_t>(length);
    uint8_t *body = out + 0x14;
    for (uint32_t i = 0; i < length; ++i) body[i] = data[i];
    for (uint32_t i = 0; i < pad; ++i) body[length + i] = 0;
    g16a::check_value(out + 4, body, length + pad, counter, key);
    g16a::encipher(body, length + pad, counter, key);
    return static_cast<int>(0x14 + length + pad);
}

// Checks and opens a received frame in place. Result: the data length (the data is at frame + 0x14), or -1. The
// body is deciphered before the check value is compared, so a frame with a wrong check value stays deciphered.
U3X_FN int u3x_frame_open(uint8_t *frame, uint32_t total, uint32_t counter, const uint8_t *key) {
    if (total < 0x14 || frame[0] != 0x33) return -1;
    const uint32_t pad = frame[1];
    const uint32_t length = static_cast<uint32_t>(frame[2]) << 8 | frame[3];
    const uint32_t bytes = (length + pad + 3) & ~3u;   // a service may announce one pad byte too few
    if (0x14 + bytes != total) return -1;
    uint8_t *body = frame + 0x14;
    g16a::decipher(body, bytes, counter, key);
    uint8_t check[16];
    g16a::check_value(check, body, bytes, counter, key);
    for (int i = 0; i < 16; ++i)
        if (check[i] != frame[4 + i]) return -1;
    return static_cast<int>(length);
}

// The 6-bit value of a base64 character ('*' and '-' are the service's forms of '+' and '/'); 0xff = none.
U3X_FN uint8_t u3x_base64_value(char c) {
    const uint8_t u = static_cast<uint8_t>(c);
    if (u >= 'A' && u <= 'Z') return static_cast<uint8_t>(u - 'A');
    if (u >= 'a' && u <= 'z') return static_cast<uint8_t>(u - 'a' + 26);
    if (u >= '0' && u <= '9') return static_cast<uint8_t>(u - '0' + 52);
    if (u == '+' || u == '*') return 62;
    if (u == '/' || u == '-') return 63;
    return 0xff;
}

// Reads the invite service's list reply: every line "+... <base64 of one record>" gives one 0x30-byte row. A '+'
// line without a space ends the whole list. Result: the number of rows written (at most max).
U3X_FN uint32_t u3x_invite_rows(const char *text, uint8_t (*rows)[0x30], uint32_t max) {
    uint32_t n = 0;
    const char *line = text;
    while (n < max && *line) {
        const char *end = line;   // the line feed or the terminating zero
        while (*end && *end != '\n') ++end;
        if (*line == '+') {
            const char *space = line + 1;
            while (space != end && *space != ' ') ++space;
            if (space == end) return n;
            g16a::decode_row(rows[n], space + 1, end);
            ++n;
        }
        line = *end ? end + 1 : end;
    }
    return n;
}
// ===== r2 end G16/part_a.cpp =====
}  // namespace r2_G16

namespace r2_G16 {
// ===== r2 begin G16/part_b.cpp =====
// G16 part B: one request to the invite service on its own socket (spec G16 4.6).
// Written from the behaviour description only. Nothing here holds a server name, address, port, key or session
// value: they all come at run time from the caller, the online memory block and the C part.

#define G16B_C extern "C" [[gnu::visibility("hidden")]]

// C part
G16B_C void *u3h_rc(void *m, int field);
G16B_C uint32_t u3h_parse_ipv4(const char *text);
G16B_C int u3h_resolve(const char *host, uint32_t *ip);
G16B_C int u3h_random(void *b, uint32_t n);
G16B_C uint32_t u3h_default_port(int which);
G16B_C uint64_t u3h_plat_sock_open(int family, int type, int protocol);
G16B_C int u3h_plat_sock_timeout(uint64_t f, int option, int32_t ms);
G16B_C int u3h_plat_sock_connect(uint64_t f, uint32_t ip, uint16_t port_network_order);
G16B_C int u3h_plat_sock_send(uint64_t f, const void *b, int n, int flags);
G16B_C int u3h_net_recv(uint64_t f, void *b, int n, int flags);
G16B_C void u3h_net_close(uint64_t f);

G16B_C int u3x_invite_exchange(void *m, const char *host, uint32_t port, const char *line, uint32_t line_length,
                               uint8_t *buf, uint64_t slot, uint32_t sent);

namespace g16b {
namespace {

constexpr uintptr_t EXT_SERVER_ADDRESS = 0xbe4;   // the server address word in the extension state
constexpr int RC_SESSION_PRESENT = 30;            // u8: 1 when the session value was read
constexpr int RC_SESSION_VALUE = 31;              // u8[16]: the session value (the frame key)

constexpr uint64_t NO_SOCKET = ~0ull;
constexpr int OPT_RECEIVE_TIMEOUT = 0x1006;
constexpr int OPT_SEND_TIMEOUT = 0x1005;
constexpr int32_t TIMEOUT_MS = 6000;

constexpr uint32_t HELLO_REQUEST_SIZE = 88;
constexpr uint32_t HELLO_REPLY_SIZE = 8;
constexpr uint32_t HELLO_NAME_AT = 24;
constexpr uint8_t HELLO_REQUEST_MARK = 0x11;
constexpr uint8_t HELLO_ACCEPTED_MARK = 0x22;

constexpr uint32_t FRAME_HEADER_SIZE = 0x14;
constexpr uint8_t FRAME_MARK = 0x33;
constexpr uint32_t REPLY_DATA_MAX = 0x800;
constexpr uint32_t REPLY_PAD_MAX = 3;

constexpr int FAILED_BEFORE_ACCEPT = -1;
constexpr int FAILED_AFTER_ACCEPT = -2;

U3X_RO const char service_name[] = "invite-server";

// Sends all `count` bytes; false as soon as one send gives 0 or less.
U3X_FN bool send_all(uint64_t f, const uint8_t *bytes, uint32_t count) {
    uint32_t done = 0;
    while (done < count) {
        const int got = u3h_plat_sock_send(f, bytes + done, static_cast<int>(count - done), 0);
        if (got <= 0) return false;
        done += static_cast<uint32_t>(got);
    }
    return true;
}

// Receives exactly `count` bytes; false as soon as one receive gives 0 or less.
U3X_FN bool receive_exactly(uint64_t f, uint8_t *bytes, uint32_t count) {
    uint32_t done = 0;
    while (done < count) {
        const int got = u3h_net_recv(f, bytes + done, static_cast<int>(count - done), 0);
        if (got <= 0) return false;
        done += static_cast<uint32_t>(got);
    }
    return true;
}

U3X_FN uint32_t big_endian_32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}

// The service's address: the host as a dotted address, else its name looked up, else the server address word.
U3X_FN uint32_t service_address(const char *host) {
    uint32_t address = u3h_parse_ipv4(host);
    if (address == 0 && host[0] != 0) u3h_resolve(host, &address);   // result not looked at: stays 0 when not found
    if (address == 0) address = rd<uint32_t>(u3h_ext(), EXT_SERVER_ADDRESS);
    return address;
}

// The value we name in the hello: random when the system has random bytes, else mixed from the slot and counter.
U3X_FN uint32_t hello_value(uint64_t slot, uint32_t sent) {
    uint32_t value = 0;
    if (u3h_random(&value, 4) < 0) value = (static_cast<uint32_t>(slot) * 2654435761u) ^ (sent * 0x9e3779b9u);
    return value | 1;
}

// The hello on a connected socket. True when the service accepted; *service_value is then its value.
U3X_FN bool say_hello(uint64_t f, uint32_t value, uint32_t *service_value) {
    uint8_t request[HELLO_REQUEST_SIZE];
    for (uint32_t i = 0; i < HELLO_REQUEST_SIZE; i++) request[i] = 0;
    request[0] = HELLO_REQUEST_MARK;
    request[4] = static_cast<uint8_t>(value >> 24);
    request[5] = static_cast<uint8_t>(value >> 16);
    request[6] = static_cast<uint8_t>(value >> 8);
    request[7] = static_cast<uint8_t>(value);
    for (uint32_t i = 0; service_name[i] != 0; i++) request[HELLO_NAME_AT + i] = static_cast<uint8_t>(service_name[i]);
    if (!send_all(f, request, HELLO_REQUEST_SIZE)) return false;

    uint8_t reply[HELLO_REPLY_SIZE];
    if (!receive_exactly(f, reply, HELLO_REPLY_SIZE)) return false;
    if (reply[0] != HELLO_ACCEPTED_MARK) return false;
    *service_value = big_endian_32(reply + 4);
    return true;
}

// The request frame out and the reply frame in, after an accepted hello. The reply data length, or -2.
U3X_FN int framed_request(uint64_t f, const char *line, uint32_t line_length, uint8_t *buf, uint32_t service_value,
                          uint32_t our_value, const uint8_t *key) {
    const int request_size = u3x_frame_seal(buf, reinterpret_cast<const uint8_t *>(line), line_length, service_value, key);
    if (!send_all(f, buf, static_cast<uint32_t>(request_size))) return FAILED_AFTER_ACCEPT;

    // the reply's first four bytes say how long it is
    if (!receive_exactly(f, buf, 4)) return FAILED_AFTER_ACCEPT;
    if (buf[0] != FRAME_MARK) return FAILED_AFTER_ACCEPT;
    const uint32_t pad = buf[1];
    const uint32_t data_length = static_cast<uint32_t>(buf[2]) << 8 | buf[3];
    if (data_length > REPLY_DATA_MAX || pad > REPLY_PAD_MAX) return FAILED_AFTER_ACCEPT;
    const uint32_t total = FRAME_HEADER_SIZE + ((data_length + pad + 3) & ~3u);
    if (!receive_exactly(f, buf + 4, total - 4)) return FAILED_AFTER_ACCEPT;

    const int opened = u3x_frame_open(buf, total, our_value, key);
    return opened < 0 ? FAILED_AFTER_ACCEPT : opened;
}

// Everything on the open socket; the caller closes it.
U3X_FN int talk(uint64_t f, uint32_t address, uint32_t port, const char *line, uint32_t line_length, uint8_t *buf,
                uint64_t slot, uint32_t sent, const uint8_t *key) {
    u3h_plat_sock_timeout(f, OPT_RECEIVE_TIMEOUT, TIMEOUT_MS);
    u3h_plat_sock_timeout(f, OPT_SEND_TIMEOUT, TIMEOUT_MS);

    const uint32_t number = port != 0 ? port : u3h_default_port(0);
    const uint16_t network_order = static_cast<uint16_t>((number >> 8 & 0xff) | (number & 0xff) << 8);
    if (u3h_plat_sock_connect(f, address, network_order) < 0) return FAILED_BEFORE_ACCEPT;

    const uint32_t our_value = hello_value(slot, sent);
    uint32_t service_value = 0;
    if (!say_hello(f, our_value, &service_value)) return FAILED_BEFORE_ACCEPT;

    return framed_request(f, line, line_length, buf, service_value, our_value, key);
}

}  // namespace
}  // namespace g16b

// One request line to the invite service; the reply data is left at buf + 0x14. Result: its length, -1 when the
// service was not reached or did not accept the hello, -2 for every failure after that.
U3X_FN int u3x_invite_exchange(void *m, const char *host, uint32_t port, const char *line, uint32_t line_length,
                               uint8_t *buf, uint64_t slot, uint32_t sent) {
    using namespace g16b;

    const uint32_t address = service_address(host);
    if (address == 0) return FAILED_BEFORE_ACCEPT;

    // checked after the address, so a name lookup can happen without a session value
    if (rd<uint8_t>(u3h_rc(m, RC_SESSION_PRESENT), 0) == 0) return FAILED_BEFORE_ACCEPT;
    const uint8_t *key = static_cast<const uint8_t *>(u3h_rc(m, RC_SESSION_VALUE));

    const uint64_t f = u3h_plat_sock_open(2, 1, 0);   // IPv4, stream
    if (f == NO_SOCKET) return FAILED_BEFORE_ACCEPT;

    const int result = talk(f, address, port, line, line_length, buf, slot, sent, key);
    u3h_net_close(f);
    return result;
}
// ===== r2 end G16/part_b.cpp =====
}  // namespace r2_G16

namespace r2_G16 {
// ===== r2 begin G16/part_c.cpp =====
// G16 part C: the download of the player's online profile (spec G16_profile_fetch.md, 4.7).
// Written from the behaviour description only. No server name, address, key or session value stands here: the
// address is the caller's argument, the host text comes from u3h_profile_host(), the record keys live in u3h_unseal.

extern "C" {
// the C part (exports) and the C++ part's decoder, as the spec's 2.3 gives them
uint8_t *u3h_ext(void);
[[gnu::visibility("hidden")]] void *u3h_rc(void *m, int field);
[[gnu::visibility("hidden")]] uint64_t u3h_net_connect(uint32_t ip, uint32_t port);
[[gnu::visibility("hidden")]] int u3h_net_sendall(uint64_t f, const uint8_t *p, int n);
[[gnu::visibility("hidden")]] int u3h_net_recv(uint64_t f, void *b, int n, int flags);
[[gnu::visibility("hidden")]] void u3h_net_close(uint64_t f);
[[gnu::visibility("hidden")]] int u3h_net_error(void);
[[gnu::visibility("hidden")]] void u3h_utc(uint16_t *st);
[[gnu::visibility("hidden")]] const char *u3h_profile_host(void);
[[gnu::visibility("hidden")]] int u3h_unseal(uint8_t *record);
uint32_t u3x_lz_decode(const uint8_t *in, uint32_t in_len, uint8_t *out, uint32_t cap);

void u3x_profile_fetch(void *m, uint32_t ip);
}

namespace g16c {

constexpr uint32_t HTTP_PORT = 80;          // the well-known TCP port of plain HTTP (IANA service "http")
constexpr uint64_t NO_SOCKET = ~0ull;
constexpr uint32_t REPLY_ROOM = 0x2fff;     // reply bytes taken; one more byte of the field holds the closing zero
constexpr uint32_t RECORD_SIZE = 0x2828;
constexpr uint32_t ID_MAX = 16;             // characters of the account name that go into the path
constexpr uint32_t REQUEST_ROOM = 320;
constexpr uint32_t HOST_MAX = REQUEST_ROOM - 146;   // 146 = everything of the request but the host text

// fields of the online memory block (u3h_rc numbers)
enum : int { F_NAME = 0, F_REPLY = 1, F_REPLY_BYTES = 2, F_RECORD = 3, F_STATE = 4, F_STATUS = 5, F_BODY_BYTES = 6, F_DECODED = 7 };
// profile state values
enum : uint32_t { STATE_RUNNING = 0, STATE_RECEIVED = 1, STATE_NONE = 2, STATE_FAILED = 3 };
// diagnostic words
enum : uint32_t { EC_SOCKET = 67, EC_STEP = 105, EC_REPLY = 106, EC_STATUS = 107, EC_BODY = 108, EC_DECODED = 109,
                  EC_XP = 110, EC_XP2 = 111, EC_CASH = 112, EC_LEGACY = 113, EC_CHUNKED = 114 };
// download steps (ec[105]); v7.252: 8 = seal refused (defaults), 10 = HTTP 200 with no body, 11 = another version word
// (defaults); the range check (9) is gone
enum : uint32_t { STEP_NO_ADDRESS = 1, STEP_CONNECTING = 2, STEP_CONNECT_FAILED = 3, STEP_NOT_SENT = 4, STEP_NOT_RECORD = 5,
                  STEP_ACCEPTED = 6, STEP_SENT = 7, STEP_SEAL = 8, STEP_EMPTY = 10, STEP_VERSION = 11 };
// wire record fields (big-endian u32)
enum : uint32_t { REC_VERSION = 0, REC_XP = 0x4fc, REC_XP2 = 0x500, REC_CASH = 0x504, REC_LEGACY = 0x1618 };

U3X_RO const char txt_get[] = "GET /profiles/";
U3X_RO const char txt_host[] = "/profile.86 HTTP/1.1\r\nHost: ";
U3X_RO const char txt_date[] = "\r\nDate: ";
U3X_RO const char txt_tail[] = " GMT\r\nConnection: close\r\nUser-Agent: DNTG-HTTPC/1.1\r\n\r\n";
U3X_RO const char txt_days[] = "SunMonTueWedThuFriSat";
U3X_RO const char txt_months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";

template <typename T> [[gnu::always_inline]] inline T *field(void *m, int k) { return static_cast<T *>(u3h_rc(m, k)); }
[[gnu::always_inline]] inline uint32_t *ec() { return reinterpret_cast<uint32_t *>(u3h_ext() + 0x4450); }
[[gnu::always_inline]] inline uint32_t be32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}
[[gnu::always_inline]] inline bool digit(uint8_t c) { return c >= '0' && c <= '9'; }
[[gnu::always_inline]] inline bool letter(uint8_t c, char upper) { return c == static_cast<uint8_t>(upper) || c == static_cast<uint8_t>(upper + 0x20); }

// appends at most `limit` characters of a zero-terminated text
U3X_FN static char *put(char *to, const char *text, uint32_t limit) {
    for (uint32_t i = 0; i < limit && text[i]; i++) *to++ = text[i];
    return to;
}

// two characters: '0' advanced by the tens (not reduced), then the units digit
U3X_FN static char *put2(char *to, uint32_t value) {
    *to++ = static_cast<char>('0' + value / 10);
    *to++ = static_cast<char>('0' + value % 10);
    return to;
}

// the request of 3.8 into `out` (REQUEST_ROOM bytes); answers its length
U3X_FN static uint32_t build_request(char *out, const char *account) {
    char *p = put(out, txt_get, ~0u);
    p = put(p, account, ID_MAX);
    p = put(p, txt_host, ~0u);
    p = put(p, u3h_profile_host(), HOST_MAX);
    p = put(p, txt_date, ~0u);

    uint16_t utc[8];   // year, month, weekday, day, hour, minute, second, millisecond
    for (uint32_t i = 0; i < 8; i++) utc[i] = 0;
    u3h_utc(utc);
    const uint32_t year = utc[0];
    p = put(p, txt_days + 3 * (utc[2] % 7u), 3);
    *p++ = ',';
    *p++ = ' ';
    p = put2(p, utc[3]);
    *p++ = ' ';
    p = put(p, txt_months + 3 * ((utc[1] + 11u) % 12u), 3);
    *p++ = ' ';
    *p++ = static_cast<char>('0' + year / 1000 % 10);
    *p++ = static_cast<char>('0' + year / 100 % 10);
    *p++ = static_cast<char>('0' + year / 10 % 10);
    *p++ = static_cast<char>('0' + year % 10);
    *p++ = ' ';
    p = put2(p, utc[4]);
    *p++ = ':';
    p = put2(p, utc[5]);
    *p++ = ':';
    p = put2(p, utc[6]);
    p = put(p, txt_tail, ~0u);
    return static_cast<uint32_t>(p - out);
}

// the decimal number after the reply's first space (0 without a space or without digits)
U3X_FN static uint32_t status_of(const uint8_t *r, uint32_t size) {
    uint32_t i = 0;
    while (i < size && r[i] != ' ') i++;
    uint32_t status = 0;
    for (i++; i < size && digit(r[i]); i++) status = status * 10 + (r[i] - '0');
    return status;
}

// index of the first byte behind the first empty line, 0 when the reply has none
U3X_FN static uint32_t header_end(const uint8_t *r, uint32_t size) {
    for (uint32_t i = 0; i + 3 < size; i++)
        if (r[i] == '\r' && r[i + 1] == '\n' && r[i + 2] == '\r' && r[i + 3] == '\n') return i + 4;
    return 0;
}

// looks through the header bytes for a Content-Length shaped place (its digits; several places append) and for a
// Transfer-Encoding shaped place followed anywhere in the header by "chu"
U3X_FN static void scan_headers(const uint8_t *r, uint32_t end, uint32_t *length, uint32_t *chunked) {
    uint32_t len = 0, chu = 0;
    for (uint32_t i = 0; i + 16 < end; i++) {
        if (letter(r[i], 'C') && r[i + 7] == '-' && letter(r[i + 8], 'L') && r[i + 14] == ':') {
            uint32_t k = i + 15;
            while (r[k] == ' ') k++;
            for (; digit(r[k]); k++) len = len * 10 + (r[k] - '0');
        }
        if (letter(r[i], 'T') && r[i + 8] == '-' && letter(r[i + 9], 'E') && r[i + 17] == ':')
            for (uint32_t j = i + 18; j < end; j++)
                if (r[j] == 'c' && r[j + 1] == 'h' && r[j + 2] == 'u') { chu = 1; break; }
    }
    *length = len;
    *chunked = chu;
}

// joins the chunks of a chunked body to its front; answers the joined size
U3X_FN static uint32_t join_chunks(uint8_t *b, uint32_t size) {
    uint32_t from = 0, to = 0;
    while (from < size) {
        uint32_t chunk = 0;   // the size line: every byte up to the carriage return counts as a hex digit
        for (; from < size && b[from] != '\r'; from++) {
            const uint32_t c = b[from];
            chunk = chunk * 16 + (c >= 0x61 ? c - 0x57 : c >= 0x41 ? c - 0x37 : c - 0x30);
        }
        from += 2;
        if (chunk == 0 || from > size || chunk > size - from) break;   // the last chunk, or one that runs past the end
        for (uint32_t i = 0; i < chunk; i++) b[to + i] = b[from + i];
        to += chunk;
        from += chunk + 2;
    }
    return to;
}

// a failed download: the step word, then the state
U3X_FN static void fail(void *m, uint32_t step) {
    ec()[EC_STEP] = step;
    *field<uint32_t>(m, F_STATE) = STATE_FAILED;
}

}  // namespace g16c

extern "C" U3X_FN void u3x_profile_fetch(void *m, uint32_t ip) {
    using namespace g16c;
    uint32_t *const state = field<uint32_t>(m, F_STATE);
    uint32_t *const diag = ec();

    *state = STATE_RUNNING;
    *field<uint32_t>(m, F_REPLY_BYTES) = 0;
    *field<uint32_t>(m, F_STATUS) = 0;
    *field<uint32_t>(m, F_BODY_BYTES) = 0;
    *field<uint32_t>(m, F_DECODED) = 0;
    for (uint32_t k = EC_STEP; k <= EC_CHUNKED; k++) diag[k] = 0;

    if (ip == 0) { fail(m, STEP_NO_ADDRESS); return; }

    diag[EC_STEP] = STEP_CONNECTING;
    const uint64_t sock = u3h_net_connect(ip, HTTP_PORT);
    if (sock == NO_SOCKET) { fail(m, STEP_CONNECT_FAILED); return; }

    char request[REQUEST_ROOM];
    const uint32_t request_size = build_request(request, field<char>(m, F_NAME));
    if (u3h_net_sendall(sock, reinterpret_cast<const uint8_t *>(request), static_cast<int>(request_size)) == 0) {
        u3h_net_close(sock);
        fail(m, STEP_NOT_SENT);
        return;
    }
    diag[EC_STEP] = STEP_SENT;

    // the whole reply, until the server closes, an error or timeout comes, or the buffer is full
    uint8_t *const reply = field<uint8_t>(m, F_REPLY);
    uint32_t got = 0;
    do {
        const int n = u3h_net_recv(sock, reply + got, static_cast<int>(REPLY_ROOM - got), 0);
        if (n == 0) break;
        if (n < 0) { diag[EC_SOCKET] = static_cast<uint32_t>(u3h_net_error()); break; }
        got += static_cast<uint32_t>(n);
    } while (got < REPLY_ROOM);
    u3h_net_close(sock);
    *field<uint32_t>(m, F_REPLY_BYTES) = got;
    reply[got] = 0;
    diag[EC_REPLY] = got;

    const uint32_t status = status_of(reply, got);
    *field<uint32_t>(m, F_STATUS) = status;
    diag[EC_STATUS] = status;

    const uint32_t head = header_end(reply, got);
    uint32_t length, chunked;
    scan_headers(reply, head, &length, &chunked);
    diag[EC_CHUNKED] = chunked;

    uint8_t *const body = reply + head;
    uint32_t body_size = head ? got - head : 0;
    if (chunked) body_size = join_chunks(body, body_size);
    else if (length != 0 && length < body_size) body_size = length;
    *field<uint32_t>(m, F_BODY_BYTES) = body_size;
    diag[EC_BODY] = body_size;

    // from here the step word stays "sent" unless the body gets as far as the decoder.
    // v7.252 (SPEC-profile-download 3.1, PS3 1.19's rules): 404 = no profile yet (u3x_pf_fetch asks again after
    // 100 ms, step stays 7); 200 with no body = no profile yet too (step 10, asked again at once); every other status,
    // and a reply without a status line, fails (no repeat).
    if (status == 404) { *state = STATE_NONE; return; }
    if (status == 200 && body_size == 0) {
        diag[EC_STEP] = STEP_EMPTY;
        *state = STATE_NONE;
        return;
    }
    if (status != 200) { *state = STATE_FAILED; return; }

    uint8_t *const record = field<uint8_t>(m, F_RECORD);
    const uint32_t decoded = u3x_lz_decode(body, body_size, record, RECORD_SIZE);
    *field<uint32_t>(m, F_DECODED) = decoded;
    diag[EC_DECODED] = decoded;
    // a body that does not decode to the whole record stays a failure (PS3 halts there and saves nothing)
    if (decoded != RECORD_SIZE) { fail(m, STEP_NOT_RECORD); return; }
    // another version word, or a seal that does not open (a zero seal word included): the game's defaults, as PS3
    // (state 2, no repeat); the first save then uploads the fresh record
    if (be32(record + REC_VERSION) != 0x56) {
        diag[EC_STEP] = STEP_VERSION;
        *state = STATE_NONE;
        return;
    }
    if (u3h_unseal(record) == 0) {
        diag[EC_STEP] = STEP_SEAL;
        *state = STATE_NONE;
        return;
    }
    // v7.252: no range checks (PS3 uses the record as it is; its loadout check at Connecting repairs a bad loadout)

    diag[EC_XP] = be32(record + REC_XP);
    diag[EC_XP2] = be32(record + REC_XP2);
    diag[EC_CASH] = be32(record + REC_CASH);
    diag[EC_LEGACY] = be32(record + REC_LEGACY);
    diag[EC_STEP] = STEP_ACCEPTED;
    __atomic_store_n(state, static_cast<uint32_t>(STATE_RECEIVED), __ATOMIC_RELEASE);   // last: the game reads the record now
}
// ===== r2 end G16/part_c.cpp =====
}  // namespace r2_G16

namespace r2_G17 {
// ===== r2 begin G17/part.cpp =====
// G17: online profile upload. The newest saved profile record is turned into its wire form, sealed, compressed,
// checked against itself and sent to the community server with one signed HTTP PUT (up to three tries).
// Written from the behaviour description G17_profile_upload.md.

extern "C" {
// the helper's C part (u3h_ext is declared by the shared tools)
[[gnu::visibility("hidden")]] void *u3h_rc_mem(void);
[[gnu::visibility("hidden")]] void u3h_onp_be2le(uint8_t *d, const uint8_t *s);
[[gnu::visibility("hidden")]] void u3h_pu_seal(uint8_t *record);
[[gnu::visibility("hidden")]] int u3h_pf_unseal(uint8_t *record);
[[gnu::visibility("hidden")]] const char *u3h_pu_key(int secret);
[[gnu::visibility("hidden")]] const char *u3h_profile_host(void);
[[gnu::visibility("hidden")]] uint64_t u3h_nl_connect(uint32_t ip, uint32_t port);
[[gnu::visibility("hidden")]] int u3h_nl_sendall(uint64_t f, const uint8_t *p, int n);
[[gnu::visibility("hidden")]] int u3h_sock_recv(uint64_t f, void *b, int n);
[[gnu::visibility("hidden")]] void u3h_sock_close(uint64_t f);
[[gnu::visibility("hidden")]] char *u3h_pu_why(void);
[[gnu::visibility("hidden")]] void u3h_utc(uint16_t *st);
[[gnu::visibility("hidden")]] void u3h_sleep_ms(uint32_t ms);
// other groups of the C++ part
uint32_t u3x_lz_decode(const uint8_t *in, uint32_t in_len, uint8_t *out, uint32_t cap);
void u3x_hmac_sha1(const uint8_t *key, uint32_t key_length, const uint8_t *data, uint32_t length, uint8_t *mac);
// this group
uint32_t u3x_pu_lz(const uint8_t *src, uint32_t n, uint8_t *dst, uint32_t cap, int32_t *table);
int u3x_pu_b64(char *out, const uint8_t *data, int n);
uint32_t u3x_pu_pack(void *m);
uint32_t u3x_pu_put1(void *m, uint32_t ip, uint32_t body_length);
void u3x_pu_tick(void *m);
void u3x_pu_queue(const uint8_t *record);
}

namespace g17 {

// ---- the record and the upload state inside the online thread's memory block
constexpr uint32_t RECORD_SIZE = 0x2828;
constexpr uint32_t RECORD_VERSION = 0x56;
constexpr uint32_t SEALED_SIZE = 0x2818;
constexpr uint32_t SELF_CHECK_AT = 0x500;
constexpr uint32_t SELF_CHECK_SIZE = 20;
constexpr uint32_t PACK_LIMIT = 8096;

constexpr uintptr_t ST_ID = 125132;
constexpr uintptr_t ST_HELD = 799792;
constexpr uintptr_t ST_FETCH = 810072;
constexpr uintptr_t ST_QUEUED = 810088;
constexpr uintptr_t ST_WORK = 820368;
constexpr uintptr_t ST_WIRE = 830648;
constexpr uintptr_t ST_CHECK = 840928;
constexpr uintptr_t ST_PACKED = 851208;
constexpr uintptr_t ST_TABLE = 859400;
constexpr uintptr_t ST_HEAD = 875784;
constexpr uintptr_t ST_SEQUENCE = 876424;
constexpr uintptr_t ST_BUSY = 876428;
constexpr uintptr_t ST_DONE = 876432;
constexpr uintptr_t ST_SEEN = 876436;
constexpr uintptr_t ST_QUIET = 876440;
constexpr uintptr_t ST_SENT = 876444;
constexpr uintptr_t ST_FAILED = 876448;
constexpr uintptr_t ST_SKIPPED = 876452;
constexpr uintptr_t ST_LAST_STATUS = 876456;
constexpr uintptr_t ST_LAST_LENGTH = 876460;

constexpr uint32_t HEAD_ROOM = 640;
constexpr uint32_t ID_MAX = 16;
constexpr uint32_t HOST_ADDRESS_AT = 0xbc0 + 36;   // in the extension state: the profile host's IPv4 address
constexpr uint32_t HTTP_PORT = 80;                 // IANA service "http"

// ---- the compressed format
constexpr uint32_t TABLE_SIZE = 4096;
constexpr uint32_t KEY_MULTIPLIER = 2654435761u;   // Knuth's multiplicative hashing constant
constexpr uint32_t MAX_DISTANCE = 8192;
constexpr uint32_t MAX_LENGTH = 264;
constexpr uint32_t MAX_RUN = 32;

// written as character lists (no terminator) so that they stay in the plain read-only section
U3X_RO const char day_names[] = {'S','u','n', 'M','o','n', 'T','u','e', 'W','e','d', 'T','h','u', 'F','r','i', 'S','a','t'};
U3X_RO const char month_names[] = {'J','a','n', 'F','e','b', 'M','a','r', 'A','p','r', 'M','a','y', 'J','u','n',
                                   'J','u','l', 'A','u','g', 'S','e','p', 'O','c','t', 'N','o','v', 'D','e','c'};
U3X_RO const char t_zone[] = " +0000";
U3X_RO const char t_sign_start[] = "PUT\n\ntext/plain\n";
U3X_RO const char t_profiles[] = "/profiles/";
U3X_RO const char t_file[] = "/profile.86";
U3X_RO const char t_put[] = "PUT ";
U3X_RO const char t_host[] = " HTTP/1.1\r\nHost: ";
U3X_RO const char t_fixed[] = "\r\nConnection: close\r\nUser-Agent: DNTG-HTTPC/1.1\r\nContent-Type: text/plain\r\nDate: ";
U3X_RO const char t_auth[] = "\r\nAuthorization: AWS ";
U3X_RO const char t_length[] = "\r\nContent-Length: ";
U3X_RO const char t_end[] = "\r\n\r\n";
U3X_RO const char t_code[] = "<Code>";

// the Base64 character of a 6-bit value (RFC 4648: A..Z a..z 0..9 + /)
[[gnu::always_inline]] inline char b64_char(uint32_t six) {
    if (six < 26) return static_cast<char>('A' + six);
    if (six < 52) return static_cast<char>('a' + six - 26);
    if (six < 62) return static_cast<char>('0' + six - 52);
    return six == 62 ? '+' : '/';
}

[[gnu::always_inline]] inline uint32_t &word(uint8_t *m, uintptr_t offset) { return *reinterpret_cast<uint32_t *>(m + offset); }
[[gnu::always_inline]] inline uint32_t shared_get(uint8_t *m, uintptr_t offset) {
    return __atomic_load_n(reinterpret_cast<uint32_t *>(m + offset), __ATOMIC_ACQUIRE);
}
[[gnu::always_inline]] inline void shared_set(uint8_t *m, uintptr_t offset, uint32_t value) {
    __atomic_store_n(reinterpret_cast<uint32_t *>(m + offset), value, __ATOMIC_RELEASE);
}

U3X_FN void copy_bytes(uint8_t *to, const uint8_t *from, uint32_t count) {
    for (uint32_t k = 0; k < count; k++) to[k] = from[k];
}

U3X_FN bool same_bytes(const uint8_t *a, const uint8_t *b, uint32_t count) {
    for (uint32_t k = 0; k < count; k++)
        if (a[k] != b[k]) return false;
    return true;
}

// ---- compressor

// the 12-bit table key of the three input bytes at p
[[gnu::always_inline]] inline uint32_t lz_key(const uint8_t *p) {
    const uint32_t three = p[0] | (uint32_t{p[1]} << 8) | (uint32_t{p[2]} << 16);
    return (three * KEY_MULTIPLIER) >> 20;
}

// how many leading bytes agree between the input from `earlier` and from `here` (may run into the bytes being matched)
U3X_FN uint32_t lz_agree(const uint8_t *src, uint32_t n, uint32_t earlier, uint32_t here) {
    uint32_t limit = n - here;
    if (limit > MAX_LENGTH) limit = MAX_LENGTH;
    uint32_t length = 0;
    while (length < limit && src[earlier + length] == src[here + length]) length++;
    return length;
}

// writes `count` literal bytes as runs of at most 32; false when a run does not fit (that run writes nothing)
U3X_FN bool lz_literals(const uint8_t *bytes, uint32_t count, uint8_t *dst, uint32_t cap, uint32_t *used) {
    while (count) {
        const uint32_t run = count < MAX_RUN ? count : MAX_RUN;
        if (cap - *used < 1 + run) return false;
        dst[(*used)++] = static_cast<uint8_t>(run - 1);
        for (uint32_t k = 0; k < run; k++) dst[(*used)++] = bytes[k];
        bytes += run;
        count -= run;
    }
    return true;
}

// ---- text building: appends that never write past the room of the buffer

struct Text {
    char *at;
    uint32_t room;
    uint32_t n;
};

U3X_FN void add_chars(Text *t, const char *s, uint32_t count) {
    for (uint32_t k = 0; k < count && t->n < t->room; k++) t->at[t->n++] = s[k];
}

U3X_FN void add_char(Text *t, char c) {
    if (t->n < t->room) t->at[t->n++] = c;
}

U3X_FN void add_text(Text *t, const char *s) {
    while (*s && t->n < t->room) t->at[t->n++] = *s++;
}

U3X_FN void add_number(Text *t, uint32_t value) {
    char digits[10];
    uint32_t k = 0;
    do {
        digits[k++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value);
    while (k && t->n < t->room) t->at[t->n++] = digits[--k];
}

// the parts of one request that the string to sign and the request head share
struct Target {
    const char *storage;   // the host text up to its third dot
    uint32_t storage_length;
    const char *service;   // the host text after its third dot (zero-terminated)
    const char *id;
    uint32_t id_length;
};

// "/<storage name>/profiles/<id>/profile.86"
U3X_FN void add_path(Text *t, const Target *target) {
    add_char(t, '/');
    add_chars(t, target->storage, target->storage_length);
    add_text(t, t_profiles);
    add_chars(t, target->id, target->id_length);
    add_text(t, t_file);
}

// splits the configured profile host text and measures the player's id
U3X_FN void find_target(Target *target, const uint8_t *m) {
    const char *host = u3h_profile_host();
    uint32_t end = 0, dots = 0;
    while (host[end]) {
        if (host[end] == '.' && ++dots == 3) break;
        end++;
    }
    target->storage = host;
    target->storage_length = end;
    target->service = host[end] ? host + end + 1 : host + end;
    target->id = reinterpret_cast<const char *>(m + ST_ID);
    uint32_t length = 0;
    while (length < ID_MAX && target->id[length]) length++;
    target->id_length = length;
}

U3X_FN void two_digits(char *out, uint32_t value) {
    out[0] = static_cast<char>('0' + value / 10);
    out[1] = static_cast<char>('0' + value % 10);
}

// the current UTC time as "Www, DD Mon YYYY HH:MM:SS +0000" (31 characters, no terminator); all zero without a clock
U3X_FN void utc_date_text(char *out) {
    uint16_t now[8];   // year, month, weekday, day, hour, minute, second, millisecond
    for (uint32_t k = 0; k < 8; k++) now[k] = 0;
    u3h_utc(now);
    const char *day = day_names + (now[2] % 7) * 3;
    const char *month = month_names + ((now[1] + 11) % 12) * 3;
    const uint32_t year = now[0];
    for (uint32_t k = 0; k < 3; k++) {
        out[k] = day[k];
        out[8 + k] = month[k];
    }
    out[3] = ',';
    out[4] = ' ';
    two_digits(out + 5, now[3]);
    out[7] = ' ';
    out[11] = ' ';
    out[12] = static_cast<char>('0' + year / 1000 % 10);
    out[13] = static_cast<char>('0' + year / 100 % 10);
    out[14] = static_cast<char>('0' + year / 10 % 10);
    out[15] = static_cast<char>('0' + year % 10);
    out[16] = ' ';
    two_digits(out + 17, now[4]);
    out[19] = ':';
    two_digits(out + 20, now[5]);
    out[22] = ':';
    two_digits(out + 23, now[6]);
    for (uint32_t k = 0; k < 6; k++) out[25 + k] = t_zone[k];
}

constexpr uint32_t DATE_LENGTH = 31;
constexpr uint32_t SIGNATURE_LENGTH = 28;   // Base64 of 20 bytes
constexpr uint32_t SECRET_LENGTH = 40;

// the request signature: Base64 of the HMAC-SHA1 of the string to sign, keyed with the signing secret
U3X_FN void sign_request(char *signature, const Target *target, const char *date) {
    char to_sign[160];
    Text t{to_sign, sizeof to_sign, 0};
    add_text(&t, t_sign_start);
    add_chars(&t, date, DATE_LENGTH);
    add_char(&t, '\n');
    add_path(&t, target);
    uint8_t mac[20];
    u3x_hmac_sha1(reinterpret_cast<const uint8_t *>(u3h_pu_key(1)), SECRET_LENGTH,
                  reinterpret_cast<const uint8_t *>(to_sign), t.n, mac);
    u3x_pu_b64(signature, mac, 20);
}

// the request head into the state's field; its length
U3X_FN uint32_t build_head(uint8_t *m, const Target *target, const char *date, const char *signature, uint32_t body_length) {
    Text t{reinterpret_cast<char *>(m + ST_HEAD), HEAD_ROOM, 0};
    add_text(&t, t_put);
    add_path(&t, target);
    add_text(&t, t_host);
    add_text(&t, target->service);
    add_text(&t, t_fixed);
    add_chars(&t, date, DATE_LENGTH);
    add_text(&t, t_auth);
    add_text(&t, u3h_pu_key(0));
    add_char(&t, ':');
    add_chars(&t, signature, SIGNATURE_LENGTH);
    add_text(&t, t_length);
    add_number(&t, body_length);
    add_text(&t, t_end);
    return t.n;
}

[[gnu::always_inline]] inline bool reason_keeps(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' || c == '.';
}

// reads the status number out of the reply and writes what the server said into `why` (at most 40 characters + zero)
U3X_FN uint32_t read_reply(const uint8_t *reply, uint32_t got, char *why) {
    uint32_t status = 0;
    uint32_t at = 0;
    while (at < got && reply[at] != ' ') at++;
    uint32_t reason = got;   // a reply without a space has no reason phrase
    if (at < got) {
        at++;
        while (at < got && reply[at] >= '0' && reply[at] <= '9') status = status * 10 + (reply[at++] - '0');
        while (at < got && reply[at] == ' ') at++;
        reason = at;
    }
    // the error name of an XML error body wins over the reason phrase
    for (uint32_t k = 0; k + 6 <= got; k++) {
        if (same_bytes(reply + k, reinterpret_cast<const uint8_t *>(t_code), 6)) {
            reason = k + 6;
            break;
        }
    }
    uint32_t n = 0;
    while (n < 40 && reason + n < got) {
        const uint8_t c = reply[reason + n];
        if (c == '<' || c == '\r' || c == '\n') break;
        why[n++] = reason_keeps(c) ? static_cast<char>(c) : '?';
    }
    why[n] = 0;
    return status;
}

// the work record in wire order with the wire header, unsealed, into the wire record
U3X_FN void work_to_wire(uint8_t *m) {
    uint8_t *wire = m + ST_WIRE;
    u3h_onp_be2le(wire, m + ST_WORK);
    for (uint32_t k = 0; k < 4; k++) {
        wire[k] = static_cast<uint8_t>(RECORD_VERSION >> (24 - 8 * k));
        wire[4 + k] = static_cast<uint8_t>(SEALED_SIZE >> (24 - 8 * k));
    }
}

// the IPv4 address the community DNS lookup answered for the profile host, 0 while there is none
U3X_FN uint32_t host_address() { return rd<uint32_t>(u3h_ext(), HOST_ADDRESS_AT); }

}  // namespace g17

extern "C" {

// Compresses n bytes into the LZF token layout with one greedy pass; the bytes written, 0 = no room or empty input.
U3X_FN uint32_t u3x_pu_lz(const uint8_t *src, uint32_t n, uint8_t *dst, uint32_t cap, int32_t *table) {
    using namespace g17;
    for (uint32_t k = 0; k < TABLE_SIZE; k++) table[k] = -1;
    uint32_t used = 0;
    uint32_t pending = 0;   // where the literals not yet written start
    uint32_t i = 0;
    while (i < n) {
        if (n - i < 3) {
            i++;
            continue;
        }
        const uint32_t key = lz_key(src + i);
        uint32_t from = 0, length = 0;
        const int32_t listed = table[key];
        if (listed >= 0 && static_cast<uint32_t>(listed) < i && i - static_cast<uint32_t>(listed) <= MAX_DISTANCE) {
            from = static_cast<uint32_t>(listed);
            length = lz_agree(src, n, from, i);
        }
        if (i > 0) {   // the previous byte: only when strictly longer
            const uint32_t repeat = lz_agree(src, n, i - 1, i);
            if (repeat > length) {
                from = i - 1;
                length = repeat;
            }
        }
        table[key] = static_cast<int32_t>(i);
        if (length < 3) {
            i++;
            continue;
        }
        if (!lz_literals(src + pending, i - pending, dst, cap, &used)) return 0;
        if (cap - used < 3) return 0;
        const uint32_t back = i - from - 1;
        if (length <= 8) {
            dst[used++] = static_cast<uint8_t>(((length - 2) << 5) | (back >> 8));
        } else {
            dst[used++] = static_cast<uint8_t>(0xe0 | (back >> 8));
            dst[used++] = static_cast<uint8_t>(length - 9);
        }
        dst[used++] = static_cast<uint8_t>(back);
        for (uint32_t p = i + 1; p < i + length; p++)
            if (n - p >= 3) table[lz_key(src + p)] = static_cast<int32_t>(p);
        i += length;
        pending = i;
    }
    if (!lz_literals(src + pending, n - pending, dst, cap, &used)) return 0;
    return used;
}

// Base64 with padding, no terminator; the number of characters.
U3X_FN int u3x_pu_b64(char *out, const uint8_t *data, int n) {
    using namespace g17;
    int written = 0;
    for (int k = 0; k < n; k += 3) {
        const int left = n - k;
        uint32_t group = uint32_t{data[k]} << 16;
        if (left > 1) group |= uint32_t{data[k + 1]} << 8;
        if (left > 2) group |= data[k + 2];
        out[written++] = b64_char(group >> 18);
        out[written++] = b64_char((group >> 12) & 63);
        out[written++] = left > 1 ? b64_char((group >> 6) & 63) : '=';
        out[written++] = left > 2 ? b64_char(group & 63) : '=';
    }
    return written;
}

// Work record -> sealed wire record -> packed bytes, proven to decode and unseal back; the packed length, 0 = refused.
U3X_FN uint32_t u3x_pu_pack(void *m) {
    using namespace g17;
    uint8_t *state = static_cast<uint8_t *>(m);
    uint8_t *wire = state + ST_WIRE;
    uint8_t *check = state + ST_CHECK;
    uint8_t *packed = state + ST_PACKED;
    work_to_wire(state);
    uint8_t plain[SELF_CHECK_SIZE];
    copy_bytes(plain, wire + SELF_CHECK_AT, SELF_CHECK_SIZE);
    u3h_pu_seal(wire);
    const uint32_t length = u3x_pu_lz(wire, RECORD_SIZE, packed, PACK_LIMIT, reinterpret_cast<int32_t *>(state + ST_TABLE));
    if (!length) return 0;
    if (u3x_lz_decode(packed, length, check, RECORD_SIZE) != RECORD_SIZE) return 0;
    if (!same_bytes(check, wire, RECORD_SIZE)) return 0;
    if (!u3h_pf_unseal(check)) return 0;
    if (!same_bytes(check + SELF_CHECK_AT, plain, SELF_CHECK_SIZE)) return 0;
    return length;
}

// One signed HTTP PUT of the packed bytes; the HTTP status, 0 = no connection, not sent or no readable reply.
U3X_FN uint32_t u3x_pu_put1(void *m, uint32_t ip, uint32_t body_length) {
    using namespace g17;
    uint8_t *state = static_cast<uint8_t *>(m);
    Target target;
    find_target(&target, state);
    char date[DATE_LENGTH];
    utc_date_text(date);
    char signature[SIGNATURE_LENGTH];
    sign_request(signature, &target, date);

    const uint64_t link = u3h_nl_connect(ip, HTTP_PORT);
    if (link == ~0ull) return 0;
    const uint32_t head_length = build_head(state, &target, date, signature, body_length);
    if (!u3h_nl_sendall(link, state + ST_HEAD, static_cast<int>(head_length)) ||
        !u3h_nl_sendall(link, state + ST_PACKED, static_cast<int>(body_length))) {
        u3h_sock_close(link);
        return 0;
    }
    uint8_t reply[1024];
    int got = 0;
    while (got < 1023) {
        const int more = u3h_sock_recv(link, reply + got, 1023 - got);
        if (more <= 0) break;
        got += more;
    }
    u3h_sock_close(link);
    return read_reply(reply, static_cast<uint32_t>(got), u3h_pu_why());
}

// One pass of the upload schedule (online thread).
U3X_FN void u3x_pu_tick(void *m) {
    using namespace g17;
    uint8_t *state = static_cast<uint8_t *>(m);
    const uint32_t sequence = shared_get(state, ST_SEQUENCE);
    if (sequence == word(state, ST_DONE)) return;
    if (sequence != word(state, ST_SEEN)) {   // a new save restarts the wait
        word(state, ST_SEEN) = sequence;
        word(state, ST_QUIET) = 0;
        return;
    }
    if (++word(state, ST_QUIET) < 8) return;
    if (shared_get(state, ST_BUSY)) return;
    const uint32_t fetch = shared_get(state, ST_FETCH);
    if (fetch != 1 && fetch != 2) {   // never upload over a record that was not downloaded properly
        word(state, ST_DONE) = sequence;
        word(state, ST_SKIPPED)++;
        return;
    }
    const uint32_t address = host_address();
    if (!state[ST_ID] || !address) return;
    copy_bytes(state + ST_WORK, state + ST_QUEUED, RECORD_SIZE);
    const uint32_t sequence_now = shared_get(state, ST_SEQUENCE);
    const uint32_t busy_now = shared_get(state, ST_BUSY);
    if (sequence_now != sequence || busy_now) return;   // the copy may be torn
    word(state, ST_DONE) = sequence;
    const uint32_t length = u3x_pu_pack(m);
    word(state, ST_LAST_LENGTH) = length;
    if (!length) {
        word(state, ST_SKIPPED)++;
        return;
    }
    for (uint32_t attempt = 0; attempt < 3; attempt++) {
        if (attempt) u3h_sleep_ms(300);
        const uint32_t status = u3x_pu_put1(m, host_address(), length);
        word(state, ST_LAST_STATUS) = status;
        if (status == 200 || status == 204) {
            word(state, ST_SENT)++;
            work_to_wire(state);   // what the server now has becomes the record the game loads
            copy_bytes(state + ST_HELD, state + ST_WIRE, RECORD_SIZE);
            return;
        }
    }
    word(state, ST_FAILED)++;
}

// Hands the newest saved record to the upload (game thread, never blocks).
U3X_FN void u3x_pu_queue(const uint8_t *record) {
    using namespace g17;
    uint8_t *state = static_cast<uint8_t *>(u3h_rc_mem());
    if (!state) return;
    shared_set(state, ST_BUSY, 1);
    copy_bytes(state + ST_QUEUED, record, RECORD_SIZE);
    shared_set(state, ST_BUSY, 0);
    __atomic_fetch_add(reinterpret_cast<uint32_t *>(state + ST_SEQUENCE), 1u, __ATOMIC_SEQ_CST);
}

}  // extern "C"
// ===== r2 end G17/part.cpp =====
}  // namespace r2_G17

namespace r2_S05 {
// ===== r2 begin S05/part_a.cpp =====
// S05 part A: multiplayer profile record defaults, the PS3 LAN profile start, and the two publish places PS4 dropped
// (catch-all page event, post-match "Save Game Stats"). Written from specs_private\S05_online_leftovers.md (sections
// 2.1, 3.1..3.3, 4.1..4.5, 11). No float arithmetic: the one float default is moved as a 32-bit pattern.

// ---- part A's callees (G33, C part exports)
extern "C" int u3x_publish(uintptr_t base, void *s, uint8_t *profile);
extern "C" int u3h_mp_natives_ok(uintptr_t base);
extern "C" int u3h_mp_load(uintptr_t base, void *s, uint32_t slot, uint8_t *lan_copy);
extern "C" void u3h_l01_apply(uintptr_t base, void *s, uint8_t *profile, uint32_t slot);

// ---- parts B and C (other parts of this group; prototypes only)
extern "C" int u3x_join_locked(uintptr_t base);
extern "C" void u3x_join_answer(uintptr_t base, const uint8_t *id, uint64_t party, uint8_t flag);
extern "C" uint64_t u3x_join_party_reply(uintptr_t base);
extern "C" int u3x_join_can_accept(uint8_t *ps, uint32_t state);
extern "C" int u3x_join_host_answer(uintptr_t base, const uint8_t *id, const uint8_t *d, int32_t n);
extern "C" uint8_t *u3x_jip_slot_player(uintptr_t base, uint32_t handle);
extern "C" void u3x_cm_fill(uintptr_t base, const char *name, uint32_t ip, uint32_t port, uint32_t handle);
extern "C" void u3x_record_swap(uint8_t *d, const uint8_t *s);
extern "C" void u3x_np_message_swap(uint32_t type, uint8_t *d, uint32_t n);
extern "C" void u3x_presence_swap(uint8_t *d);
extern "C" void u3x_ox_fetch(void *m, uint32_t ip);
extern "C" uint32_t u3x_report_line(char *line, const char *me, const char *who, const char *why);
extern "C" uint32_t u3x_heartbeat_line(char *line, const char *me, int matchmaking);
extern "C" uint32_t u3x_lbs_get_line(char *line, uint32_t board, const char *names, uint32_t n);
extern "C" uint32_t u3x_lbs_range_line(char *line, uint32_t board, uint32_t first, uint32_t last);
extern "C" uint32_t u3x_lbs_update_line(char *line, uint32_t board, const char *name, int64_t score, const uint8_t *blob64);
extern "C" void u3x_pf_fetch(void *m, uint32_t ip);

// ---- part A's own functions
extern "C" void u3x_record_defaults(uintptr_t base, uint8_t *rec, uint32_t version, const uint32_t *const *current);
extern "C" int u3x_page_saves(uint32_t page, uint32_t event);
extern "C" void u3x_mp_profile_start(uintptr_t base, void *s);
extern "C" void u3x_mp_page_event(uintptr_t base, void *s, const int32_t *ev);
extern "C" void u3x_mp_match_saved(uintptr_t base, void *s);

namespace s05a {

// image offsets (3.1, 3.3)
constexpr uintptr_t PROFILES = 0x17dd610;      // pointer to the four profile objects
constexpr uintptr_t FN_RESET = 0x780cc0;       // (profile, apply)
constexpr uintptr_t FN_SLAVE = 0x77ee70;       // (profile, is_slave, suppress)
constexpr uintptr_t FN_VALIDATE = 0x77fb80;    // (profile)
constexpr uintptr_t FN_NOTIFY = 0x7bd0b0;      // (manager, user)
constexpr uintptr_t UNLOCK_MANAGER = 0x17f3068;
constexpr uintptr_t MP_ACTIVE = 0x17d5c61;
constexpr uintptr_t MATCH_STATE = 0x17d1868;
constexpr uintptr_t MENU_USER = 0x17c23a0;
constexpr uintptr_t DEFAULT_STORES = 0x662812; // 8 entries of 12 bytes: 4 code bytes, s32 offset, u32 value

// profile object layout
constexpr uintptr_t PROFILE_SIZE = 0x7b00;
constexpr uintptr_t LIVE = 0x248;
constexpr uintptr_t LAN_COPY = 0x5298;
constexpr uint32_t RECORD_SIZE = 0x2828;
constexpr uintptr_t LOAD_STATE = 0x7ae8;
constexpr uintptr_t LOAD_THREAD = 0x7af0;
constexpr uintptr_t SLAVE = 0x7afc;
constexpr uintptr_t CLAN_TAG = 0xac0;

// page ids (3.2)
constexpr uint32_t PAGE_NET_PROFILE = 0xe0c0028bu;
constexpr uint32_t PAGE_CUSTOMIZE_CHARACTER = 0xe13ed766u;
constexpr uint32_t PAGE_MISSIONS = 0xdfdb36fau;
constexpr uint32_t PAGE_COMP_WEAPON_MODS = 0x35957e36u;
constexpr uint32_t PAGE_COOP_WEAPON_MODS = 0xba7ae3b4u;

// helper state words
inline uint32_t &state_u32(void *s, uintptr_t off) { return *reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(s) + off); }
inline uint32_t &q(void *s, int k) { return state_u32(s, 0x2f00 + 4 * static_cast<uintptr_t>(k)); }

// unaligned 32-bit read / write, byte by byte (little-endian)
inline uint32_t get32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}
inline void put32(uint8_t *p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

// copy a record; the empty asm keeps the compiler from turning the loop into a memcpy call
inline void copy_record(uint8_t *d, const uint8_t *s) {
    for (uint32_t i = 0; i < RECORD_SIZE; ++i) {
        d[i] = s[i];
        __asm__ volatile("" ::: "memory");
    }
}

// profile object k, or null when the game has not made the array yet
inline uint8_t *profile(uintptr_t base, uint32_t k) {
    const uintptr_t arr = at<uintptr_t>(base + PROFILES);
    return arr ? reinterpret_cast<uint8_t *>(arr + k * PROFILE_SIZE) : nullptr;
}

}  // namespace s05a

// 4.1: fresh multiplayer record: version, the record-reset symbol's value at +0x504, the eight image default words
extern "C" U3X_FN void u3x_record_defaults(uintptr_t base, uint8_t *rec, uint32_t version, const uint32_t *const *current) {
    using namespace s05a;
    if (!rec) return;
    *reinterpret_cast<uint32_t *>(rec) = version;
    if (current && *current) *reinterpret_cast<uint32_t *>(rec + 0x504) = **current;
    const uint8_t *entry = reinterpret_cast<const uint8_t *>(base + DEFAULT_STORES);
    for (int k = 0; k < 8; ++k, entry += 12) {
        const int32_t offset = static_cast<int32_t>(get32(entry + 4));   // from the profile object
        const uint32_t value = get32(entry + 8);
        put32(rec + (static_cast<intptr_t>(offset) - static_cast<intptr_t>(LIVE)), value);
    }
}

// 4.2: which (page, event) pairs publish
extern "C" U3X_FN int u3x_page_saves(uint32_t page, uint32_t event) {
    using namespace s05a;
    if (page == PAGE_NET_PROFILE || page == PAGE_CUSTOMIZE_CHARACTER || page == PAGE_MISSIONS)
        return event == 2 || event == 3 || event == 4;
    if (page == PAGE_COMP_WEAPON_MODS || page == PAGE_COOP_WEAPON_MODS) return event == 3 || event == 4;
    return 0;
}

// 4.3: PS3's LAN profile start, replayed once per net start
extern "C" U3X_FN void u3x_mp_profile_start(uintptr_t base, void *s) {
    using namespace s05a;
    q(s, 0) += 1;
    uint8_t *p0 = profile(base, 0);
    const uint32_t slot = state_u32(s, 132);
    if (!p0) { q(s, 9) = 1; return; }
    if (slot == 0 || slot > state_u32(s, 128)) { q(s, 9) = 2; return; }
    if (u3h_mp_natives_ok(base) == 0) { q(s, 9) = 3; return; }
    q(s, 15) = 0;

    // NetInit resets both profile objects, the worker sets slave mode (slave byte read after the resets)
    game_call<void>(base + FN_RESET, p0, 0);
    game_call<void>(base + FN_RESET, p0 + PROFILE_SIZE, 0);
    game_call<void>(base + FN_SLAVE, p0, static_cast<int>(p0[SLAVE]), 0);

    // connect step: read the profile into the LAN copy, then sync it with the live record
    const int r = u3h_mp_load(base, s, slot, p0 + LAN_COPY);
    if (r == -2) { q(s, 9) = 5; return; }   // online failure: objects stay reset, q[15] stays 0
    if (r > 0) {   // every positive answer counts as valid
        copy_record(p0 + LIVE, p0 + LAN_COPY);
        q(s, 1) += 1;
    } else {
        copy_record(p0 + LAN_COPY, p0 + LIVE);
        q(s, r < 0 ? 3 : 2) += 1;
    }
    *reinterpret_cast<uint64_t *>(p0 + LOAD_THREAD) = 0;
    *reinterpret_cast<uint32_t *>(p0 + LOAD_STATE) = 3;
    q(s, 15) = slot;

    for (uintptr_t i = 0; i < 4; ++i)
        if (p0[CLAN_TAG + i] == 0x5c) p0[CLAN_TAG + i] = 0x20;

    u3h_l01_apply(base, s, p0, slot);

    // Connecting state: loadout check, then the unlock manager (slave byte read again, after validate)
    game_call<void>(base + FN_VALIDATE, p0);
    game_call<void>(base + FN_NOTIFY, base + UNLOCK_MANAGER, static_cast<int>(p0[SLAVE]));

    q(s, 9) = 0;
    u3x_publish(base, s, p0);
}

// 4.4: the publish at the end of PS3's catch-all page event handler
extern "C" U3X_FN void u3x_mp_page_event(uintptr_t base, void *s, const int32_t *ev) {
    using namespace s05a;
    if (at<uint8_t>(base + MP_ACTIVE) == 0 || at<uint32_t>(base + MATCH_STATE) == 2) return;
    const uint32_t event = static_cast<uint32_t>(ev[0]);
    const uint32_t page = static_cast<uint32_t>(ev[1]);
    if (u3x_page_saves(page, event) == 0) return;
    q(s, 13) = page;
    q(s, 14) = event;
    const uint32_t user = at<uint32_t>(base + MENU_USER) & 3;
    if (u3x_publish(base, s, profile(base, user)) != 0) q(s, 10) += 1;
}

// 4.5: "Save Game Stats" after a match publishes profiles 0 and 1 (both always)
extern "C" U3X_FN void u3x_mp_match_saved(uintptr_t base, void *s) {
    using namespace s05a;
    const int a = u3x_publish(base, s, profile(base, 0));
    const int b = u3x_publish(base, s, profile(base, 1));
    if (a != 0 || b != 0) q(s, 11) += 1;
}
// ===== r2 end S05/part_a.cpp =====
}  // namespace r2_S05

namespace r2_S05 {
// ===== r2 begin S05/part_b.cpp =====
// S05 part B: party join host answer, late-join slot player, connection-table fill, byte-order conversions.
// Written from specs_private/S05_online_leftovers.md (sections 2.2, 3.4, 5, 6, 11).

// ---- other groups / C part (declared as the spec gives them)
extern "C" int32_t u3x_queue_send(uintptr_t base, const uint8_t *id, uint32_t type, const void *data, uint32_t length);
extern "C" void u3x_join_hold(uintptr_t base, const uint8_t *id, const uint8_t *d);
extern "C" void u3h_join_info_send(uintptr_t base, const uint8_t *id);
extern "C" uint8_t *u3h_join_request_pc(void);
extern "C" void u3h_fj_note(const char *a, const uint8_t *id, const char *b, int32_t v);
extern "C" uint32_t u3x_net_player_id(const uint8_t *np);

// ---- this part's entry points
extern "C" int u3x_join_locked(uintptr_t base);
extern "C" void u3x_join_answer(uintptr_t base, const uint8_t *id, uint64_t party, uint8_t flag);
extern "C" uint64_t u3x_join_party_reply(uintptr_t base);
extern "C" int u3x_join_can_accept(uint8_t *ps, uint32_t state);
extern "C" int u3x_join_host_answer(uintptr_t base, const uint8_t *id, const uint8_t *d, int32_t n);
extern "C" uint8_t *u3x_jip_slot_player(uintptr_t base, uint32_t handle);
extern "C" void u3x_cm_fill(uintptr_t base, const char *name, uint32_t ip, uint32_t port, uint32_t handle);
extern "C" void u3x_record_swap(uint8_t *d, const uint8_t *s);
extern "C" void u3x_np_message_swap(uint32_t type, uint8_t *d, uint32_t n);
extern "C" void u3x_presence_swap(uint8_t *d);

namespace s05b {

// game image offsets (3.4)
constexpr uintptr_t SES = 0x17dc298;          // party session
constexpr uintptr_t MATCH_SES = 0x17d6420;    // match session (room id at +0x18)
constexpr uintptr_t NET_MODE = 0x17d603c;     // net menu mode, 1 = matchmaking
constexpr uintptr_t PARTY_LOCK = 0x17c3570;   // "party locked" setting
constexpr uintptr_t NET_PLAYERS = 0x17cb060 + 0x390;
constexpr uintptr_t NET_PLAYER_SIZE = 0x9c0;
constexpr uintptr_t CONN_TABLE = 0x17f31b0;

constexpr uint32_t RECORD_SIZE = 0x2828;
constexpr uint32_t NAME_LEN = 0x24;

// host answer log texts (5.5)
U3X_RO const char t_from[] = "join request from ";
U3X_RO const char t_state[] = ", party state ";
U3X_RO const char t_locked[] = " refused: locked";
U3X_RO const char t_mm[] = " refused: matchmaking (PS3 net mode 1 answers without a party id), mode ";
U3X_RO const char t_attr[] = " refused: party attribute, mode ";
U3X_RO const char t_fresh[] = " asks for a fresh party: leaving the old one, a new one is made";
U3X_RO const char t_acc[] = " accepted, state ";
U3X_RO const char t_zero[] = " answered with party id 0";
U3X_RO const char t_game[] = " to the game (state 0 makes a party)";
U3X_RO const char t_held[] = " held, state ";

// 32-bit fields of the multiplayer record (6.1): {first, last} offsets, every 4th offset inclusive.
// A structure layout of the server's record (coordinator: accepted), not game values.
struct Range { uint16_t first, last; };
U3X_RO const Range record_words[] = {
    {0x0, 0x4},
    {0x18, 0x34}, {0x48, 0x64}, {0x78, 0x94}, {0xa8, 0xc4},
    {0xd8, 0x2fc},
    {0x32c, 0x330}, {0x42c, 0x42c}, {0x4e8, 0x4e8},
    {0x4f0, 0x67c},
    {0x6f8, 0x6fc}, {0x720, 0x720}, {0x880, 0x880}, {0xa00, 0xa04}, {0xd04, 0xd04}, {0x109c, 0x10a0},
    {0x10f0, 0x10f0},
    {0x1128, 0x1130},
    {0x11b8, 0x124c},
    {0x12d4, 0x12d4}, {0x12e8, 0x12e8},
    {0x15fc, 0x162c},   // v7.254 (SPEC-families2 4.1): +0x162c = the owned-content word (NP-R4)
    {0x1844, 0x184c},
    {0x1ad0, 0x1ad0}, {0x1c54, 0x1c58}, {0x1d78, 0x1d78},
    {0x1e9c, 0x1eac},
    {0x1ebc, 0x1ec0},
    {0x1f08, 0x1f38},
    {0x244c, 0x244c},
};

// reverse k bytes at p
U3X_FN void reverse(uint8_t *p, uint32_t k) {
    for (uint32_t i = 0, j = k - 1; i < j; ++i, --j) {
        const uint8_t t = p[i];
        p[i] = p[j];
        p[j] = t;
    }
}

}  // namespace s05b

// ---- 5.1: party locked (SES lock bit or the party-locked setting)
extern "C" U3X_FN int u3x_join_locked(uintptr_t base) {
    if (at<uint32_t>(base + s05b::SES + 0x204) & 1) return 1;
    return at<uint8_t>(base + s05b::PARTY_LOCK) != 0 ? 1 : 0;
}

// ---- 5.2: send the 0x10c answer (u64 party, flag byte, rest zero)
extern "C" U3X_FN void u3x_join_answer(uintptr_t base, const uint8_t *id, uint64_t party, uint8_t flag) {
    uint8_t buf[16];
    for (int i = 0; i < 16; ++i) buf[i] = 0;
    for (int i = 0; i < 8; ++i) buf[i] = static_cast<uint8_t>(party >> (8 * i));
    buf[8] = flag;
    u3x_queue_send(base, id, 0x10c, buf, 16);
}

// ---- 5.3: party id to answer with (0 in matchmaking mode)
extern "C" U3X_FN uint64_t u3x_join_party_reply(uintptr_t base) {
    if (at<uint32_t>(base + s05b::NET_MODE) == 1) return 0;
    return at<uint64_t>(base + s05b::SES + 0x18);
}

// ---- 5.4: in a party and in a state that can answer now
extern "C" U3X_FN int u3x_join_can_accept(uint8_t *ps, uint32_t state) {
    if (rd<uint8_t>(ps, 0xc8) == 0 || rd<uint64_t>(ps, 0x18) == 0) return 0;
    switch (state) {
    case 0: case 1: case 2: case 5: case 7: return 0;
    default: return 1;
    }
}

// ---- 5.5: the host's answer to a join request (0x10b)
extern "C" U3X_FN int u3x_join_host_answer(uintptr_t base, const uint8_t *id, const uint8_t *d, int32_t n) {
    using namespace s05b;
    uint8_t *ses = reinterpret_cast<uint8_t *>(base + SES);
    const uint32_t st = rd<uint32_t>(ses, 0x1338);
    const uint32_t mode = at<uint32_t>(base + NET_MODE);
    const bool pc = n >= 11 && d[9] == 0x4a;
    const bool fresh = pc && d[10] == 2;

    u3h_fj_note(t_from, id, t_state, static_cast<int32_t>(st));

    if (u3x_join_locked(base)) {
        u3x_join_answer(base, id, 0, d[8]);   // flag read at the answer
        u3h_fj_note(t_from, id, t_locked, -1);
        return 1;
    }
    const uint64_t match_room = at<uint64_t>(base + MATCH_SES + 0x18);
    // v7.254 fam (SPEC-families PL-R1): a PS3 requester is accepted while this PC owns or plays in a match room, as
    // PS3 1.19 does; the party's member-joined step then sends it 0x11b (PS4 code, pm, A7). The v7.245 refusal is gone.
    if (mode == 1 || (ext_ea()[94] != 0 && match_room != 0)) {
        u3x_join_answer(base, id, 0, d[8]);   // flag read at the answer
        u3h_fj_note(t_from, id, t_mm, static_cast<int32_t>(mode));
        return 1;
    }
    if (st == 0 && rd<uint8_t>(ses, 0x12ec) != 0) {
        u3x_join_answer(base, id, 0, d[8]);   // flag read at the answer
        u3h_fj_note(t_from, id, t_attr, static_cast<int32_t>(mode));
        return 1;
    }
    if (st == 6 && u3x_join_can_accept(ses, st)) {   // v7.254 fam (PL-R1): PS3 answers in a party in state 6 only
        if (fresh && st == 6) {
            int members = 0;
            for (uint32_t i = 0; i < 10; ++i)
                if (rd<uint8_t>(ses, 0x680 + 0x120 * i + 0x25) != 0) ++members;
            if (members <= 1 && at<uint64_t>(base + MATCH_SES + 0x18) == 0) {
                ses[0x1334] = 1;   // leave asked
                u3x_join_hold(base, id, d);
                u3h_fj_note(t_from, id, t_fresh, -1);
                return 1;
            }
        }
        const uint64_t p = u3x_join_party_reply(base);   // reads the mode again (kept)
        if (pc && p != 0) u3h_join_info_send(base, id);
        u3x_join_answer(base, id, p, d[8]);   // flag read after the info send
        if (p != 0) u3h_fj_note(t_from, id, t_acc, static_cast<int32_t>(st));
        else u3h_fj_note(t_from, id, t_zero, -1);
        return st != 6 ? 1 : 0;   // state 6: also queued for the game
    }
    if (st == 0) {
        *u3h_join_request_pc() = pc ? 1 : 0;
        u3h_fj_note(t_from, id, t_game, -1);
        return 0;
    }
    u3x_join_hold(base, id, d);
    u3h_fj_note(t_from, id, t_held, static_cast<int32_t>(st));
    return 1;
}

// ---- 5.6: the net player record whose net player id is the late-join slot handle
extern "C" U3X_FN uint8_t *u3x_jip_slot_player(uintptr_t base, uint32_t handle) {
    using namespace s05b;
    if (handle == 0) return nullptr;
    for (uint32_t k = 0; k < 10; ++k) {
        uint8_t *np = reinterpret_cast<uint8_t *>(base + NET_PLAYERS + k * NET_PLAYER_SIZE);
        if (u3x_net_player_id(np) == handle) return np;
    }
    return nullptr;
}

// ---- 5.7: write a linked peer's address and handle into every matching connection-table entry
extern "C" U3X_FN void u3x_cm_fill(uintptr_t base, const char *name, uint32_t ip, uint32_t port, uint32_t handle) {
    using namespace s05b;
    uint8_t *table = reinterpret_cast<uint8_t *>(base + CONN_TABLE);
    if (table[0x4db4] != 0) return;   // LAN mode
    for (uint32_t i = 0; i < 32; ++i) {
        uint8_t *e = table + 8 + i * 0x220;
        if (e[4] == 0) continue;
        const char *en = reinterpret_cast<const char *>(e + 7);
        bool same = true;
        for (uint32_t c = 0; c < NAME_LEN; ++c) {
            if (en[c] != name[c]) { same = false; break; }
            if (en[c] == 0) break;
        }
        if (!same) continue;
        *reinterpret_cast<uint32_t *>(e + 0x2c) = ip;
        *reinterpret_cast<uint16_t *>(e + 0x30) = static_cast<uint16_t>(port);
        *reinterpret_cast<uint32_t *>(e + 0x34) = handle;
    }
}

// ---- 6.1: multiplayer record between big-endian (server) and little-endian (game)
extern "C" U3X_FN void u3x_record_swap(uint8_t *d, const uint8_t *s) {
    using namespace s05b;
    if (d != s)
        for (uint32_t i = 0; i < RECORD_SIZE; ++i) d[i] = s[i];
    for (const Range &r : record_words)
        for (uint32_t off = r.first; off <= r.last; off += 4) reverse(d + off, 4);
}

// ---- 6.2: one NP message's data between PS3 and PS4 byte order
extern "C" U3X_FN void u3x_np_message_swap(uint32_t type, uint8_t *d, uint32_t n) {
    using s05b::reverse;
    switch (type) {
    case 0x10b: case 0x10c: case 0x116: case 0x103:
        if (n >= 8) reverse(d, 8);
        break;
    case 0x102: case 0x113: case 0x11b:
        if (n >= 0x30) reverse(d + 0x28, 8);
        break;
    case 0x11d:
        if (n == 0x30) {
            reverse(d, 4);
            reverse(d + 8, 8);
            reverse(d + 0x28, 8);
        }
        break;
    default:
        break;
    }
}

// ---- 6.3: the 0x60-byte presence data
extern "C" U3X_FN void u3x_presence_swap(uint8_t *d) {
    using s05b::reverse;
    reverse(d + 0x0, 4);
    for (uint32_t off = 0xc; off <= 0x18; off += 4) reverse(d + off, 4);
    for (uint32_t off = 0x30; off <= 0x54; off += 4) reverse(d + off, 4);
    reverse(d + 0x20, 8);
    reverse(d + 0x28, 8);
    reverse(d + 0x58, 8);
}
// ===== r2 end S05/part_b.cpp =====
}  // namespace r2_S05

namespace r2_S05 {
// ===== r2 begin S05/part_c.cpp =====
// S05 part C: online thread protocol pieces. The other player's profile download, the report / heartbeat /
// leaderboard request lines, one leaderboard exchange with its reply rows, and the own-profile download retries.
// Written from specs_private\S05_online_leftovers.md (sections 2.3, 3.4, 3.5, 7) and G16 4.7. No server detail is
// held here: addresses, service ports, the profile host text and the session value all come through the exports.

// ---- functions of other groups and of the C part (declared as the spec gives them)
extern "C" {
void *u3h_rc(void *m, int field);
uint64_t u3h_net_connect(uint32_t ip, uint32_t port);
int u3h_net_sendall(uint64_t f, const uint8_t *p, int n);
int u3h_net_recv(uint64_t f, void *b, int n, int flags);
void u3h_net_close(uint64_t f);
int u3h_net_error(void);
int u3h_hello(void *m, uint64_t f, const char *name);
uint32_t u3h_default_port(int which);
void u3h_utc(uint16_t *st);
const char *u3h_profile_host(void);
int u3h_unseal(uint8_t *record);
void u3h_sleep_ms(uint32_t ms);
uint32_t u3x_lz_decode(const uint8_t *in, uint32_t in_len, uint8_t *out, uint32_t cap);
int u3x_frame_seal(uint8_t *out, const uint8_t *data, uint32_t length, uint32_t counter, const uint8_t *key);
int u3x_frame_open(uint8_t *frame, uint32_t total, uint32_t counter, const uint8_t *key);
uint32_t u3x_base64(char *out, const uint8_t *data, uint32_t length);
uint8_t u3x_base64_value(char c);
void u3x_profile_fetch(void *m, uint32_t ip);
}

namespace s05c {

// online block field numbers (u3h_rc)
enum Field : int {
    F_NAME = 0, F_REPLY = 1, F_OWN_STATE = 4, F_WRITE = 20, F_HELLO_REPLY = 27, F_HELLO_VALUE = 28,
    F_SESSION = 31, F_REPORT_ADDR = 35, F_OX_RECORD = 37, F_OX_STATE = 38, F_OX_NAME = 39,
};

constexpr uint64_t NO_SOCKET = ~0ull;
// The well-known TCP port of plain HTTP (IANA service "http"): a protocol number, the same one the profile upload
// uses (G16 3.1); not a server detail.
constexpr uint32_t HTTP_PORT = 80;

constexpr uint32_t REPLY_MAX = 0x2fff;      // bytes received at most into the 0x3000-byte reply buffer
constexpr uint32_t RECORD_SIZE = 0x2828;
constexpr uint32_t LB_LIMIT = 2040;         // a leaderboard line grows only while shorter than this
constexpr uint32_t LB_MAX_NAMES = 102;

// other-record states (field 38)
constexpr uint32_t OX_GOT = 1, OX_NONE = 2, OX_FAILED = 3;

// ---- protocol texts
U3X_RO const char t_get[] = "GET /profiles/";
U3X_RO const char t_path_end[] = "/profile.86 HTTP/1.1\r\nHost: ";
U3X_RO const char t_date[] = "\r\nDate: ";
U3X_RO const char t_tail[] = " GMT\r\nConnection: close\r\nUser-Agent: DNTG-HTTPC/1.1\r\n\r\n";
U3X_RO const char t_days[] = "SunMonTueWedThuFriSat";
U3X_RO const char t_months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
U3X_RO const char t_report[] = "report ";
U3X_RO const char t_heartbeat[] = "heartbeat ";
U3X_RO const char t_matchmaking[] = "matchmaking";
U3X_RO const char t_menu[] = "menu";
U3X_RO const char t_hb_fields[] = ",,0,0,0,-1,2,-1,0,0,1,1,1,1,br";
U3X_RO const char t_lb_get[] = "leaderboard-get ";
U3X_RO const char t_lb_range[] = "leaderboard-range ";
U3X_RO const char t_lb_update[] = "leaderboard-update ";
U3X_RO const char t_one[] = " 1";
U3X_RO const char t_lb_service[] = "leaderboard-server";

U3X_FN uint32_t be32(const uint8_t *p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
U3X_FN bool is_digit(char c) { return c >= '0' && c <= '9'; }

// ---- text building

// appends the characters of t up to its zero, at most max of them; returns the new length
U3X_FN uint32_t put(char *o, uint32_t n, const char *t, uint32_t max) {
    for (uint32_t k = 0; k < max && t[k]; ++k) o[n++] = t[k];
    return n;
}
U3X_FN uint32_t put_all(char *o, uint32_t n, const char *t) { return put(o, n, t, 0xffffffffu); }

// the same with the leaderboard line limit: a character goes in only while the line is shorter than 2040
U3X_FN uint32_t lb_put(char *o, uint32_t n, const char *t, uint32_t max) {
    for (uint32_t k = 0; k < max && t[k] && n < LB_LIMIT; ++k) o[n++] = t[k];
    return n;
}
U3X_FN uint32_t lb_char(char *o, uint32_t n, char c) {
    if (n < LB_LIMIT) o[n++] = c;
    return n;
}
// a number in decimal: an optional '-', then the magnitude, most significant digit first
U3X_FN uint32_t lb_number(char *o, uint32_t n, bool negative, uint64_t magnitude) {
    if (negative) n = lb_char(o, n, '-');
    char d[20];
    int k = 0;
    do {
        d[k++] = static_cast<char>('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude);
    while (k && n < LB_LIMIT) o[n++] = d[--k];
    return n;
}

// two characters: '0' advanced by (v div 10), then the digit v mod 10
U3X_FN uint32_t put_two(char *o, uint32_t n, uint16_t v) {
    o[n++] = static_cast<char>('0' + v / 10);
    o[n++] = static_cast<char>('0' + v % 10);
    return n;
}

// the download request (G16 3.8) for profile id `id` into o (320 bytes); returns its length. The profile host text is
// asked before the clock; the host text is cut at 174 characters (G16 Clarification 13).
U3X_FN uint32_t http_request(char *o, const char *id) {
    const char *host = u3h_profile_host();
    uint16_t st[8];
    for (int k = 0; k < 8; ++k) st[k] = 0;
    u3h_utc(st);
    const uint16_t year = st[0], month = st[1], weekday = st[2], day = st[3];
    const uint16_t hour = st[4], minute = st[5], second = st[6];

    uint32_t n = put_all(o, 0, t_get);
    n = put(o, n, id, 16);
    n = put_all(o, n, t_path_end);
    n = put(o, n, host, 174);
    n = put_all(o, n, t_date);
    const char *wd = t_days + 3 * (weekday % 7);
    o[n++] = wd[0]; o[n++] = wd[1]; o[n++] = wd[2];
    o[n++] = ',';
    o[n++] = ' ';
    n = put_two(o, n, day);
    o[n++] = ' ';
    const char *mo = t_months + 3 * ((month + 11u) % 12u);
    o[n++] = mo[0]; o[n++] = mo[1]; o[n++] = mo[2];
    o[n++] = ' ';
    o[n++] = static_cast<char>('0' + (year / 1000) % 10);
    o[n++] = static_cast<char>('0' + (year / 100) % 10);
    o[n++] = static_cast<char>('0' + (year / 10) % 10);
    o[n++] = static_cast<char>('0' + year % 10);
    o[n++] = ' ';
    n = put_two(o, n, hour);
    o[n++] = ':';
    n = put_two(o, n, minute);
    o[n++] = ':';
    n = put_two(o, n, second);
    return put_all(o, n, t_tail);
}

// ---- HTTP reply reading (G16 4.7 steps 8 to 11), on the reply buffer r with g bytes and r[g] = 0

// status: the decimal digits right after the first space (0 when none)
U3X_FN uint32_t http_status(const uint8_t *r, uint32_t g) {
    uint32_t i = 0;
    while (i < g && r[i] != ' ') ++i;
    if (i >= g) return 0;
    uint32_t s = 0;
    for (++i; i < g && is_digit(static_cast<char>(r[i])); ++i) s = s * 10 + (r[i] - '0');
    return s;
}

// header end: 4 + the first index of "\r\n\r\n", 0 when none
U3X_FN uint32_t http_header_end(const uint8_t *r, uint32_t g) {
    for (uint32_t i = 0; i + 3 < g; ++i)
        if (r[i] == '\r' && r[i + 1] == '\n' && r[i + 2] == '\r' && r[i + 3] == '\n') return i + 4;
    return 0;
}

// header scan: Content-Length digits (added up over every matching place) and the chunked mark
U3X_FN void http_header_scan(const uint8_t *r, uint32_t h, uint32_t *length, bool *chunked) {
    uint32_t l = 0;
    bool c = false;
    for (uint32_t i = 0; i + 16 < h; ++i) {
        if ((r[i] == 'C' || r[i] == 'c') && r[i + 7] == '-' && (r[i + 8] == 'L' || r[i + 8] == 'l') && r[i + 14] == ':') {
            uint32_t j = i + 15;
            while (r[j] == ' ') ++j;
            for (; is_digit(static_cast<char>(r[j])); ++j) l = l * 10 + (r[j] - '0');
        }
        if ((r[i] == 'T' || r[i] == 't') && r[i + 8] == '-' && (r[i + 9] == 'E' || r[i + 9] == 'e') && r[i + 17] == ':') {
            for (uint32_t j = i + 18; j < h; ++j)
                if (r[j] == 'c' && r[j + 1] == 'h' && r[j + 2] == 'u') { c = true; break; }
        }
    }
    *length = l;
    *chunked = c;
}

// joins the chunks of a chunked body in place to its front; returns the joined size
U3X_FN uint32_t http_unchunk(uint8_t *b, uint32_t z) {
    uint32_t p = 0, o = 0;
    while (p < z) {
        uint32_t x = 0;
        for (; p < z && b[p] != '\r'; ++p) {
            const uint32_t c = b[p];
            const uint32_t v = c >= 0x61 ? c - 0x57 : c >= 0x41 ? c - 0x37 : c - 0x30;
            x = x * 16 + v;
        }
        p += 2;
        if (x == 0 || uint64_t(p) + x > z) break;   // tested without 32-bit wrap (G16 Clarification 17)
        for (uint32_t k = 0; k < x; ++k) b[o + k] = b[p + k];
        o += x;
        p += x + 2;
    }
    return o;
}

// ---- the other player's profile download (S05 7.2 = G16 4.7 with the differences listed there)

U3X_FN void set_state(uint32_t *state, uint32_t v) { __atomic_store_n(state, v, __ATOMIC_RELAXED); }

// v7.228: the state stays "running" (the caller's 0x11) until the answer; it was set to idle here first, which let the game
// thread hand the slot to another player's request mid-download and then take this record as that player's.
U3X_FN void ox_download(void *m, uint32_t ip, uint32_t *state) {
    if (ip == 0) { set_state(state, OX_FAILED); return; }

    const uint64_t f = u3h_net_connect(ip, HTTP_PORT);
    if (f == NO_SOCKET) { set_state(state, OX_FAILED); return; }

    // the other player's name is read right after the connect, before the host text and the clock are asked
    char name[17];
    const uint32_t name_length = put(name, 0, static_cast<const char *>(u3h_rc(m, F_OX_NAME)), 16);
    name[name_length] = 0;

    char request[320];
    const uint32_t request_length = http_request(request, name);
    if (u3h_net_sendall(f, reinterpret_cast<const uint8_t *>(request), static_cast<int>(request_length)) == 0) {
        u3h_net_close(f);
        set_state(state, OX_FAILED);
        return;
    }

    // receive until the peer closes, an error, or the buffer is full; a failing receive's error is asked but kept
    // nowhere (no diagnostic word is written by this download)
    uint8_t *r = static_cast<uint8_t *>(u3h_rc(m, F_REPLY));
    uint32_t g = 0;
    for (;;) {
        const int k = u3h_net_recv(f, r + g, static_cast<int>(REPLY_MAX - g), 0);
        if (k == 0) break;
        if (k < 0) { (void)u3h_net_error(); break; }
        g += static_cast<uint32_t>(k);
        if (g >= REPLY_MAX) break;
    }
    u3h_net_close(f);
    r[g] = 0;

    const uint32_t status = http_status(r, g);
    const uint32_t h = http_header_end(r, g);
    uint32_t content_length;
    bool chunked;
    http_header_scan(r, h, &content_length, &chunked);
    uint8_t *body = r + h;
    uint32_t z = h ? g - h : 0;
    if (chunked) z = http_unchunk(body, z);
    else if (content_length != 0 && content_length < z) z = content_length;

    if (status == 404) { set_state(state, OX_NONE); return; }
    if (status != 200 || z == 0) { set_state(state, OX_FAILED); return; }

    uint8_t *record = static_cast<uint8_t *>(u3h_rc(m, F_OX_RECORD));
    if (u3x_lz_decode(body, z, record, RECORD_SIZE) != RECORD_SIZE || be32(record) != 0x56) {
        set_state(state, OX_FAILED);
        return;
    }
    if (u3h_unseal(record) == 0) { set_state(state, OX_FAILED); return; }
    // range checks: legacy level, selected loadout, second experience word
    if (be32(record + 0x1618) > 5 || be32(record + 0xf8) > 4 || be32(record + 0x500) >= 0x10000000u) {
        set_state(state, OX_FAILED);
        return;
    }
    __atomic_store_n(state, OX_GOT, __ATOMIC_RELEASE);   // the very last store
}

// ---- leaderboard exchange (S05 7.3) and reply rows (7.4)

// receives until `want` bytes are in b (got already there); false when a receive answers 0 or less
U3X_FN bool recv_until(uint64_t f, uint8_t *b, uint32_t got, uint32_t want) {
    while (got < want) {
        const int k = u3h_net_recv(f, b + got, static_cast<int>(want - got), 0);
        if (k <= 0) return false;
        got += static_cast<uint32_t>(k);
    }
    return true;
}

// the leading decimal digits of t, modulo 2^64
U3X_FN uint64_t leading_number(const char *t) {
    uint64_t v = 0;
    for (; is_digit(*t); ++t) v = v * 10 + static_cast<uint64_t>(*t - '0');
    return v;
}

// base64 text t into the 0x40-byte blob (already zero): stops at the token end, '=', a character without a value,
// or when 0x40 bytes are complete; each character's bits go right after the previous ones
U3X_FN void blob_decode(const char *t, uint8_t *blob) {
    uint32_t bit = 0;
    for (; *t && bit < 0x40 * 8; ++t) {
        if (*t == '=') break;
        const uint8_t v = u3x_base64_value(*t);
        if (v == 0xff) break;
        for (int b = 5; b >= 0; --b, ++bit)
            if (((v >> b) & 1) && bit < 0x40 * 8) blob[bit >> 3] |= static_cast<uint8_t>(0x80u >> (bit & 7));
    }
}

// the 16 words of a 0x40-byte stats blob between the server's byte order (PS3: most significant byte first) and
// this machine's (GitHub #44: deaths, time played and the rank icon are words of the blob)
U3X_FN void blob_swap(uint8_t *blob) {
    for (uint32_t i = 0; i < 0x40; i += 4) {
        const uint8_t a = blob[i], b = blob[i + 1];
        blob[i] = blob[i + 3];
        blob[i + 1] = blob[i + 2];
        blob[i + 2] = b;
        blob[i + 3] = a;
    }
}

// one reply row from the text after the '+'. A leaderboard-get row is "<rank from 0> <name> <score> <blob>"; a
// leaderboard-range row is "<name> <score> <blob>" and its place is its position: first + its index + 1 (GitHub #44,
// as PS3 1.19 reads them)
U3X_FN void read_row(char *t, bool ranked, uint32_t first, uint8_t *const *rows, uint8_t *const *blobs,
                     const uint32_t *max, uint32_t *count) {
    char *token[4];
    uint32_t tokens = 0;
    while (tokens < 4) {
        while (*t == ' ') ++t;
        if (*t == 0) break;
        token[tokens++] = t;
        while (*t && *t != ' ') ++t;
        if (*t == ' ') *t++ = 0;
    }
    const uint32_t at = ranked ? 1 : 0;           // the name's token
    if (tokens < at + 2 || *count >= *max) return;   // max read from the slot here
    uint8_t *const row_buffer = *rows;          // row buffer address read from the slot here, for each row
    if (row_buffer == nullptr) return;

    const uint32_t k = *count;
    uint8_t *row = row_buffer + 0x80 * k;
    for (uint32_t i = 0; i < 0x80; ++i) row[i] = 0;
    *reinterpret_cast<uint32_t *>(row + 0x5c) =
        ranked ? static_cast<uint32_t>(leading_number(token[0])) + 1 : first + k + 1;
    for (uint32_t i = 0; i < 0x5b && token[at][i]; ++i) row[i] = static_cast<uint8_t>(token[at][i]);
    const char *s = token[at + 1];
    const bool negative = *s == '-';
    if (negative) ++s;
    const uint64_t magnitude = leading_number(s);
    *reinterpret_cast<int64_t *>(row + 0x70) = static_cast<int64_t>(negative ? 0 - magnitude : magnitude);

    uint8_t *const blob_buffer = *blobs;        // blob buffer address read from the slot here, for each row
    if (blob_buffer != nullptr) {
        uint8_t *blob = blob_buffer + 0x40 * k;
        for (uint32_t i = 0; i < 0x40; ++i) blob[i] = 0;
        if (tokens > at + 2) {
            blob_decode(token[at + 2], blob);
            blob_swap(blob);
        }
    }
    *count = k + 1;
}

// the <first> of a "leaderboard-range <board> <first> <last> 1" line
U3X_FN uint32_t range_first(const char *line) {
    uint32_t field = 0;
    for (; *line && field < 2; ++line)
        if (*line == ' ') {
            while (line[1] == ' ') ++line;
            ++field;
        }
    return static_cast<uint32_t>(leading_number(line));
}

// the request / reply part, on socket f; -1 on any failure
U3X_FN int32_t lb_talk(void *m, uint64_t f, const char *line, const uint32_t *length, const uint32_t *kind,
                       uint8_t *const *rows, uint8_t *const *blobs, const uint32_t *max, uint32_t *count) {
    if (u3h_hello(m, f, t_lb_service) <= 0) return -1;

    const uint8_t *key = static_cast<const uint8_t *>(u3h_rc(m, F_SESSION));
    uint8_t *w = static_cast<uint8_t *>(u3h_rc(m, F_WRITE));
    const uint32_t counter = be32(static_cast<const uint8_t *>(u3h_rc(m, F_HELLO_REPLY)) + 4);
    // the line and its length are read from the slot here
    const int frame = u3x_frame_seal(w, reinterpret_cast<const uint8_t *>(line), *length, counter, key);
    if (u3h_net_sendall(f, w, frame) == 0) return -1;

    uint8_t *b = static_cast<uint8_t *>(u3h_rc(m, F_REPLY));
    if (!recv_until(f, b, 0, 4)) return -1;
    if (b[0] != 0x33 || b[1] >= 4) return -1;
    const uint32_t d = uint32_t(b[2]) * 256 + b[3];
    const uint32_t total = 0x14 + ((d + b[1] + 3) & ~3u);
    if (total >= 0x2f00) return -1;
    if (!recv_until(f, b, 4, total)) return -1;

    const int n = u3x_frame_open(b, total, *static_cast<const uint32_t *>(u3h_rc(m, F_HELLO_VALUE)), key);
    if (n < 0) return -1;
    char *s = reinterpret_cast<char *>(b + 0x14);
    s[n] = 0;

    if (*kind == 3) return s[0] == '+' ? 0 : -1;   // kind read from the slot here

    // reply lines; each line feed becomes a zero, the last line may end without one. Kind 1 = leaderboard-get rows,
    // kind 2 = leaderboard-range rows (placed from the request's first row on)
    const bool ranked = *kind == 1;
    const uint32_t first = ranked ? 0 : range_first(line);
    char *ln = s;
    for (;;) {
        char *e = ln;
        while (*e && *e != '\n') ++e;
        const bool more = *e == '\n';
        if (more) *e = 0;
        if (ln[0] == '+' && ln[1] != 0) read_row(ln + 1, ranked, first, rows, blobs, max, count);
        if (!more) break;
        ln = e + 1;
    }
    return static_cast<int32_t>(*count);
}

}  // namespace s05c

// ---- exported functions

// downloads the other player's profile (name in field 39) into field 37; outcome in field 38
extern "C" U3X_FN void u3x_ox_fetch(void *m, uint32_t ip) {
    s05c::ox_download(m, ip, static_cast<uint32_t *>(u3h_rc(m, s05c::F_OX_STATE)));
}

// "report <me> <who> <why>\n"
extern "C" U3X_FN uint32_t u3x_report_line(char *line, const char *me, const char *who, const char *why) {
    using namespace s05c;
    uint32_t n = put_all(line, 0, t_report);
    n = put(line, n, me, 16);
    line[n++] = ' ';
    n = put(line, n, who, 16);
    line[n++] = ' ';
    for (uint32_t k = 0; k < 64 && why[k] && n < 150; ++k) line[n++] = why[k];
    line[n++] = '\n';
    return n;
}

// "heartbeat <me> matchmaking|menu<field list>\n"
extern "C" U3X_FN uint32_t u3x_heartbeat_line(char *line, const char *me, int matchmaking) {
    using namespace s05c;
    uint32_t n = put_all(line, 0, t_heartbeat);
    n = put(line, n, me, 16);
    line[n++] = ' ';
    n = put_all(line, n, matchmaking ? t_matchmaking : t_menu);
    n = put_all(line, n, t_hb_fields);
    line[n++] = '\n';
    return n;
}

// "leaderboard-get <board> 1[ <name>]...\n" with at most 102 names; empty name fields are left out
extern "C" U3X_FN uint32_t u3x_lbs_get_line(char *line, uint32_t board, const char *names, uint32_t n) {
    using namespace s05c;
    uint32_t len = lb_put(line, 0, t_lb_get, 0xffffffffu);
    len = lb_number(line, len, false, board);
    len = lb_put(line, len, t_one, 0xffffffffu);
    const uint32_t count = n < LB_MAX_NAMES ? n : LB_MAX_NAMES;
    for (uint32_t k = 0; k < count; ++k) {
        const char *name = names + 0x24 * k;
        if (name[0] == 0) continue;
        len = lb_char(line, len, ' ');
        len = lb_put(line, len, name, 16);
    }
    return lb_char(line, len, '\n');
}

// "leaderboard-range <board> <first> <last> 1\n"
extern "C" U3X_FN uint32_t u3x_lbs_range_line(char *line, uint32_t board, uint32_t first, uint32_t last) {
    using namespace s05c;
    uint32_t len = lb_put(line, 0, t_lb_range, 0xffffffffu);
    len = lb_number(line, len, false, board);
    len = lb_char(line, len, ' ');
    len = lb_number(line, len, false, first);
    len = lb_char(line, len, ' ');
    len = lb_number(line, len, false, last);
    len = lb_put(line, len, t_one, 0xffffffffu);
    return lb_char(line, len, '\n');
}

// "leaderboard-update <board> <name> <score> <base64 of the 0x40-byte blob>\n"
extern "C" U3X_FN uint32_t u3x_lbs_update_line(char *line, uint32_t board, const char *name, int64_t score,
                                               const uint8_t *blob64) {
    using namespace s05c;
    uint32_t len = lb_put(line, 0, t_lb_update, 0xffffffffu);
    len = lb_number(line, len, false, board);
    len = lb_char(line, len, ' ');
    len = lb_put(line, len, name, 16);
    len = lb_char(line, len, ' ');
    const uint64_t raw = static_cast<uint64_t>(score);
    len = lb_number(line, len, score < 0, score < 0 ? 0 - raw : raw);
    len = lb_char(line, len, ' ');
    uint8_t zero[0x40];
    if (blob64 == nullptr) {
        for (uint32_t i = 0; i < 0x40; ++i) zero[i] = 0;
        blob64 = zero;
    }
    uint8_t sent[0x40];   // the server keeps the blob in PS3's byte order (GitHub #44)
    for (uint32_t i = 0; i < 0x40; ++i) sent[i] = blob64[i];
    blob_swap(sent);
    char text[96];
    u3x_base64(text, sent, 0x40);
    len = lb_put(line, len, text, 0xffffffffu);
    return lb_char(line, len, '\n');
}

// one leaderboard request over its own connection to the report service address on the hello services' fallback
// port; rows read into the buffers whose addresses *rows / *blobs hold (read per row), from *count on. Result: rows in the buffers (get / range), 0 for an accepted
// update, -1 failed.
extern "C" U3X_FN int32_t u3x_lbs_exchange(void *m, const char *line, const uint32_t *length, const uint32_t *kind,
                                           uint8_t *const *rows, uint8_t *const *blobs, const uint32_t *max, uint32_t *count) {
    using namespace s05c;
    const uint32_t address = *static_cast<const uint32_t *>(u3h_rc(m, F_REPORT_ADDR));
    if (address == 0) return -1;
    // (in the helper's code section when the compiler keeps it a function of its own)
    auto one = [&](const char *text, const uint32_t *n) __attribute__((section(".text.ext"))) -> int32_t {
        const uint64_t f = u3h_net_connect(address, u3h_default_port(0));
        if (f == NO_SOCKET) return -1;
        const int32_t result = lb_talk(m, f, text, n, kind, rows, blobs, max, count);
        u3h_net_close(f);
        return result;
    };
    if (*kind != 1) return one(line, length);

    // GitHub #44: a leaderboard-get names at most 16 players, as PS3 1.19 sends them (the friends board names more);
    // a longer list goes out as several requests whose rows are all kept
    uint32_t head = 0;   // "leaderboard-get <board> 1": up to the end of its third field
    for (uint32_t field = 0; head < *length && line[head] != '\n'; ++head)
        if (line[head] == ' ' && ++field == 3) break;
    char part[LB_LIMIT + 8];
    int32_t answered = -1;
    uint32_t at = head;
    do {
        uint32_t n = 0, names = 0;
        for (; n < head; ++n) part[n] = line[n];
        while (names < 16 && at < *length && line[at] == ' ') {
            uint32_t end = at + 1;
            while (end < *length && line[end] != ' ' && line[end] != '\n') ++end;
            for (uint32_t k = at; k < end; ++k) part[n++] = line[k];
            at = end;
            ++names;
        }
        part[n++] = '\n';
        const int32_t r = one(part, &n);
        if (r >= 0) answered = r;
    } while (at < *length && line[at] == ' ');
    return answered < 0 ? -1 : static_cast<int32_t>(*count);
}

// the own-profile download with PS3's repeat rule (v7.252, SPEC-profile-download 3.2): up to three GETs in total;
// "no profile yet" from a 404 (step 7) asks again after 100 ms, from an empty 200 (step 10) at once; any other answer
// is final. After the third such answer the state is already 2 (no profile: the game's defaults).
extern "C" U3X_FN void u3x_pf_fetch(void *m, uint32_t ip) {
    const uint32_t *step = reinterpret_cast<const uint32_t *>(u3h_ext() + 0x4450) + 105;   // ec[105], the download step
    for (int t = 0; t < 3; ++t) {
        u3x_profile_fetch(m, ip);
        if (__atomic_load_n(static_cast<uint32_t *>(u3h_rc(m, s05c::F_OWN_STATE)), __ATOMIC_ACQUIRE) != 2) return;
        if (*step == 7) {
            if (t < 2) u3h_sleep_ms(100);
        } else if (*step != 10) {
            return;   // version word or seal refused: defaults, no repeat
        }
    }
}
// ===== r2 end S05/part_c.cpp =====
}  // namespace r2_S05

namespace r2_S10 {
// ===== r2 begin S10/part_a.cpp =====
// S10 part A: the net-version family test, the key check, the friend presence data test.

extern "C" uint32_t u3h_fr_key(uintptr_t base);     // our own net version word; keeps the game's copy current
extern "C" uint32_t u3h_key_family(int which);      // 0 = retail, 1 = beta/demo: family in bits 8..31, low byte 0
                                                    // (0xffffffff when not available: then nothing matches)
extern "C" int u3x_key_family_ok(uint32_t key);
extern "C" int u3x_key_ok(uintptr_t base, uint32_t key);
extern "C" uint8_t *u3x_fr_pdata(uintptr_t base, uint8_t *e);

namespace s10 {
constexpr uint32_t FAMILY_MASK = 0xffffff00u;   // bits 8..31 of a net version word
constexpr uintptr_t PDATA_OFF = 0x128;          // presence data record in a friend entry
constexpr uintptr_t PDATA_SIZE_OFF = 0x1a8;     // its size (u64)
constexpr uint64_t PDATA_SIZE = 0x60;
}  // namespace s10

// Pure test: does the word belong to the retail or the beta/demo family (version byte ignored)?
extern "C" U3X_FN int u3x_key_family_ok(uint32_t key) {
    const uint32_t family = key & s10::FAMILY_MASK;
    return (family == u3h_key_family(0) || family == u3h_key_family(1)) ? 1 : 0;
}

// Key check: first bring the game's own word up to date (every call), then the family test.
extern "C" U3X_FN int u3x_key_ok(uintptr_t base, uint32_t key) {
    (void)u3h_fr_key(base);
    return u3x_key_family_ok(key);
}

// The friend entry's presence data when it is a full record of this game, else null. Size test first.
extern "C" U3X_FN uint8_t *u3x_fr_pdata(uintptr_t base, uint8_t *e) {
    if (rd<uint64_t>(e, s10::PDATA_SIZE_OFF) != s10::PDATA_SIZE) return nullptr;
    return u3x_key_ok(base, rd<uint32_t>(e, s10::PDATA_OFF)) ? e + s10::PDATA_OFF : nullptr;
}
// ===== r2 end S10/part_a.cpp =====
}  // namespace r2_S10

// ===== end of r2 private groups =====

// ===== private interim exports =====
// Interim bodies of private exports (INTEGRATION-PLAN.md section 4.4), e.g. u3h_key_family until batch B13.
// G15 / G16 / S05: the fallback ports of the hello services (which 0: ticket, report, invite, heartbeat and leaderboard
// services) and of the session server (which 1), used when the server list file is missing. Moved here from the public
// C part and the old sign-in (the same two v7.212 values).
extern "C" U3X_FN uint32_t u3h_default_port(int which) { return which == 1 ? 6303u : 6300u; }
// S10 interim (INTEGRATION-PLAN.md 4.4, until B13): the two net-version families (bits 8..31; which 0 = retail, 1 =
// beta / demo) as v7.212 tested them; 0xffffffff for anything else. B13 reads them from the player's own PS3 EBOOT.
extern "C" U3X_FN uint32_t u3h_key_family(int which) {
    return which == 0 ? 0x13000000u : which == 1 ? 0x05000000u : 0xffffffffu;
}
// ===== end of private interim exports =====

// ===== v7.254 svc private: the online services' requests (ps3net/SPEC-services.md A14, N1..N3) =====
// The heartbeat, location and clan-tag filter requests of the community services and the parsers of their answers
// (master-server push text, the location answer, the sign-in's is-banned answer). One request at a time: the game
// thread posts it (u3x_svc_post), the RPCN thread runs it (u3x_svc_rc_tick, from the C part's hb_tick: hello to the
// service, one line, one answer) and the game thread takes the answer (u3x_svc_take). No server detail is held here:
// the address is the sign-in's (online block field 35), the port the hello services' port (u3h_default_port(0)), as
// the v7.80 heartbeat used them. Region D.
// ===== v7.254 svc private begin =====
#pragma clang section text=".text.d" rodata=".rodata.d"
extern "C" {
void *u3h_rc(void *m, int field);
uint64_t u3h_net_connect(uint32_t ip, uint32_t port);
void u3h_net_close(uint64_t f);
int u3h_net_sendall(uint64_t f, const uint8_t *p, int n);
int u3h_net_recv(uint64_t f, void *b, int n, int flags);
int u3h_hello(void *m, uint64_t f, const char *name);
int u3h_xchg(void *m, uint64_t f, const uint8_t *d, uint32_t n, uint8_t *o, uint32_t cap);
uint32_t u3h_default_port(int which);
void u3x_svc_rc_tick(void *m, uint32_t matchmaking);
}
namespace svcp {
enum : uint32_t { FREE = 0, POSTED = 1, RUNNING = 2, DONE = 3 };
constexpr int F_SERVICE_ADDRESS = 35;
constexpr uint64_t NO_SOCKET = ~0ull;
constexpr uint32_t LINE_MAX = 190;
struct Job { uint32_t st, kind, len; int32_t got; char line[200]; uint8_t reply[256]; };
U3X_BSS Job job;
U3X_BSS uint32_t mm;   // matchmaking runs (the C part's hb_mm, handed over by the RPCN thread)

SVC_RO const char s_heartbeat[] = "heartbeat-server", s_location[] = "location-server", s_filter[] = "vulgarity-server";
SVC_RO const char t_heartbeat[] = "heartbeat ", t_location[] = "get-location\n", t_filter[] = "filter ";
SVC_RO const char t_menu[] = "menu", t_matchmaking[] = "matchmaking", t_playing[] = "playing";
SVC_RO const char k_players[] = "playercount", k_daily[] = "dailycount", k_location[] = "location",
                  k_heartbeat[] = "heartbeat", k_next[] = "next";

SVC_FN uint32_t put(char *o, uint32_t n, const char *t, uint32_t max) {
    for (uint32_t k = 0; k < max && t[k] && n < LINE_MAX; ++k) o[n++] = t[k];
    return n;
}
SVC_FN uint32_t put_int(char *o, uint32_t n, int32_t v) {
    uint32_t u = static_cast<uint32_t>(v);
    if (v < 0) {
        if (n < LINE_MAX) o[n++] = '-';
        u = 0u - u;
    }
    char d[12];
    int k = 0;
    do { d[k++] = static_cast<char>('0' + u % 10); u /= 10; } while (u);
    while (k && n < LINE_MAX) o[n++] = d[--k];
    return n;
}
// "heartbeat <name> <activity>,<lang>,<d1>,...,<d12>,<cc>\n" (the language code is left empty, as v7.252 sent it)
SVC_FN uint32_t hb_line(char *o, const svc::Hb *h) {
    uint32_t n = put(o, 0, t_heartbeat, 16);
    n = put(o, n, h->me, 16);
    o[n++] = ' ';
    n = put(o, n, h->activity == svc::ACT_MATCHMAKING ? t_matchmaking : h->activity == svc::ACT_PLAYING ? t_playing : t_menu, 16);
    o[n++] = ',';
    o[n++] = ',';
    for (uint32_t i = 0; i < 12; i++) {
        n = put_int(o, n, h->d[i]);
        o[n++] = ',';
    }
    n = put(o, n, h->cc, 4);
    o[n++] = '\n';
    return n;
}

// the text's next token (bytes above the space)
struct Cur { const uint8_t *p, *e; };
SVC_FN bool tok(Cur &c, const uint8_t *&t, uint32_t &len) {
    while (c.p < c.e && *c.p <= ' ') c.p++;
    if (c.p >= c.e) return false;
    t = c.p;
    while (c.p < c.e && *c.p > ' ') c.p++;
    len = static_cast<uint32_t>(c.p - t);
    return true;
}
SVC_FN bool is(const uint8_t *t, uint32_t len, const char *w) {
    for (uint32_t k = 0; k < len; k++)
        if (w[k] != static_cast<char>(t[k])) return false;
    return w[len] == 0;
}
SVC_FN bool num(const uint8_t *t, uint32_t len, uint32_t &v) {
    v = 0;
    if (!len) return false;
    for (uint32_t k = 0; k < len; k++) {
        if (t[k] < '0' || t[k] > '9') return false;
        if (v < 100000000u) v = v * 10 + (t[k] - '0');
    }
    return true;
}
// a decimal number ([-+]digits[.digits]) as a float pattern
SVC_FN bool flt(const uint8_t *t, uint32_t len, uint32_t &bits) {
    uint32_t k = 0;
    bool neg = false;
    if (k < len && (t[k] == '-' || t[k] == '+')) neg = t[k++] == '-';
    int32_t whole = 0, frac = 0, scale = 1;
    uint32_t digits = 0;
    for (; k < len && t[k] >= '0' && t[k] <= '9'; k++, digits++)
        if (whole < 100000000) whole = whole * 10 + (t[k] - '0');
    if (k < len && t[k] == '.') {
        for (k++; k < len && t[k] >= '0' && t[k] <= '9'; k++, digits++)
            if (scale < 1000000) {
                frac = frac * 10 + (t[k] - '0');
                scale *= 10;
            }
    }
    if (!digits || k != len) return false;
    bits = f_from_int(whole);
    if (frac) bits = f_add(bits, f_div(f_from_int(frac), f_from_int(scale)));
    if (neg && bits) bits ^= 0x80000000u;
    return true;
}




// game thread: one request (kind 1 heartbeat with its fields, 2 location, 3 clan-tag filter with the 4-byte tag);
// 0 = one is still running
SVC_FN int post(uint32_t kind, const void *arg) {
    if (__atomic_load_n(&job.st, __ATOMIC_ACQUIRE) != FREE) return 0;
    uint32_t n = 0;
    if (kind == svc::K_HEARTBEAT && arg) {
        n = hb_line(job.line, static_cast<const svc::Hb *>(arg));
    } else if (kind == svc::K_LOCATION) {
        n = put(job.line, 0, t_location, 16);
    } else if (kind == svc::K_FILTER && arg) {
        n = put(job.line, 0, t_filter, 16);
        const uint8_t *tag = static_cast<const uint8_t *>(arg);
        for (uint32_t k = 0; k < 4 && tag[k]; k++) job.line[n++] = static_cast<char>(tag[k]);
        job.line[n++] = '\n';
    } else {
        return 0;
    }
    job.kind = kind;
    job.len = n;
    job.got = -1;
    __atomic_store_n(&job.st, POSTED, __ATOMIC_RELEASE);
    return 1;
}

// game thread: the finished request's kind and answer (NUL-terminated copy); -2 = none finished, else the byte count
// (<= 0: no answer)
SVC_FN int32_t take(uint32_t *kind, uint8_t *reply, uint32_t cap) {
    if (__atomic_load_n(&job.st, __ATOMIC_ACQUIRE) != DONE) return -2;
    *kind = job.kind;
    const int32_t got = job.got;
    uint32_t n = got > 0 ? static_cast<uint32_t>(got) : 0;
    if (n > cap - 1) n = cap - 1;
    for (uint32_t k = 0; k < n; k++) reply[k] = job.reply[k];
    reply[n] = 0;
    __atomic_store_n(&job.st, FREE, __ATOMIC_RELEASE);
    return got;
}

SVC_FN uint32_t mm_get() { return __atomic_load_n(&mm, __ATOMIC_ACQUIRE); }

// RPCN thread (C hb_tick, signed in to the community server): runs a posted request
SVC_FN void rc_tick(void *m, uint32_t matchmaking) {
    __atomic_store_n(&mm, matchmaking, __ATOMIC_RELEASE);
    if (__atomic_load_n(&job.st, __ATOMIC_ACQUIRE) != POSTED) return;
    job.st = RUNNING;
    const char *service = job.kind == svc::K_HEARTBEAT ? s_heartbeat : job.kind == svc::K_LOCATION ? s_location : s_filter;
    const uint32_t cap = job.kind == svc::K_FILTER ? 63 : 255;   // PS3: 64 / 256 bytes
    int got = -1;
    const uint64_t f = u3h_net_connect(*static_cast<const uint32_t *>(u3h_rc(m, F_SERVICE_ADDRESS)), u3h_default_port(0));
    if (f != NO_SOCKET) {
        if (job.kind == svc::K_LOCATION) {   // services 2 R13: plain text, no hello, no frame; one receive
            if (u3h_net_sendall(f, reinterpret_cast<const uint8_t *>(job.line), static_cast<int>(job.len)) > 0)
                got = u3h_net_recv(f, job.reply, static_cast<int>(cap), 0);
        } else if (u3h_hello(m, f, service) > 0) {
            got = u3h_xchg(m, f, reinterpret_cast<const uint8_t *>(job.line), job.len, job.reply, cap);
        }
        u3h_net_close(f);
    }
    job.got = got;
    __atomic_store_n(&job.st, DONE, __ATOMIC_RELEASE);
}

// services 2 (SPEC-services2 1.1 Parse, 9.2): the text ends at its first NUL; words are split at the space character
// only (a newline stays part of a word)
SVC_FN bool word(Cur &c, const uint8_t *&t, uint32_t &len) {
    while (c.p < c.e && *c.p == ' ') c.p++;
    if (c.p >= c.e || !*c.p) return false;
    t = c.p;
    while (c.p < c.e && *c.p && *c.p != ' ') c.p++;
    len = static_cast<uint32_t>(c.p - t);
    return true;
}
// a word read as a base-10 integer: its leading digits (none = 0)
SVC_FN uint32_t lead_num(const uint8_t *t, uint32_t len) {
    uint32_t v = 0;
    for (uint32_t k = 0; k < len && t[k] >= '0' && t[k] <= '9'; k++)
        if (v < 100000000u) v = v * 10 + (t[k] - '0');
    return v;
}
// a word read as a float: its leading decimal number ([-+]digits[.digits]; none = 0.0)
SVC_FN uint32_t lead_flt(const uint8_t *t, uint32_t len) {
    uint32_t k = 0;
    while (k < len && ((t[k] >= '0' && t[k] <= '9') || t[k] == '.' || ((t[k] == '-' || t[k] == '+') && !k))) k++;
    uint32_t bits = 0;
    return k && flt(t, k, bits) ? bits : 0u;
}
SVC_FN uint32_t text_len(const uint8_t *text, uint32_t n) {
    uint32_t k = 0;
    while (k < n && text[k]) k++;
    return k;
}

// master-server push text (the PS3's 3232 datagram after decryption; also the heartbeat's answer, the PC form, where a
// leading '+' is allowed): playercount n / dailycount n (kept as n + 1), "location a b" and "heartbeat next n" (at
// least 30 s) end the parse; any other word is skipped (SPEC-services2 R1)
SVC_FN uint32_t push(const uint8_t *text, uint32_t n, svc::Push *o) {
    o->got = 0;
    Cur c{text, text + text_len(text, n)};
    if (c.p < c.e && *c.p == '+') c.p++;
    const uint8_t *w, *a, *b;
    uint32_t wl, al, bl;
    while (word(c, w, wl)) {
        if (is(w, wl, k_players) || is(w, wl, k_daily)) {
            const uint32_t v = word(c, a, al) ? lead_num(a, al) : 0;
            if (w[0] == 'p') {
                o->players = v + 1;
                o->got |= 1;
            } else {
                o->daily = v + 1;
                o->got |= 2;
            }
        } else if (is(w, wl, k_location)) {
            o->lat = word(c, a, al) ? lead_flt(a, al) : 0;
            o->lon = word(c, b, bl) ? lead_flt(b, bl) : 0;
            o->got |= 4;
            break;
        } else if (is(w, wl, k_heartbeat)) {
            if (!word(c, a, al) || !is(a, al, k_next)) break;
            const uint32_t v = word(c, b, bl) ? lead_num(b, bl) : 0;
            o->next = v < 30 ? 30 : v;
            o->got |= 8;
            break;
        }
    }
    return o->got;
}

// the location answer (SPEC-services2 9.2): words at spaces; word 1 must start with '+' and is skipped; words 2 / 3
// latitude / longitude; words 4..6 three codes of at most 4 bytes; the text ends at its NUL. 1 = taken
SVC_FN int location(const uint8_t *text, uint32_t n, svc::Loc *o) {
    Cur c{text, text + text_len(text, n)};
    const uint8_t *s, *a, *b;
    uint32_t sl, al, bl;
    if (!word(c, s, sl) || s[0] != '+') return 0;
    if (!word(c, a, al) || !word(c, b, bl)) return 0;
    o->lat = lead_flt(a, al);
    o->lon = lead_flt(b, bl);
    for (uint32_t i = 0; i < 3; i++) {
        uint32_t k = 0;
        if (word(c, a, al))
            for (; k < al && k < 4; k++) o->code[i][k] = static_cast<char>(a[k]);
        o->code[i][k] = 0;
    }
    return 1;
}

// the is-banned answer "+<n> <reason name>": 1 = well formed (the caller looks the reason up)
SVC_FN int ban(const uint8_t *text, uint32_t n, int32_t *count, char *reason, uint32_t cap) {
    if (!n || text[0] != '+' || cap < 2) return 0;
    Cur c{text + 1, text + n};
    const uint8_t *a, *b;
    uint32_t al, bl, v;
    if (!tok(c, a, al) || !num(a, al, v) || !tok(c, b, bl)) return 0;
    uint32_t k = 0;
    for (; k < bl && k < cap - 1; k++) reason[k] = static_cast<char>(b[k]);
    reason[k] = 0;
    *count = static_cast<int32_t>(v);
    return 1;
}

}  // namespace svcp

extern "C" {
SVC_FN int u3x_svc_post(uint32_t kind, const void *arg) { return svcp::post(kind, arg); }
SVC_FN int32_t u3x_svc_take(uint32_t *kind, uint8_t *reply, uint32_t cap) { return svcp::take(kind, reply, cap); }
SVC_FN uint32_t u3x_svc_mm(void) { return svcp::mm_get(); }
SVC_FN void u3x_svc_rc_tick(void *m, uint32_t matchmaking) { svcp::rc_tick(m, matchmaking); }
SVC_FN uint32_t u3x_svc_push(const uint8_t *text, uint32_t n, svc::Push *o) { return svcp::push(text, n, o); }
SVC_FN int u3x_svc_location(const uint8_t *text, uint32_t n, svc::Loc *o) { return svcp::location(text, n, o); }
SVC_FN int u3x_svc_ban(const uint8_t *text, uint32_t n, int32_t *count, char *reason, uint32_t cap) {
    return svcp::ban(text, n, count, reason, cap);
}
}  // extern "C"
#pragma clang section text=".text.ext" rodata=".rodata.ext"
// ===== v7.254 svc private end =====
