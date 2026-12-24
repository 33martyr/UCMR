// rpcn_client.cpp: creates an account on an RPCN server from a web page.
//
// Built as WebAssembly for the website (docs/website/account.html) and natively for the test. It opens no connection
// itself: the page's worker carries the bytes between this code and the relay (relay.cpp), which passes them on to the
// RPCN server. TLS ends here, so the relay sees encrypted bytes only.
//
// RPCN: TLS 1.2 on TCP 31313, packets {u8 type, u16 command, u32 size with header, u64 id, body}, little-endian. The
// server speaks first (ServerInfo, its protocol version). Create sends name, password, online name, avatar and email,
// each ended by a zero byte; the password goes out as RPCS3 derives it (PBKDF2 with HMAC-SHA3-256), never as typed.
// An RPCN server's certificate is self-signed, so it is not checked against an authority (RPCS3 and the launcher do the
// same).
//
// Use: write "server\0name\0password\0password again\0email\0" to rpcn_input(), then rpcn_begin(), rpcn_prepare(), and,
// once the relay is linked to rpcn_target(), rpcn_take() / rpcn_feed() until rpcn_state() is no longer 0.
// No standard library: the WebAssembly build has none.
#include <stddef.h>
#include <stdint.h>
#include "u3_bearssl.h"

