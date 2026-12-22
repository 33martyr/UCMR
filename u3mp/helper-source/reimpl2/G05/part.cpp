// G05. Cinema: film directory, film scan, select / protect, slot freeing, progress page, list toggle, lobby entry.
// Written from the behaviour description spec/G05_cinema_directory.md.

extern "C" {
// C part and other groups
uint8_t *u3h_ext(void);

// this group
int u3x_cin_mkdirs(void *s, const char *path);
void u3x_cin_stream_init(uintptr_t base, uint8_t *st, const char *data_root);
void u3x_cin_netinit(uintptr_t base, void *s, const char *data_root);
void u3x_cin_scan(uintptr_t base, void *s, uint8_t *st);
void u3x_cin_flags(uint8_t *st);
void u3x_cin_scan_free(uintptr_t base, void *s, uint8_t *st);
void u3x_rfc2822(char *out, const int32_t *local, const int32_t *utc);
int u3x_film_select(uintptr_t base, void *s, int idx);
int u3x_film_protect(uintptr_t base, void *s, int on);
int u3x_film_open(uintptr_t base, void *s, const uint64_t *r);
int u3x_film_progress_page(uintptr_t base, void *s, const uint64_t *r);
int u3x_film_toggle_list(uintptr_t base, void *s);
void u3x_cinema(uintptr_t base, void *s);
}

namespace g05 {

// ---- sizes and ids
constexpr uint32_t HEADER_SIZE = 0x1c78;                           // film header at the start of a film file
constexpr uint32_t FILM_FORMAT = 14;                               // film format number
constexpr uint32_t HEADER_VERSION = HEADER_SIZE << 16 | FILM_FORMAT;

// ---- image offsets (game data and functions)
constexpr uintptr_t G_ONLINE_ID = 0x17d6010;

// ---- film stream fields
constexpr uintptr_t ST_VERSION = 0xa0, ST_DIR = 0xb9;

// ---- ExtState fields
constexpr uintptr_t X_MKDIR = 0x3210;

// ---- texts
U3X_RO const char T_SLASH[] = "/";
U3X_RO const char T_CINEMA_DIR[] = "/cinema";

// ---- platform functions (System V)
using OpenFn = int64_t (*)(const char *path, int32_t flags, int32_t mode);
using CloseFn = void (*)(int32_t fd);
using MkdirFn = int32_t (*)(const char *path, int32_t mode);

// a field to write
template <typename T> [[gnu::always_inline]] inline T &fld(void *p, uintptr_t off) {
    return *reinterpret_cast<T *>(static_cast<uint8_t *>(p) + off);
}
[[gnu::always_inline]] inline char *chars(uint8_t *p, uintptr_t off) { return reinterpret_cast<char *>(p + off); }

// only the low 32 bits of the open result count
[[gnu::always_inline]] inline int32_t os_open(void *s, const char *path, int32_t flags, int32_t mode) {
    return static_cast<int32_t>(rd<OpenFn>(s, 32)(path, flags, mode));
}
[[gnu::always_inline]] inline void os_close(void *s, int32_t fd) { rd<CloseFn>(s, 56)(fd); }

// appends text while the write position is below end; a NUL at the final position, which is returned
U3X_FN static char *put_text(char *o, char *end, const char *text) {
    while (*text && o < end) *o++ = *text++;
    *o = 0;
    return o;
}

// appends a decimal number: '-' when negative, zero-padded to at least `width` digits, never cut to `width`
U3X_FN static char *put_number(char *o, char *end, int64_t value, int width) {
    char digits[24];
    int n = 0;
    uint64_t rest = value < 0 ? 0 - static_cast<uint64_t>(value) : static_cast<uint64_t>(value);
    do {
        digits[n++] = static_cast<char>('0' + rest % 10);
        rest /= 10;
    } while (rest);
    while (n < width && n < 22) digits[n++] = '0';
    if (value < 0 && o < end) *o++ = '-';
    while (n && o < end) *o++ = digits[--n];
    *o = 0;
    return o;
}

// "<format number>/<online id>" behind a prefix, the common tail of both directory texts
U3X_FN static char *put_film_folder(uintptr_t base, char *o, char *end) {
    o = put_number(o, end, FILM_FORMAT, 0);
    o = put_text(o, end, T_SLASH);
    return put_text(o, end, reinterpret_cast<const char *>(base + G_ONLINE_ID));
}

}  // namespace g05

extern "C" {

// Makes sure a directory exists, missing parents first. 0 = it exists now, -1 = not.
U3X_FN int u3x_cin_mkdirs(void *s, const char *path) {
    using namespace g05;
    const int32_t fd = os_open(s, path, 0x20000, 0);
    if (fd >= 0) {
        os_close(s, fd);
        return 0;
    }
    // the parent: up to the last '/' within the first 0x7f characters
    char parent[0x80];
    int slash = -1;
    for (int i = 0; i < 0x7f && path[i]; ++i) {
        parent[i] = path[i];
        if (path[i] == '/') slash = i;
    }
    if (slash > 0) {
        parent[slash] = 0;
        if (u3x_cin_mkdirs(s, parent) != 0) return -1;
    }
    return rd<MkdirFn>(u3h_ext(), X_MKDIR)(path, 0x1c0) == 0 ? 0 : -1;
}

// File state, header version and film directory of a film stream.
U3X_FN void u3x_cin_stream_init(uintptr_t base, uint8_t *st, const char *data_root) {
    using namespace g05;
    for (uintptr_t off = 0x08; off <= 0x18; off += 4) fld<uint32_t>(st, off) = 0;
    fld<uint32_t>(st, ST_VERSION) = HEADER_VERSION;
    char *o = chars(st, ST_DIR);
    char *const end = o + 0x7f;
    o = put_text(o, end, data_root);
    o = put_text(o, end, T_CINEMA_DIR);
    put_film_folder(base, o, end);
}

}  // extern "C"
