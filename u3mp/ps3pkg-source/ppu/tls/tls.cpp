// tls.cpp - the BearSSL bridge (C++) of the PS3 network layer. BearSSL itself is third-party C (tls/sources.txt).
// Rewritten in C++ from our PC client's tls_bearssl.c: same cipher profile and the same "end-entity key only"
// certificate handling; sockets, entropy and memory come from rt.
#include "tls.h"

#include "../rt.h"
#include "bearssl.h"

namespace {

// ---- certificate: decode the end-entity public key, validate nothing (RPCN's certificate is self-signed) ----
struct NoValidX509 {
    const br_x509_class *vtable;
    br_x509_decoder_context dec;
    int depth, err;
};
void nx_start_chain(const br_x509_class **ctx, const char *) {
    NoValidX509 *x = (NoValidX509 *)ctx;
    x->depth = 0;
    x->err = 0;
}
void nx_start_cert(const br_x509_class **ctx, uint32_t) {
    NoValidX509 *x = (NoValidX509 *)ctx;
    if (++x->depth == 1) br_x509_decoder_init(&x->dec, nullptr, nullptr);
}
void nx_append(const br_x509_class **ctx, const unsigned char *buf, size_t len) {
    NoValidX509 *x = (NoValidX509 *)ctx;
    if (x->depth == 1) br_x509_decoder_push(&x->dec, buf, len);
}
void nx_end_cert(const br_x509_class **ctx) {
    NoValidX509 *x = (NoValidX509 *)ctx;
    if (x->depth != 1) return;
    int e = br_x509_decoder_last_error(&x->dec);
    if (e) x->err = e;
    else if (!br_x509_decoder_get_pkey(&x->dec)) x->err = BR_ERR_X509_WRONG_KEY_TYPE;
}
unsigned nx_end_chain(const br_x509_class **ctx) {
    NoValidX509 *x = (NoValidX509 *)ctx;
    return x->depth == 0 ? (unsigned)BR_ERR_X509_EMPTY_CHAIN : (unsigned)x->err;
}
const br_x509_pkey *nx_get_pkey(const br_x509_class *const *ctx, unsigned *usages) {
    NoValidX509 *x = (NoValidX509 *)ctx;
    if (usages) *usages = BR_KEYTYPE_KEYX | BR_KEYTYPE_SIGN;
    return br_x509_decoder_get_pkey(&x->dec);
}
const br_x509_class nx_vtable = {sizeof(NoValidX509), nx_start_chain, nx_start_cert, nx_append,
                                 nx_end_cert, nx_end_chain, nx_get_pkey};

const uint16_t suites[] = {
    BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384, BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384};

// Input records up to 16 KiB (the server decides their size); our own records are small (RPCN requests).
constexpr uint32_t IOBUF = BR_SSL_BUFSIZE_INPUT + 4096 + 85;

// ---- entropy: the system's generator (rt::random_bytes = lv2 sys_ss_random_number_generator) hashed together with
// the clocks, addresses and scheduling jitter; if the system refuses (or answers zeros), the clock mix alone ----
bool g_rng_noted;
void gather(uint8_t *out, uint32_t n, const void *salt) {
    uint8_t sys[32];
    bool ok = rt::random_bytes(sys, sizeof sys);
    if (ok) {
        uint8_t any = 0;
        for (uint32_t i = 0; i < sizeof sys; i++) any |= sys[i];
        ok = any != 0;
    }
    if (!ok) rt::mem_set(sys, 0, sizeof sys);
    if (!g_rng_noted) {
        g_rng_noted = true;
        rt::log(ok ? "tls: seeded from the system random generator (and clock jitter)"
                   : "tls: the system random generator refused; seeded from clock jitter only");
    }
    uint64_t acc[8];
    acc[0] = rt::unix_time_us();
    acc[1] = rt::now_us();
    acc[2] = (uint64_t)(uintptr_t)salt;
    acc[3] = (uint64_t)(uintptr_t)&acc;
    uint64_t t = rt::now_us();
    for (int i = 4; i < 8; i++) {   // timing of short sleeps: the scheduler's jitter in the low bits
        uint64_t x = 0;
        for (int k = 0; k < 16; k++) {
            rt::sleep_us(1);
            uint64_t u = rt::now_us();
            x = x * 0x100000001b3ull ^ (u - t);
            t = u;
        }
        acc[i] = x;
    }
    br_sha256_context h;
    br_sha256_init(&h);
    br_sha256_update(&h, sys, sizeof sys);
    uint32_t done = 0;
    uint8_t block[32];
    for (uint32_t round = 0; done < n; round++) {
        br_sha256_update(&h, acc, sizeof acc);
        br_sha256_update(&h, &round, sizeof round);
        br_sha256_out(&h, block);
        for (uint32_t i = 0; i < 32 && done < n; i++) out[done++] = block[i];
    }
    rt::mem_set(block, 0, sizeof block);
    rt::mem_set(acc, 0, sizeof acc);
    rt::mem_set(sys, 0, sizeof sys);
    rt::mem_set(&h, 0, sizeof h);
}
int seed(const br_prng_class **ctx) {
    uint8_t s[32];
    gather(s, sizeof s, ctx);
    (*ctx)->update(ctx, s, sizeof s);
    rt::mem_set(s, 0, sizeof s);
    return 1;
}

}  // namespace

// BearSSL asks for the system's random source; ours is the gatherer above.
extern "C" br_prng_seeder br_prng_seeder_system(const char **name) {
    if (name) *name = "ps3net";
    return &seed;
}

