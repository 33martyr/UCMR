// crt.cpp - the C library symbols the compiler emits calls to in freestanding code (memcpy, memmove, memset, memcmp,
// strlen), C++ new / delete on our heap, and __cxa_pure_virtual. PS3 build only (the host test build has its libc).
// The layer is 64-bit code (see glue.cpp), so no 64-bit division helpers (__udivdi3 ...) are needed: the PPU divides
// 64-bit integers with divd / divdu.
#include "rt.h"

extern "C" {

void *memcpy(void *d, const void *s, size_t n) {
    uint8_t *o = (uint8_t *)d;
    const uint8_t *i = (const uint8_t *)s;
    if ((((uintptr_t)o | (uintptr_t)i) & 7) == 0) {
        for (; n >= 8; n -= 8, o += 8, i += 8) *(uint64_t *)o = *(const uint64_t *)i;
    }
    while (n--) *o++ = *i++;
    return d;
}

void *memmove(void *d, const void *s, size_t n) {
    uint8_t *o = (uint8_t *)d;
    const uint8_t *i = (const uint8_t *)s;
    if (o == i || n == 0) return d;
    if (o < i || o >= i + n) return memcpy(d, s, n);
    while (n--) o[n] = i[n];   // overlapping, destination above the source: copy from the end
    return d;
}

void *memset(void *d, int v, size_t n) {
    uint8_t *o = (uint8_t *)d;
    const uint8_t b = (uint8_t)v;
    if (((uintptr_t)o & 7) == 0 && n >= 8) {
        uint64_t w = b * 0x0101010101010101ull;
        for (; n >= 8; n -= 8, o += 8) *(uint64_t *)o = w;
    }
    while (n--) *o++ = b;
    return d;
}

int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    for (; n; --n, ++x, ++y)
        if (*x != *y) return *x < *y ? -1 : 1;
    return 0;
}

size_t strlen(const char *s) {
    const char *p = s;
    while (*p) ++p;
    return (size_t)(p - s);
}

void __cxa_pure_virtual() {
    rt::log("ps3net: pure virtual call");
    for (;;) rt::sleep_us(1000000);
}

}  // extern "C"

void *operator new(size_t n) { return rt::alloc(n); }
void *operator new[](size_t n) { return rt::alloc(n); }
void operator delete(void *p) noexcept { rt::release(p); }
void operator delete[](void *p) noexcept { rt::release(p); }
void operator delete(void *p, size_t) noexcept { rt::release(p); }
void operator delete[](void *p, size_t) noexcept { rt::release(p); }
