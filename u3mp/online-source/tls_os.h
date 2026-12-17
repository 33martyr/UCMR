/* tls_os.h - Linux only: the few Win32 / Winsock names tls_bearssl.cpp uses, with their bodies in tls_os.cpp (C++), so the
 * wrapper's code is the same on both systems and the Windows build does not change. send / recv are the BSD calls
 * (SIGPIPE is ignored by the library: online_port_init); errors are Winsock's numbers (online_port.h ob_wsa). */
#ifndef TLS_OS_H
#define TLS_OS_H
#include <stddef.h>
#include <stdint.h>
#include <sys/socket.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef int SOCKET;
typedef unsigned char *PUCHAR;
typedef uint32_t ULONG;
typedef union { int64_t QuadPart; } LARGE_INTEGER;
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 2u
long u3tls_os_random(void *alg, PUCHAR out, ULONG n, ULONG flags);
int u3tls_os_clock(LARGE_INTEGER *t);
void u3tls_os_wipe(void *p, size_t n);
int u3tls_os_error(void);
#ifdef __cplusplus
}
#endif
#define BCryptGenRandom u3tls_os_random
#define QueryPerformanceCounter u3tls_os_clock
#define SecureZeroMemory u3tls_os_wipe
#define WSAGetLastError u3tls_os_error
#endif
