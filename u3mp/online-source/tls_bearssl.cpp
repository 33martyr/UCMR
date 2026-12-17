/* tls_bearssl.cpp - the TLS client of the online library (u3_online.dll): the game helper's plat_tls.inc (v7.57) on
 * Winsock.
 *
 * Same profile as the helper, so the library accepts exactly what the helper accepts from the account server:
 * TLS 1.2 only; ECDHE P-256 with RSA or ECDSA signatures; AES-128/256-GCM and ChaCha20-Poly1305, offered in the
 * helper's order. The server's certificate is self-signed: only the end-entity certificate is decoded (for its
 * public key); the chain and the name are not validated (as the helper and RPCS3 do).
 *
 * BearSSL 0.6 is the helper's amalgamation u3mp/helper-source/u3_bearssl.inc, compiled
 * as C on its own (build.sh: a copy without its "#pragma clang section" lines); this file includes only its public
 * headers (u3_bearssl.h). The u3tls_* functions keep C names (u3_online.cpp declares them extern "C"). */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#else
#include "tls_os.h"   /* Linux: the same names, bodies in tls_os.cpp */
#endif
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "u3_bearssl.h"   /* BearSSL's public headers; BearSSL itself is its own C unit (build.sh) */

extern "C" {

static void tls_random(void *p, size_t n) {
    if (BCryptGenRandom(NULL, (PUCHAR)p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        LARGE_INTEGER t; QueryPerformanceCounter(&t);
        for (size_t i = 0; i < n; i++) ((uint8_t *)p)[i] = (uint8_t)(t.QuadPart >> ((i & 7) * 8)) ^ (uint8_t)i;
    }
}

static int tls_seed(const br_prng_class **ctx) {
    uint8_t s[48];
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    memcpy(s, &t, 8);
    uintptr_t a = (uintptr_t)ctx; memcpy(s + 8, &a, 8);
    tls_random(s + 16, 32);
    (*ctx)->update(ctx, s, sizeof(s));
    SecureZeroMemory(s, sizeof(s));
    return 1;
}
br_prng_seeder br_prng_seeder_system(const char **name) { if (name) *name = "u3online"; return &tls_seed; }

/* ---- end-entity public key only, no validation ---- */
typedef struct { const br_x509_class *vtable; br_x509_decoder_context dec; int depth, err; } NoValidX509;
static void nx_start_chain(const br_x509_class **ctx, const char *server_name) { NoValidX509 *x = (NoValidX509 *)ctx; (void)server_name; x->depth = 0; x->err = 0; }
static void nx_start_cert(const br_x509_class **ctx, uint32_t length) { NoValidX509 *x = (NoValidX509 *)ctx; (void)length; x->depth++; if (x->depth == 1) br_x509_decoder_init(&x->dec, 0, 0); }
static void nx_append(const br_x509_class **ctx, const unsigned char *buf, size_t len) { NoValidX509 *x = (NoValidX509 *)ctx; if (x->depth == 1) br_x509_decoder_push(&x->dec, buf, len); }
static void nx_end_cert(const br_x509_class **ctx) {
    NoValidX509 *x = (NoValidX509 *)ctx;
    if (x->depth == 1) { int e = br_x509_decoder_last_error(&x->dec); if (e) x->err = e; else if (!br_x509_decoder_get_pkey(&x->dec)) x->err = BR_ERR_X509_WRONG_KEY_TYPE; }
}
static unsigned nx_end_chain(const br_x509_class **ctx) { NoValidX509 *x = (NoValidX509 *)ctx; return x->depth == 0 ? BR_ERR_X509_EMPTY_CHAIN : (unsigned)x->err; }
static const br_x509_pkey *nx_get_pkey(const br_x509_class *const *ctx, unsigned *usages) {
    NoValidX509 *x = (NoValidX509 *)ctx; if (usages) *usages = BR_KEYTYPE_KEYX | BR_KEYTYPE_SIGN; return br_x509_decoder_get_pkey(&x->dec);
}
static const br_x509_class nx_vtable = { sizeof(NoValidX509), nx_start_chain, nx_start_cert, nx_append, nx_end_cert, nx_end_chain, nx_get_pkey };

typedef struct U3Tls { br_ssl_client_context cc; NoValidX509 x; int ready; int err; unsigned char iobuf[BR_SSL_BUFSIZE_BIDI]; } U3Tls;

static const uint16_t suites[] = {
    BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384, BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384 };

U3Tls *u3tls_new(void) { return (U3Tls *)calloc(1, sizeof(U3Tls)); }
void u3tls_free(U3Tls *t) { if (t) { SecureZeroMemory(t, sizeof(*t)); free(t); } }
int u3tls_error(const U3Tls *t) { return t->err; }

/* one record exchange with the socket; 0 = closed / error */
static int step(U3Tls *t, SOCKET f) {
    br_ssl_engine_context *e = &t->cc.eng;
    unsigned st = br_ssl_engine_current_state(e);
    if (st & BR_SSL_CLOSED) { t->err = 0x1000 | br_ssl_engine_last_error(e); return 0; }
    if (st & BR_SSL_SENDREC) {
        size_t n; unsigned char *b = br_ssl_engine_sendrec_buf(e, &n);
        int r = send(f, (const char *)b, (int)n, 0);
        if (r <= 0) { t->err = WSAGetLastError(); return 0; }
        br_ssl_engine_sendrec_ack(e, (size_t)r); return 1;
    }
    if (st & BR_SSL_RECVREC) {
        size_t n; unsigned char *b = br_ssl_engine_recvrec_buf(e, &n);
        int r = recv(f, (char *)b, (int)n, 0);
        if (r <= 0) { t->err = r < 0 ? WSAGetLastError() : 0; return 0; }
        br_ssl_engine_recvrec_ack(e, (size_t)r); return 1;
    }
    return 0;
}

int u3tls_handshake(U3Tls *t, SOCKET f, const char *host) {
    br_ssl_client_context *cc = &t->cc; br_ssl_engine_context *e = &cc->eng;
    br_ssl_client_zero(cc); t->ready = 0; t->err = 0;
    br_ssl_engine_set_versions(e, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(e, suites, sizeof(suites) / sizeof(suites[0]));
    br_ssl_engine_set_hash(e, br_sha256_ID, &br_sha256_vtable); br_ssl_engine_set_hash(e, br_sha384_ID, &br_sha384_vtable);
    br_ssl_engine_set_prf_sha256(e, &br_tls12_sha256_prf); br_ssl_engine_set_prf_sha384(e, &br_tls12_sha384_prf);
    br_ssl_engine_set_aes_ctr(e, &br_aes_ct64_ctr_vtable); br_ssl_engine_set_ghash(e, &br_ghash_ctmul64);
    br_ssl_engine_set_gcm(e, &br_sslrec_in_gcm_vtable, &br_sslrec_out_gcm_vtable);
    br_ssl_engine_set_chacha20(e, &br_chacha20_ct_run); br_ssl_engine_set_poly1305(e, &br_poly1305_ctmul_run);
    br_ssl_engine_set_chapol(e, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);
    br_ssl_engine_set_ec(e, &br_ec_p256_m31); br_ssl_engine_set_ecdsa(e, &br_ecdsa_i31_vrfy_asn1);
    br_ssl_engine_set_rsavrfy(e, &br_rsa_i31_pkcs1_vrfy);
    t->x.vtable = &nx_vtable; br_ssl_engine_set_x509(e, &t->x.vtable);
    br_ssl_engine_set_buffer(e, t->iobuf, sizeof(t->iobuf), 1);
    { uint8_t s[32]; tls_random(s, 32); br_ssl_engine_inject_entropy(e, s, 32); SecureZeroMemory(s, 32); }
    if (!br_ssl_client_reset(cc, host, 0)) { t->err = 0x1000 | br_ssl_engine_last_error(e); return 0; }
    for (;;) {
        unsigned st = br_ssl_engine_current_state(e);
        if (st & BR_SSL_CLOSED) { t->err = 0x1000 | br_ssl_engine_last_error(e); return 0; }
        if (st & BR_SSL_SENDAPP) break;
        if (!step(t, f)) return 0;
    }
    t->ready = 1; return 1;
}

int u3tls_read(U3Tls *t, SOCKET f, uint8_t *o, uint32_t n) {
    if (!t->ready) return 0;
    br_ssl_engine_context *e = &t->cc.eng;
    while (n) {
        size_t have; unsigned char *b = br_ssl_engine_recvapp_buf(e, &have);
        if (b && have) { uint32_t c = have > n ? n : (uint32_t)have; memcpy(o, b, c); br_ssl_engine_recvapp_ack(e, c); o += c; n -= c; continue; }
        if (!step(t, f)) return 0;
    }
    return 1;
}

static int flush_out(U3Tls *t, SOCKET f) {
    br_ssl_engine_context *e = &t->cc.eng;
    br_ssl_engine_flush(e, 0);
    for (;;) {
        unsigned st = br_ssl_engine_current_state(e);
        if (st & BR_SSL_CLOSED) { t->err = 0x1000 | br_ssl_engine_last_error(e); return 0; }
        if (!(st & BR_SSL_SENDREC)) return 1;
        if (!step(t, f)) return 0;
    }
}

int u3tls_write(U3Tls *t, SOCKET f, const uint8_t *p, uint32_t n) {
    if (!t->ready) return 0;
    br_ssl_engine_context *e = &t->cc.eng;
    while (n) {
        size_t room; unsigned char *b = br_ssl_engine_sendapp_buf(e, &room);
        if (b && room) { uint32_t c = room > n ? n : (uint32_t)room; memcpy(b, p, c); br_ssl_engine_sendapp_ack(e, c); p += c; n -= c; continue; }
        if (!step(t, f)) return 0;
    }
    return flush_out(t, f);
}

int u3tls_pending(U3Tls *t) {
    if (!t->ready) return 0;
    size_t n; return br_ssl_engine_recvapp_buf(&t->cc.eng, &n) != 0 && n != 0;
}

/* close_notify, best effort (the socket has a short send timeout) */
void u3tls_close(U3Tls *t, SOCKET f) {
    if (!t->ready) return;
    t->ready = 0;
    br_ssl_engine_context *e = &t->cc.eng;
    br_ssl_engine_close(e);
    for (int i = 0; i < 8; i++) {
        unsigned st = br_ssl_engine_current_state(e);
        if (!(st & BR_SSL_SENDREC)) break;
        size_t n; unsigned char *b = br_ssl_engine_sendrec_buf(e, &n);
        int r = send(f, (const char *)b, (int)n, 0);
        if (r <= 0) break;
        br_ssl_engine_sendrec_ack(e, (size_t)r);
    }
}

}  // extern "C"
