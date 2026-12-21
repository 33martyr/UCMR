/* string.h - freestanding shim for the BearSSL headers (third-party build glue): the few functions they name.
 * crt.cpp defines them for the PS3 build; the host test build uses its C library and never sees this file. */
#ifndef PS3NET_SHIM_STRING_H
#define PS3NET_SHIM_STRING_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int v, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
#ifdef __cplusplus
}
#endif
#endif