#ifdef __wasm__
#define API(name) extern "C" __attribute__((export_name(#name)))
extern "C" __attribute__((import_module("env"), import_name("random"))) void rpcn_random(void *out, unsigned size);
// the compiler turns loops and copies into calls of these
extern "C" __attribute__((no_builtin)) void *memcpy(void *d, const void *s, size_t n) {
    for (size_t i = 0; i < n; i++) ((char *)d)[i] = ((const char *)s)[i];
    return d;
}
extern "C" __attribute__((no_builtin)) void *memset(void *d, int c, size_t n) {
    for (size_t i = 0; i < n; i++) ((char *)d)[i] = (char)c;
    return d;
}
extern "C" __attribute__((no_builtin)) void *memmove(void *d, const void *s, size_t n) {
    if (d < s) return memcpy(d, s, n);
    while (n--) ((char *)d)[n] = ((const char *)s)[n];
    return d;
}
extern "C" __attribute__((no_builtin)) size_t strlen(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
#else
#include <string.h>
#define API(name) extern "C"
extern "C" void rpcn_random(void *out, unsigned size);
#endif

namespace {

enum Op { CHECK = 0, CREATE = 1, SEND_TOKEN = 2 };
enum State { RUNNING = 0, DONE = 1, FAILED = 2 };
enum Field { NO_FIELD = 0, SERVER = 1, NAME = 2, PASSWORD = 3, CONFIRM = 4, EMAIL = 5 };
constexpr uint8_t REQUEST = 0, REPLY = 1, SERVER_INFO = 3;
constexpr uint16_t C_TERMINATE = 1, C_CREATE = 2, C_SEND_TOKEN = 4;
constexpr uint32_t HEADER = 15;

void wipe(void *p, size_t n) {
    volatile uint8_t *b = static_cast<volatile uint8_t *>(p);
    while (n--) *b++ = 0;
}

template <size_t N> struct Text {
    char s[N];
    size_t n;
    void clear() { wipe(s, N); n = 0; }
    void add(const char *t, size_t len) {
        for (size_t i = 0; i < len && n + 1 < N; i++) s[n++] = t[i];
        s[n] = 0;
    }
    void add(const char *t) { add(t, strlen(t)); }
    void number(uint32_t v) {
        char d[10];
        int k = 0;
        do d[k++] = char('0' + v % 10); while (v /= 10);
        while (k) add(&d[--k], 1);
    }
};

struct Certificate {   // takes the server's public key from its own certificate
    const br_x509_class *vtable;
    br_x509_decoder_context decoder;
    int count;
};

char input[2048];
uint8_t net[16384];              // bytes to and from the relay
uint8_t out[32768];              // encrypted bytes waiting for rpcn_take
size_t out_size;
uint8_t received[4096];          // decrypted packets
size_t received_size;
uint8_t records[BR_SSL_BUFSIZE_BIDI];
br_ssl_client_context tls;
Certificate certificate;
Text<256> message, target, host;
Text<65> name, password, derived;
Text<255> email;
Op op;
State state;
Field field;
uint32_t protocol;
bool asked;                      // the request is on its way

bool refuse(Field f, const char *text) {
    field = f;
    message.clear();
    message.add(text);
    state = FAILED;
    return false;
}
void finish(State s, const char *text) {
    if (state != RUNNING) return;
    state = s;
    message.clear();
    message.add(text);
    password.clear();
    derived.clear();
}

// ---- the password as RPCN stores it ----
struct Sha3 {   // SHA3-256
    static constexpr size_t RATE = 136;
    uint64_t lane[25];
    size_t at;
    void clear() { memset(this, 0, sizeof *this); }
    static uint64_t turn(uint64_t v, unsigned by) { return by ? v << by | v >> (64 - by) : v; }
    void mix() {
        uint8_t lfsr = 1;   // the round constants, made as the standard describes them
        for (int round = 0; round < 24; round++) {
            uint64_t column[5], moved[25];
            for (int x = 0; x < 5; x++) column[x] = lane[x] ^ lane[x + 5] ^ lane[x + 10] ^ lane[x + 15] ^ lane[x + 20];
            for (int i = 0; i < 25; i++) lane[i] ^= column[(i + 4) % 5] ^ turn(column[(i + 1) % 5], 1);
            int x = 1, y = 0;
            moved[0] = lane[0];
            for (unsigned t = 0; t < 24; t++) {
                const int to_x = y, to_y = (2 * x + 3 * y) % 5;
                moved[to_x + 5 * to_y] = turn(lane[x + 5 * y], (t + 1) * (t + 2) / 2 % 64);
                x = to_x;
                y = to_y;
            }
            for (int row = 0; row < 25; row += 5)
                for (int i = 0; i < 5; i++) lane[row + i] = moved[row + i] ^ (~moved[row + (i + 1) % 5] & moved[row + (i + 2) % 5]);
            for (unsigned bit = 0; bit < 7; bit++) {
                if (lfsr & 1) lane[0] ^= uint64_t(1) << ((1u << bit) - 1);
                lfsr = uint8_t(lfsr << 1 ^ (lfsr >> 7) * 0x71);
            }
        }
    }
    void add(const void *data, size_t n) {   // (lanes are little-endian, as WebAssembly and every PC processor)
        const uint8_t *p = static_cast<const uint8_t *>(data);
        for (; n; n--) {
            reinterpret_cast<uint8_t *>(lane)[at] ^= *p++;
            if (++at == RATE) { mix(); at = 0; }
        }
    }
    void end(uint8_t *hash) {
        uint8_t *b = reinterpret_cast<uint8_t *>(lane);
        b[at] ^= 0x06;
        b[RATE - 1] ^= 0x80;
        mix();
        memcpy(hash, lane, 32);
    }
};

void derive(const char *typed, size_t size, Text<65> &result) {
    static const char salt[] = "No matter where you go, everybody's connected.\0\0\0\1";   // with PBKDF2's block number
    uint8_t key[Sha3::RATE] = {}, block[32], sum[32];
    memcpy(key, typed, size);   // (at most 64 characters: never longer than a block)
    Sha3 inner, outer, h;
    inner.clear();
    outer.clear();
    for (uint8_t &k : key) k ^= 0x36;
    inner.add(key, sizeof key);
    for (uint8_t &k : key) k ^= 0x36 ^ 0x5c;
    outer.add(key, sizeof key);
    auto hmac = [&](const void *data, size_t n) {
        h = inner;
        h.add(data, n);
        h.end(block);
        h = outer;
        h.add(block, sizeof block);
        h.end(block);
    };
    hmac(salt, sizeof salt - 1);
    memcpy(sum, block, sizeof sum);
    for (int i = 1; i < 200000; i++) {
        hmac(block, sizeof block);
        for (int k = 0; k < 32; k++) sum[k] ^= block[k];
    }
    result.clear();
    for (uint8_t b : sum) {
        result.add(&"0123456789ABCDEF"[b >> 4], 1);
        result.add(&"0123456789ABCDEF"[b & 15], 1);
    }
    wipe(&inner, sizeof inner);
    wipe(&outer, sizeof outer);
    wipe(&h, sizeof h);
    wipe(key, sizeof key);
    wipe(block, sizeof block);
    wipe(sum, sizeof sum);
}

// ---- the fields ----
bool letter_or_digit(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

bool read_server(const char *s) {   // "host" or "host:port"
    size_t n = 0;
    bool dot = false;
    for (; s[n] && s[n] != ':'; n++) {
        if (!letter_or_digit(s[n]) && s[n] != '.' && s[n] != '-') return false;
        dot = dot || s[n] == '.';
    }
    if (!dot || n > 200 || s[0] == '.' || s[0] == '-' || s[n - 1] == '.') return false;
    uint32_t port = 31313;
    if (s[n] == ':') {
        port = 0;
        size_t i = n + 1;
        if (!s[i]) return false;
        for (; s[i]; i++) {
            if (s[i] < '0' || s[i] > '9' || (port = port * 10 + uint32_t(s[i] - '0')) > 65535) return false;
        }
        if (port < 1024) return false;
    }
    host.clear();
    host.add(s, n);
    target.clear();
    target.add(s, n);
    target.add(":");
    target.number(port);
    return true;
}
bool same(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}
bool good_name(const char *s) {
    const size_t n = strlen(s);
    if (n < 3 || n > 16) return false;
    for (size_t i = 0; i < n; i++)
        if (!letter_or_digit(s[i]) && s[i] != '-' && s[i] != '_') return false;
    return true;
}
bool good_email(const char *s) {
    size_t n = 0, at = 0, dot = 0;
    for (; s[n]; n++) {
        if (s[n] <= ' ' || s[n] >= 0x7f) return false;
        if (s[n] == '@') { if (at || !n) return false; at = n; }
        if (s[n] == '.' && at) dot = n;
    }
    return n >= 5 && n <= 254 && at && dot > at + 1 && dot + 1 < n;
}

// ---- TLS ----
const br_x509_class CERTIFICATE_CLASS = {
    sizeof(Certificate),
    [](const br_x509_class **, const char *) { certificate.count = 0; },
    [](const br_x509_class **, uint32_t) {
        if (++certificate.count == 1) br_x509_decoder_init(&certificate.decoder, nullptr, nullptr);
    },
    [](const br_x509_class **, const unsigned char *data, size_t n) {
        if (certificate.count == 1) br_x509_decoder_push(&certificate.decoder, data, n);
    },
    [](const br_x509_class **) {},
    [](const br_x509_class **) -> unsigned {
        if (!certificate.count) return BR_ERR_X509_EMPTY_CHAIN;
        return unsigned(br_x509_decoder_last_error(&certificate.decoder));
    },
    [](const br_x509_class *const *, unsigned *usages) -> const br_x509_pkey * {
        if (usages) *usages = BR_KEYTYPE_SIGN | BR_KEYTYPE_KEYX;
        return br_x509_decoder_get_pkey(&certificate.decoder);
    }};

bool start_tls() {
    static const uint16_t suites[] = {
        BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384, BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
        BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256};
    br_ssl_engine_context *e = &tls.eng;
    br_ssl_client_zero(&tls);
    br_ssl_engine_set_versions(e, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(e, suites, sizeof suites / sizeof *suites);
    br_ssl_engine_set_hash(e, br_sha256_ID, &br_sha256_vtable);
    br_ssl_engine_set_hash(e, br_sha384_ID, &br_sha384_vtable);
    br_ssl_engine_set_prf_sha256(e, &br_tls12_sha256_prf);
    br_ssl_engine_set_prf_sha384(e, &br_tls12_sha384_prf);
    br_ssl_engine_set_aes_ctr(e, &br_aes_ct64_ctr_vtable);
    br_ssl_engine_set_ghash(e, &br_ghash_ctmul64);
    br_ssl_engine_set_gcm(e, &br_sslrec_in_gcm_vtable, &br_sslrec_out_gcm_vtable);
    br_ssl_engine_set_chacha20(e, &br_chacha20_ct_run);
    br_ssl_engine_set_poly1305(e, &br_poly1305_ctmul_run);
    br_ssl_engine_set_chapol(e, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);
    br_ssl_engine_set_ec(e, &br_ec_p256_m31);
    br_ssl_engine_set_ecdsa(e, &br_ecdsa_i31_vrfy_asn1);
    br_ssl_engine_set_rsavrfy(e, &br_rsa_i31_pkcs1_vrfy);
    certificate.vtable = &CERTIFICATE_CLASS;
    br_ssl_engine_set_x509(e, &certificate.vtable);
    br_ssl_engine_set_buffer(e, records, sizeof records, 1);
    uint8_t seed[48];
    rpcn_random(seed, sizeof seed);
    br_ssl_engine_inject_entropy(e, seed, sizeof seed);
    wipe(seed, sizeof seed);
    return br_ssl_client_reset(&tls, host.s, 0);
}

void send_packet(uint16_t command, const uint8_t *body, size_t size) {
    br_ssl_engine_context *e = &tls.eng;
    size_t room;
    unsigned char *b = br_ssl_engine_sendapp_buf(e, &room);
    if (!b || room < HEADER + size) return finish(FAILED, "The connection to the server was lost. Try again.");
    const uint32_t total = uint32_t(HEADER + size);
    static uint64_t next_id;
    const uint64_t id = ++next_id;
    b[0] = REQUEST;
    memcpy(b + 1, &command, 2);
    memcpy(b + 3, &total, 4);
    memcpy(b + 7, &id, 8);
    if (size) memcpy(b + HEADER, body, size);
    br_ssl_engine_sendapp_ack(e, total);
    br_ssl_engine_flush(e, 0);
}

void send_request() {
    uint8_t body[640];
    size_t n = 0;
    auto add = [&](const char *s) { const size_t k = strlen(s) + 1; memcpy(body + n, s, k); n += k; };
    add(name.s);
    add(derived.s);
    if (op == CREATE) {
        add(name.s);
        add("https://rpcs3.net/cdn/netplay/DefaultAvatar.png");
        add(email.s);
    }
    send_packet(op == CREATE ? C_CREATE : C_SEND_TOKEN, body, n);
    wipe(body, sizeof body);
    asked = true;
}

const char *refusal(int code) {   // RPCN's error numbers, for Create and SendToken
    switch (code) {
    case 3: return "The server refused these details. Check the name and the email address.";
    case 4: return "The server asks you to wait a minute before you try again.";
    case 5: case 7: case 8: return "Wrong name or password.";
    case 11: field = NAME; return "That name is already taken on this server.";
    case 12: field = EMAIL; return "This server does not accept addresses from that email provider. Use another one.";
    case 13: field = EMAIL; return "That email address already has an account on this server.";
    case 18: return "The server has a database problem. Try again later.";
    case 19: field = EMAIL; return "The server could not send the email. Check the address.";
    default: return nullptr;
    }
}

void on_packet(uint8_t type, uint16_t command, const uint8_t *body, size_t size) {
    if (type == SERVER_INFO && !asked) {
        if (size >= 4) memcpy(&protocol, body, 4);
        if (op != CHECK) return send_request();
        finish(DONE, "This is a working RPCN server.");
        return send_packet(C_TERMINATE, nullptr, 0);
    }
    if (type != REPLY || !asked || command != (op == CREATE ? C_CREATE : C_SEND_TOKEN)) return;
    const int code = size ? body[0] : -1;
    if (code == 0) {
        finish(DONE, op == CREATE ? "Account created. The server is emailing you a token."
                                  : "The server is emailing your token again.");
    } else if (const char *text = refusal(code)) {
        finish(FAILED, text);
    } else {
        Text<256> other;
        other.clear();
        other.add("The server could not do this (RPCN error ");
        other.number(uint32_t(code < 0 ? 0 : code));
        other.add("). Try again later.");
        finish(FAILED, other.s);
    }
    send_packet(C_TERMINATE, nullptr, 0);   // says goodbye; the result above stands
}

void read_packets() {
    while (state == RUNNING && received_size >= HEADER) {
        uint16_t command;
        uint32_t size;
        memcpy(&command, received + 1, 2);
        memcpy(&size, received + 3, 4);
        if (size < HEADER || size > sizeof received || (!asked && received[0] != SERVER_INFO))
            return finish(FAILED, "That server does not answer like an RPCN server.");
        if (received_size < size) return;
        on_packet(received[0], command, received + HEADER, size - HEADER);
        received_size -= size;
        memmove(received, received + size, received_size);
    }
}

// Moves what the TLS engine has ready: encrypted bytes to `out`, decrypted ones to the packet reader.
void pump() {
    br_ssl_engine_context *e = &tls.eng;
    for (;;) {
        size_t n;
        if (unsigned char *b = br_ssl_engine_sendrec_buf(e, &n)) {
            const size_t room = sizeof out - out_size;
            if (n > room) n = room;
            if (!n) return;
            memcpy(out + out_size, b, n);
            out_size += n;
            br_ssl_engine_sendrec_ack(e, n);
        } else if (unsigned char *a = br_ssl_engine_recvapp_buf(e, &n)) {
            const size_t room = sizeof received - received_size;
            if (n > room) n = room;
            memcpy(received + received_size, a, n);
            received_size += n;
            br_ssl_engine_recvapp_ack(e, n);
            read_packets();
            if (state != RUNNING) received_size = 0;
        } else {
            return;
        }
    }
}

}  // namespace

extern "C" br_prng_seeder br_prng_seeder_system(const char **) { return nullptr; }   // the entropy is injected

API(rpcn_input) char *rpcn_input() { return input; }
API(rpcn_input_size) int rpcn_input_size() { return sizeof input; }
API(rpcn_net) uint8_t *rpcn_net() { return net; }
API(rpcn_net_size) int rpcn_net_size() { return sizeof net; }
API(rpcn_state) int rpcn_state() { return state; }
API(rpcn_field) int rpcn_field() { return field; }
API(rpcn_protocol) uint32_t rpcn_protocol() { return protocol; }
API(rpcn_message) const char *rpcn_message() { return message.s; }
API(rpcn_target) const char *rpcn_target() { return target.s; }

// Checks the fields (`size` bytes in rpcn_input). 1: go on. 0: refused, see rpcn_field and rpcn_message.
API(rpcn_begin) int rpcn_begin(int what, int size) {
    op = Op(what);
    state = RUNNING;
    field = NO_FIELD;
    protocol = 0;
    asked = false;
    out_size = received_size = 0;
    message.clear();
    const char *part[5];
    int n = 0, at = 0;
    if (size > 0 && size <= int(sizeof input) && !input[size - 1])
        for (; n < 5 && at < size; n++) { part[n] = input + at; at += int(strlen(part[n])) + 1; }
    bool ok = n == 5 || refuse(NO_FIELD, "One of the fields is too long.");
    ok = ok && (read_server(part[0]) ||
                refuse(SERVER, "Type the server's host name or IPv4 address, with :port if it is not 31313."));
    if (ok && op != CHECK) {
        const size_t length = strlen(part[2]);
        ok = (good_name(part[1]) || refuse(NAME, "Use 3 to 16 letters, digits, - or _.")) &&
             ((length >= 6 && length <= 64) || refuse(PASSWORD, "Use 6 to 64 characters.")) &&
             (op != CREATE || same(part[2], part[3]) ||
              refuse(CONFIRM, "The two passwords are not the same.")) &&
             (op != CREATE || good_email(part[4]) || refuse(EMAIL, "Type a real email address: your token is sent there."));
        if (ok) {
            name.clear();
            name.add(part[1]);
            password.clear();
            password.add(part[2], length);
            email.clear();
            if (op == CREATE) email.add(part[4]);
        }
    }
    wipe(input, sizeof input);
    return ok;
}

// The slow part (about a second): the password's derived form, and the first TLS message.
API(rpcn_prepare) int rpcn_prepare() {
    if (state != RUNNING) return 0;
    if (op != CHECK) derive(password.s, password.n, derived);
    password.clear();
    if (!start_tls()) finish(FAILED, "The secure connection could not be started.");
    pump();
    return state == RUNNING;
}

// The next bytes for the relay, put into rpcn_net; 0: none now.
API(rpcn_take) int rpcn_take() {
    const size_t n = out_size < sizeof net ? out_size : sizeof net;
    memcpy(net, out, n);
    out_size -= n;
    memmove(out, out + n, out_size);
    return int(n);
}

// The link to the relay ended or took too long.
API(rpcn_closed) void rpcn_closed() {
    finish(FAILED, asked ? "No answer from the server. Your account may exist already: use \"Email my token again\" to find out."
                         : "The server did not answer. Check its address and try again.");
}

// `size` bytes from the relay are in rpcn_net.
API(rpcn_feed) void rpcn_feed(int size) {
    br_ssl_engine_context *e = &tls.eng;
    for (size_t at = 0, left = size_t(size); left && state == RUNNING;) {
        size_t n;
        unsigned char *b = br_ssl_engine_recvrec_buf(e, &n);
        if (!b) return finish(FAILED, "The secure connection to the server failed.");
        if (n > left) n = left;
        memcpy(b, net + at, n);
        br_ssl_engine_recvrec_ack(e, n);
        at += n;
        left -= n;
        pump();
    }
    if (state != RUNNING || br_ssl_engine_current_state(e) != BR_SSL_CLOSED) return;
    if (!br_ssl_engine_last_error(e)) return rpcn_closed();
    finish(FAILED, "The secure connection to the server failed. It may not be an RPCN server.");
}