namespace tls {

struct Conn {
    br_ssl_client_context cc;
    NoValidX509 x;
    int fd;
    int err;
    bool is_ready;
    unsigned char iobuf[IOBUF];
};

uint32_t memory_size() { return (uint32_t)sizeof(Conn); }

Conn *open(int fd, const char *host) {
    Conn *c = (Conn *)rt::alloc_zero(sizeof(Conn));
    if (!c) return nullptr;
    c->fd = fd;
    br_ssl_client_context *cc = &c->cc;
    br_ssl_engine_context *e = &cc->eng;
    br_ssl_client_zero(cc);
    br_ssl_engine_set_versions(e, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(e, suites, sizeof suites / sizeof suites[0]);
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
    c->x.vtable = &nx_vtable;
    br_ssl_engine_set_x509(e, &c->x.vtable);
    br_ssl_engine_set_buffer(e, c->iobuf, sizeof c->iobuf, 1);
    uint8_t s[32];
    gather(s, sizeof s, c);
    br_ssl_engine_inject_entropy(e, s, sizeof s);
    rt::mem_set(s, 0, sizeof s);
    if (!br_ssl_client_reset(cc, host, 0)) {
        c->err = 0x1000 | br_ssl_engine_last_error(e);
        rt::log("tls: reset failed (%d)", c->err);
    }
    return c;
}

void close(Conn *c) {
    if (!c) return;
    rt::mem_set(c, 0, sizeof(Conn));
    rt::release(c);
}

bool ready(const Conn *c) { return c && c->is_ready; }
int error(const Conn *c) { return c ? c->err : 0; }

int pump(Conn *c, int timeout_ms) {
    if (!c) return 0;
    br_ssl_engine_context *e = &c->cc.eng;
    bool waited = false;
    for (;;) {
        unsigned st = br_ssl_engine_current_state(e);
        if (st & BR_SSL_CLOSED) {
            if (!c->err) c->err = br_ssl_engine_last_error(e) ? 0x1000 | br_ssl_engine_last_error(e) : 0;
            return 0;
        }
        if (!c->is_ready && (st & BR_SSL_SENDAPP)) c->is_ready = true;
        bool moved = false;
        if (st & BR_SSL_SENDREC) {
            size_t n;
            unsigned char *b = br_ssl_engine_sendrec_buf(e, &n);
            int r = rt::net_send(c->fd, b, (uint32_t)n);
            if (r > 0) {
                br_ssl_engine_sendrec_ack(e, (size_t)r);
                moved = true;
            } else if (r < 0 && rt::net_errno() != rt::NET_EWOULDBLOCK) {
                c->err = rt::net_errno();
                br_ssl_engine_close(e);
                return 0;
            }
        }
        st = br_ssl_engine_current_state(e);
        if (st & BR_SSL_RECVREC) {
            size_t n;
            unsigned char *b = br_ssl_engine_recvrec_buf(e, &n);
            int r = rt::net_recv(c->fd, b, (uint32_t)n);
            if (r > 0) {
                br_ssl_engine_recvrec_ack(e, (size_t)r);
                moved = true;
            } else if (r == 0 || rt::net_errno() != rt::NET_EWOULDBLOCK) {
                c->err = r == 0 ? 0x2000 : rt::net_errno();   // 0x2000: the server closed the connection
                br_ssl_engine_close(e);
                return 0;
            }
        }
        if (moved) continue;
        if (waited || timeout_ms <= 0) return 1;
        st = br_ssl_engine_current_state(e);
        rt::PollFd p{c->fd, 0, 0};
        if (st & BR_SSL_SENDREC) p.events |= 4;   // POLLOUT
        if (st & BR_SSL_RECVREC) p.events |= 1;   // POLLIN
        if (!p.events) return 1;
        rt::net_poll(&p, 1, timeout_ms);
        waited = true;
    }
}

int read(Conn *c, void *out, uint32_t n) {
    if (!c) return -1;
    br_ssl_engine_context *e = &c->cc.eng;
    size_t have;
    unsigned char *b = br_ssl_engine_recvapp_buf(e, &have);
    if (b && have) {
        uint32_t k = have > n ? n : (uint32_t)have;
        rt::mem_copy(out, b, k);
        br_ssl_engine_recvapp_ack(e, k);
        return (int)k;
    }
    return (br_ssl_engine_current_state(e) & BR_SSL_CLOSED) ? -1 : 0;
}

bool write(Conn *c, const void *d, uint32_t n, int timeout_ms) {
    if (!c || !c->is_ready) return false;
    br_ssl_engine_context *e = &c->cc.eng;
    const uint8_t *p = (const uint8_t *)d;
    const uint64_t end = rt::now_us() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 1) * 1000;
    while (n) {
        size_t room;
        unsigned char *b = br_ssl_engine_sendapp_buf(e, &room);
        if (b && room) {
            uint32_t k = room > n ? n : (uint32_t)room;
            rt::mem_copy(b, p, k);
            br_ssl_engine_sendapp_ack(e, k);
            p += k;
            n -= k;
            continue;
        }
        br_ssl_engine_flush(e, 0);
        if (!pump(c, 10) || rt::now_us() > end) return false;
    }
    br_ssl_engine_flush(e, 0);
    while (br_ssl_engine_current_state(e) & BR_SSL_SENDREC) {
        if (!pump(c, 10) || rt::now_us() > end) return false;
    }
    return true;
}

}  // namespace tls
