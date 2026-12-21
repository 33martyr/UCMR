// tls.h - TLS 1.2 client over rt sockets (BearSSL), poll-driven, for one background thread.
//
// Same profile as our PC client (online-source/tls_bearssl.c): TLS 1.2 only, ECDHE P-256 with RSA or ECDSA
// signatures, AES-GCM and ChaCha20-Poly1305. The server certificate is not validated (only the end-entity key is
// decoded), as RPCS3 does for RPCN. SNI = the host name passed to open().
//
// Usage: connect a non-blocking TCP socket, open(), then call pump() in the thread's loop; read() returns the
// application bytes that arrived, write() queues bytes and flushes them.
#pragma once
#include <stdint.h>

namespace tls {

struct Conn;
Conn *open(int fd, const char *host);   // starts the handshake on a connected (or connecting) socket; nullptr: no memory
void close(Conn *c);                    // frees the session (the socket stays open)
// Moves records between the socket and the engine. When nothing can move it waits up to timeout_ms for the socket
// once. 1 while the session lives (handshake or ready), 0 once it is closed or failed (error()).
int pump(Conn *c, int timeout_ms);
bool ready(const Conn *c);              // handshake done
int read(Conn *c, void *out, uint32_t n);          // application bytes now: > 0, 0 none yet, -1 closed
bool write(Conn *c, const void *d, uint32_t n, int timeout_ms);   // queues all of d and flushes; false: failed
int error(const Conn *c);               // BearSSL error (0x1000 | code) or the socket errno, 0 = clean close
uint32_t memory_size();                 // bytes one session takes from the heap

}  // namespace tls
