// tls_os.cpp - Linux only: bodies of the Win32 names tls_bearssl.cpp uses (tls_os.h). Not built on Windows.
#ifndef _WIN32
#include "online_port.h"

namespace tls_os {
// the C side's names (tls_os.h) are macros for these, so they do not meet online_port.h's own WSAGetLastError etc.
extern "C" long u3tls_os_random(void *, PUCHAR out, ULONG n, ULONG) { return BCryptGenRandom(nullptr, out, n, 0); }
extern "C" int u3tls_os_clock(void *t) {   // a LARGE_INTEGER: nanoseconds of the monotonic clock
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const int64_t v = (int64_t)now.tv_sec * 1000000000ll + now.tv_nsec;
    std::memcpy(t, &v, sizeof v);
    return 1;
}
extern "C" void u3tls_os_wipe(void *p, size_t n) { ob_wipe(p, n); }
extern "C" int u3tls_os_error() { return ob_wsa(errno); }
}  // namespace tls_os
#endif
