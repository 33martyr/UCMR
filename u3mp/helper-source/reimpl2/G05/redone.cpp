// ---- g05-cinema: the Cinema film store, film choice and Cinema pages (clean-room, written from the group's spec)
// Films live as files in the film directory D of a film stream (stream + 0xb9); a film counts as protected while the
// empty marker file D/p/<name> exists. The list the game shows (list A) is rebuilt from D by the scan. All file access
// goes through the kernel function pointers stored in ExtState and in the helper state object.

extern "C" {
uint8_t *u3h_cin_state(uintptr_t base);
void u3h_cin_netinit(uintptr_t base, void *s);
char *u3h_cin_path(char *out, int size, const char *dir, const char *name);
const int32_t *u3h_cin_localtime(const int64_t *t);
int u3h_cin_game(uintptr_t base, void *s, int16_t *game, uint8_t *st);
void u3h_j07_rec(uintptr_t base);
int u3h_show(uintptr_t base, void *s, uint32_t page, int silent);
void u3h_show_dialog(uintptr_t base, void *s, uint32_t body, uint32_t title, uint32_t action, int32_t buttons,
                     uint32_t extra, uint32_t close);
int u3h_lan_party_size(uintptr_t base);
int u3x_cin_mkdirs(void *s, const char *path);
void u3x_cin_stream_init(uintptr_t base, uint8_t *st, const char *data_root);
void u3x_film_record_header(uintptr_t base, uint8_t *st);
void u3x_film_entry_copy(uint8_t *to, const uint8_t *from);
void u3x_sort_films(uint8_t *list, int count, uint8_t *spare);

// the group's exports (defined inside namespace g05cin below; C linkage keeps these names)
U3X_FN void u3x_cinema(uintptr_t base, void *s);
U3X_FN int u3x_film_toggle_list(uintptr_t base, void *s);
U3X_FN int u3x_film_progress_page(uintptr_t base, void *s, const uint64_t *r);
U3X_FN int u3x_film_open(uintptr_t base, void *s, const uint64_t *r);
U3X_FN int u3x_film_protect(uintptr_t base, void *s, int on);
U3X_FN int u3x_film_select(uintptr_t base, void *s, int idx);
U3X_FN void u3x_cin_scan_free(uintptr_t base, void *s, uint8_t *st);
U3X_FN void u3x_cin_flags(uint8_t *st);
U3X_FN void u3x_cin_scan(uintptr_t base, void *s, uint8_t *st);
U3X_FN void u3x_cin_netinit(uintptr_t base, void *s, const char *data_root);
U3X_FN void u3x_rfc2822(char *out, const int32_t *local, const int32_t *utc);
}

namespace g05cin {
namespace {   // file-local helpers

// image offsets (5.7, 4.2)
constexpr uintptr_t kFilmWriter = 0x17c3ba8;     // film state W
constexpr uintptr_t kFilmReader = 0x17c5cf8;     // film stream R
constexpr uintptr_t kBitsWriter = 0x17c3838;
constexpr uintptr_t kBitsSecond = 0x17c3850;
constexpr uintptr_t kListFlag = 0x16e7168;
constexpr uintptr_t kNetMenuMode = 0x17d603c;
constexpr uintptr_t kOnlineWordA = 0x17d5c6c;
constexpr uintptr_t kOnlineWordB = 0x17d5c68;
constexpr uintptr_t kKeepAllFilms = 0x17d7b09;
constexpr uintptr_t kOnlineId = 0x17d6010;
constexpr uintptr_t kPartySession = 0x17dc298;
constexpr uintptr_t kNetGameManager = 0x17cb060;
constexpr uintptr_t kMenu = 0x17bd080;
constexpr uintptr_t kMenuStepBack = 0x652200;

// ids (5.8)
constexpr uint32_t kProgressPage = 0x1d84d11e;
constexpr uint32_t kFilmListPage = 0x735c4dbe;
constexpr uint32_t kNoCinemaInParty = 0x06718e75;
constexpr uint32_t kNoOnlineFilms = 0x5d425a5b;
constexpr uint32_t kNoLocalFilms = 0x2760b1fd;
constexpr uint32_t kDialogTitle = 0xc6467f2d;
constexpr uint32_t kDialogClose = 0xe1e040aa;
constexpr uint32_t kPartyDialogAction = 0x3a586923;
constexpr uint32_t kLobbyErrorCinema = 5;

// film list entries (5.4) and film files (5.5)
constexpr uintptr_t kEntrySize = 0x1e90;
constexpr uint32_t kHeaderSize = 0x1c78;
constexpr int kMaxFilms = 20;
constexpr uintptr_t kEntryHeader = 0x218, kEntryMode = 0x214, kEntrySize32 = 0x210, kEntryTime = 0x208,
                    kEntryZero = 0x200, kEntryName = 0x100;
constexpr uint32_t kModeOpen = 0x180;            // both bits set = unprotected
constexpr uint32_t kModeKept = 0x100;            // protected

// film stream fields (5.3)
constexpr uintptr_t kStButtons = 0x1dc0, kStRelDir = 0x1dc8, kStSelected = 0x1e48, kStLocalCount = 0x1e4c,
                    kStListA = 0x1e50, kStOnlineCount = 0x1e58, kStListB = 0x1e60, kStNoFilm = 0x1e8c,
                    kStCleared = 0x1fc9, kStHeader = 0x140, kStDir = 0xb9, kStVersion = 0xa0;

// ExtState fields (5.1)
constexpr uintptr_t kXSecondBuf = 0xcd000, kXWriterBuf = 0xad000, kXListB = 0x86340, kXListA = 0x60000,
                    kXBitsReady = 0x40bc, kXToggles = 0x40b4, kXRefreshTarget = 0x40ac, kXRefreshDone = 0x40a8,
                    kXHeaders = 0x40a4, kXOpenHooks = 0x40a0, kXLastGame = 0x4098, kXLastWord = 0x4094,
                    kXSetups = 0x4090, kXSwitches = 0x3a70, kXDirBuf = 0x3270, kXDirOpen = 0x324c,
                    kXFreed = 0x3248, kXRejected = 0x3244, kXListed = 0x3240, kXMkdirs = 0x323c, kXSetupDone = 0x3230,
                    kXStatFile = 0x3228, kXUnlink = 0x3220, kXListDir = 0x3218, kXMakeDir = 0x3210;
constexpr uint32_t kDirBufSize = 0x800;

// state object `s` (5.2)
constexpr uintptr_t kSNative2 = 784, kSLobbyError = 728, kSFileClose = 56, kSFileRead = 40, kSFileOpen = 32;

// kernel calls (4.1)
using StatFileFn = int32_t (*)(const char *name, void *out_record);
using UnlinkFn = int32_t (*)(const char *name);
using ListDirFn = int32_t (*)(int32_t dir_handle, void *records, int32_t capacity, int64_t *base_word);
using MakeDirFn = int32_t (*)(const char *name, int32_t permissions);
using FileCloseFn = void (*)(int32_t handle);
using FileReadFn = int64_t (*)(int32_t handle, void *into, uint64_t count);
using FileOpenFn = int64_t (*)(const char *name, int32_t how, int32_t permissions);
constexpr int32_t kOpenRead = 0, kOpenDir = 0x20000, kOpenWriteNew = 0x601;
constexpr int32_t kPermFile = 0x180, kPermDir = 0x1c0;
constexpr uint32_t kStatRecord = 0x78;
constexpr uintptr_t kStatSize = 0x48, kStatTime = 0x28, kStatMode = 8;
constexpr uintptr_t kRecLength = 4, kRecType = 6, kRecName = 8;
constexpr uint8_t kTypeFile = 8;

// game calls (4.2)
using LockPartyFn = void (*)(void *backend, void *session, int32_t lock_value);
using PickNetGameFn = void (*)(void *manager, int32_t index, void *no_record, uint32_t pick_mode);

constexpr int kPathSize = 0x180;
constexpr int kRelDirChars = 0x7f;
constexpr int kDateChars = 63;

U3X_RO const char kMarkerDir[] = "p";
U3X_RO const char kSlash[] = "/";
U3X_RO const char kCinemaDir[] = "cinema14/";
U3X_RO const char kDaySep[] = ", ";
U3X_RO const char kSpace[] = " ";
U3X_RO const char kColon[] = ":";
U3X_RO const char kZoneSigns[] = {'+', '-'};   // zone separator = a space, then the sign
U3X_RO const char kMonthNames[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
U3X_RO const char kDayNames[] = "SunMonTueWedThuFriSat";

U3X_BSS uint8_t sort_scratch[kEntrySize];

template <typename T> [[gnu::always_inline]] inline void put(void *p, uintptr_t off, T v) {
    *reinterpret_cast<T *>(static_cast<uint8_t *>(p) + off) = v;
}
template <typename F> [[gnu::always_inline]] inline F fn_at(const void *p, uintptr_t off) {
    return reinterpret_cast<F>(rd<uintptr_t>(p, off));
}
[[gnu::always_inline]] inline void bump(uint8_t *x, uintptr_t off, uint32_t by) { put<uint32_t>(x, off, rd<uint32_t>(x, off) + by); }
[[gnu::always_inline]] inline uint8_t *writer(uintptr_t base) { return reinterpret_cast<uint8_t *>(base + kFilmWriter); }
[[gnu::always_inline]] inline const char *film_dir(const uint8_t *st) { return reinterpret_cast<const char *>(st + kStDir); }
[[gnu::always_inline]] inline const char *entry_name(const uint8_t *e) { return reinterpret_cast<const char *>(e + kEntryName); }
[[gnu::always_inline]] inline uint8_t *film_entry(uint8_t *list, int32_t i) { return list + static_cast<intptr_t>(i) * kEntrySize; }
[[gnu::always_inline]] inline bool unprotected(const uint8_t *e) { return (rd<uint32_t>(e, kEntryMode) & kModeOpen) == kModeOpen; }
[[gnu::always_inline]] inline int32_t lower_half(int64_t v) { return static_cast<int32_t>(static_cast<uint32_t>(static_cast<uint64_t>(v))); }

// Cinema on (6.1): the port's switch bit and all four kernel calls present
U3X_FN bool cinema_on(const uint8_t *x) {
    return (rd<uint32_t>(x, kXSwitches) & 2u) != 0 && rd<uintptr_t>(x, kXStatFile) != 0 && rd<uintptr_t>(x, kXUnlink) != 0 &&
           rd<uintptr_t>(x, kXListDir) != 0 && rd<uintptr_t>(x, kXMakeDir) != 0;
}

U3X_FN int32_t online_now(uintptr_t base) {
    return (at<int32_t>(base + kOnlineWordA) != 0 || at<int32_t>(base + kOnlineWordB) != 0) ? 1 : 0;
}

// open a file for reading; the handle (lower half of the result), negative on failure
U3X_FN int32_t open_for_reading(void *s, const char *path) {
    return lower_half(fn_at<FileOpenFn>(s, kSFileOpen)(path, kOpenRead, 0));
}

// read until `want` bytes are in or the file has no more; result = bytes read
U3X_FN uint32_t read_up_to(void *s, int32_t h, uint8_t *into, uint32_t want) {
    const FileReadFn read = fn_at<FileReadFn>(s, kSFileRead);
    uint32_t bytes_in = 0;
    while (bytes_in < want) {
        const int64_t k = read(h, into + bytes_in, want - bytes_in);
        if (k <= 0) break;
        bytes_in += (static_cast<uint64_t>(k) > want - bytes_in) ? want - bytes_in : static_cast<uint32_t>(k);
    }
    return bytes_in;
}

// D/p into `pdir`, D/p/<name> into `marker`
U3X_FN void marker_paths(char *pdir, char *marker, const char *dir, const char *name) {
    u3h_cin_path(pdir, kPathSize, dir, kMarkerDir);
    u3h_cin_path(marker, kPathSize, pdir, name);
}

U3X_FN bool same_name(const uint8_t *a, const uint8_t *b) {
    for (uintptr_t i = 0; i < 0x100; ++i) {
        if (a[i] != b[i]) return false;
        if (a[i] == 0) return true;
    }
    return true;
}

// is `name` among the first (online count) entries of list B?
U3X_FN bool on_list_b(const uint8_t *st, const uint8_t *name) {
    uint8_t *list_b = rd<uint8_t *>(st, kStListB);
    const int32_t count = rd<int32_t>(st, kStOnlineCount);
    if (list_b == nullptr) return false;
    for (int32_t j = 0; j < count; ++j)
        if (same_name(film_entry(list_b, j) + kEntryName, name)) return true;
    return false;
}

// ---- the scan (6.10)

// One regular file of D: fill the entry `e` and return true when it is a good film; delete it when it is rejected.
U3X_FN bool take_film(uintptr_t base, void *s, const uint8_t *st, uint8_t *e, const char *listed_name) {
    uint8_t *x = u3h_ext();
    char *name = reinterpret_cast<char *>(e + kEntryName);
    int k = 0;
    while (k < 0xff && listed_name[k] != 0) { name[k] = listed_name[k]; ++k; }
    name[k] = 0;

    char path[kPathSize];
    u3h_cin_path(path, kPathSize, film_dir(st), name);
    const int32_t h = open_for_reading(s, path);
    if (h < 0) return false;                                   // unreadable
    uint8_t stat_rec[kStatRecord];
    const bool known = fn_at<StatFileFn>(x, kXStatFile)(path, stat_rec) == 0;
    const uint32_t bytes_in = known ? read_up_to(s, h, e + kEntryHeader, kHeaderSize) : 0;
    fn_at<FileCloseFn>(s, kSFileClose)(h);
    if (!known) return false;                                  // unreadable

    const bool good = bytes_in == kHeaderSize && rd<uint32_t>(e, kEntryHeader) == rd<uint32_t>(st, kStVersion) &&
                      (rd<int32_t>(e, kEntryHeader + 4) == online_now(base) || at<uint8_t>(base + kKeepAllFilms) != 0);
    if (!good) {
        fn_at<UnlinkFn>(x, kXUnlink)(path);
        bump(x, kXRejected, 1);
        return false;
    }

    const int64_t mtime = rd<int64_t>(stat_rec, kStatTime);
    const uint32_t size = static_cast<uint32_t>(rd<uint64_t>(stat_rec, kStatSize));
    const uint32_t mode = rd<uint16_t>(stat_rec, kStatMode);
    char pdir[kPathSize], marker[kPathSize];
    marker_paths(pdir, marker, film_dir(st), name);
    const bool kept = fn_at<StatFileFn>(x, kXStatFile)(marker, stat_rec) == 0;

    put<uint32_t>(e, kEntryMode, kept ? kModeKept : mode);
    put<uint32_t>(e, kEntrySize32, size);
    put<int64_t>(e, kEntryTime, mtime);
    e[kEntryZero] = 0;
    const int32_t *cal = u3h_cin_localtime(&mtime);
    u3x_rfc2822(reinterpret_cast<char *>(e), cal, cal);
    return true;
}

// Walk the listing of the open directory `dh`; good films fill list entries 0..n-1 in listing order. Result n.
U3X_FN int collect_films(uintptr_t base, void *s, const uint8_t *st, uint8_t *list, int32_t dh) {
    uint8_t *x = u3h_ext();
    uint8_t *block = x + kXDirBuf;
    const ListDirFn list_dir = fn_at<ListDirFn>(x, kXListDir);
    int found = 0;
    while (found < kMaxFilms) {
        int64_t word;
        int32_t bytes = list_dir(dh, block, static_cast<int32_t>(kDirBufSize), &word);
        if (bytes <= 0) break;
        if (bytes > static_cast<int32_t>(kDirBufSize)) bytes = static_cast<int32_t>(kDirBufSize);
        int32_t byte_pos = 0;
        while (found < kMaxFilms && byte_pos + static_cast<int32_t>(kRecName) <= bytes) {
            const uint8_t *rec = block + byte_pos;
            const uint16_t length = rd<uint16_t>(rec, kRecLength);
            if (length < kRecName) break;                      // malformed: drop the rest of this block
            if (rec[kRecType] == kTypeFile &&
                take_film(base, s, st, film_entry(list, found), reinterpret_cast<const char *>(rec + kRecName)))
                ++found;
            byte_pos += length;
        }
    }
    return found;
}

// ---- free a list place before recording (6.9)
U3X_FN void drop_oldest_open_film(uint8_t *st) {
    uint8_t *x = u3h_ext();
    uint8_t *list = rd<uint8_t *>(st, kStListA);
    if (list == nullptr) return;
    for (int32_t i = kMaxFilms - 1; i >= 0; --i) {
        uint8_t *e = film_entry(list, i);
        if (!unprotected(e)) continue;
        char path[kPathSize];
        u3h_cin_path(path, kPathSize, film_dir(st), entry_name(e));
        if (fn_at<UnlinkFn>(x, kXUnlink)(path) < 0) continue;
        for (int32_t k = i; k < kMaxFilms - 1; ++k) u3x_film_entry_copy(film_entry(list, k), film_entry(list, k + 1));
        put<int32_t>(st, kStLocalCount, kMaxFilms - 1);
        bump(x, kXFreed, 1);
        return;
    }
}

// ---- set-up helpers (6.11)
U3X_FN void clear_list(uint8_t *list) {
    uint64_t *q = reinterpret_cast<uint64_t *>(list);
    for (uintptr_t i = 0; i < kMaxFilms * kEntrySize / 8; ++i) q[i] = 0;
}

U3X_FN void ready_bit_stream(uintptr_t record, uint8_t *own_buffer) {
    uint8_t *r = reinterpret_cast<uint8_t *>(record);
    if (rd<uintptr_t>(r, 0) == 0) put<uint8_t *>(r, 0, own_buffer);
    put<uint32_t>(r, 8, 0);
    put<uint32_t>(r, 0xc, 0x100000);
    put<uint32_t>(r, 0x10, 0);
}

// text writer with a character limit
struct TextOut {
    char *to;
    int n;
    int limit;
    [[gnu::always_inline]] void ch(char c) { if (n < limit) to[n++] = c; }
    [[gnu::always_inline]] void text(const char *t) { while (*t != 0 && n < limit) to[n++] = *t++; }
    [[gnu::always_inline]] void end() { to[n] = 0; }
};

U3X_FN void write_rel_dir(char *out, const char *online_id) {
    TextOut o{out, 0, kRelDirChars};
    o.text(kCinemaDir);
    o.text(online_id);
    o.text(kSlash);
    o.end();
}

// ---- date text helpers (6.12)
U3X_FN void put_number(TextOut &o, int64_t v, int min_digits) {
    uint64_t m = static_cast<uint64_t>(v);
    if (v < 0) { o.ch('-'); m = 0 - m; }
    char digits[20];
    int k = 0;
    do { digits[k++] = static_cast<char>('0' + m % 10); m /= 10; } while (m != 0);
    while (k < min_digits) digits[k++] = '0';
    while (k > 0) o.ch(digits[--k]);
}

U3X_FN void put_abbrev(TextOut &o, const char *names, int32_t which) {
    const char *p = names + which * 3;
    o.ch(p[0]); o.ch(p[1]); o.ch(p[2]);
}

U3X_FN int64_t zone_minutes(const int32_t *local, const int32_t *utc) {
    const int64_t days = (static_cast<int64_t>(local[5]) - utc[5]) * 366 + (static_cast<int64_t>(local[7]) - utc[7]);
    const int64_t step = days <= -2 ? 1 : (days >= 2 ? -1 : days);
    return step * 1440 + (static_cast<int64_t>(local[2]) - utc[2]) * 60 + (static_cast<int64_t>(local[1]) - utc[1]);
}

// ---- pages and party
U3X_FN void lock_party_if_free(uintptr_t base) {
    uint8_t *session = reinterpret_cast<uint8_t *>(base + kPartySession);
    const bool ours = rd<uint32_t>(session, 0x12e4) == rd<uint32_t>(session, 0x12e8);
    const bool none_joined = rd<uint64_t>(session, 0x18) == 0;
    if (!ours && !none_joined) return;
    uint8_t *backend = rd<uint8_t *>(session, 8);
    if (backend == nullptr) return;
    uint8_t *table = rd<uint8_t *>(backend, 0);
    if (table == nullptr) return;
    const LockPartyFn lock = fn_at<LockPartyFn>(table, 0x40);
    if (lock == nullptr) return;
    lock(backend, session, 1);
}

U3X_FN void pick_net_game(uintptr_t base, void *s, int32_t index) {
    const PickNetGameFn pick = fn_at<PickNetGameFn>(s, kSNative2);
    if (pick != nullptr) pick(reinterpret_cast<void *>(base + kNetGameManager), index, nullptr, 0xcu);
}

// open the progress page with refresh target `target`, then mark the refresh done
U3X_FN void show_progress(uintptr_t base, void *s, uint32_t target) {
    uint8_t *x = u3h_ext();
    put<uint32_t>(x, kXRefreshTarget, target);
    put<uint32_t>(x, kXRefreshDone, 0);
    u3h_show(base, s, kProgressPage, 0);
}

U3X_FN void refresh_finished(uintptr_t base, void *s) {
    uint8_t *x = u3h_ext();
    const uint32_t target = rd<uint32_t>(x, kXRefreshTarget);
    if (target == 0)
        game_call<void>(base + kMenuStepBack, base + kMenu, static_cast<int32_t>(0));
    else
        u3h_show(base, s, target, 0);

    uint8_t *w = writer(base);
    uint8_t &flag = at<uint8_t>(base + kListFlag);
    if (flag == 0) {
        if (rd<int32_t>(w, kStOnlineCount) == 0) {
            u3h_show_dialog(base, s, kNoOnlineFilms, kDialogTitle, 0, 0, 0, kDialogClose);
            flag = 1;
        }
    } else if (rd<int32_t>(w, kStLocalCount) == 0) {
        u3h_show_dialog(base, s, kNoLocalFilms, kDialogTitle, 0, 0, 0, kDialogClose);
    }
}

}  // namespace (file-local helpers)

// ---- the group's exports (C linkage: the names are global although defined in this namespace)

extern "C" U3X_FN void u3x_rfc2822(char *out, const int32_t *local, const int32_t *utc) {
    TextOut o{out, 0, kDateChars};
    put_abbrev(o, kDayNames, local[6] % 7);
    o.text(kDaySep);
    put_number(o, local[3], 2);
    o.text(kSpace);
    put_abbrev(o, kMonthNames, local[4] % 12);
    o.text(kSpace);
    put_number(o, static_cast<int64_t>(local[5]) + 1900, 4);
    o.text(kSpace);
    put_number(o, local[2], 2);
    o.text(kColon);
    put_number(o, local[1], 2);
    o.text(kColon);
    put_number(o, local[0], 2);
    const int64_t zone = zone_minutes(local, utc);
    o.text(kSpace);
    o.ch(kZoneSigns[zone < 0 ? 1 : 0]);
    const uint64_t magnitude = zone < 0 ? 0 - static_cast<uint64_t>(zone) : static_cast<uint64_t>(zone);
    put_number(o, static_cast<int64_t>(magnitude / 60), 2);
    put_number(o, static_cast<int64_t>(magnitude % 60), 2);
    o.end();
}

extern "C" U3X_FN void u3x_cin_flags(uint8_t *st) {
    uint8_t protect = 0, unprotect = 0, upload = 0;
    uint8_t *list = rd<uint8_t *>(st, kStListA);
    if (list != nullptr) {
        const uint8_t *e = film_entry(list, rd<int32_t>(st, kStSelected));
        const bool open = unprotected(e);
        protect = open ? 1 : 0;
        unprotect = open ? 0 : 1;
        upload = on_list_b(st, e + kEntryName) ? 0 : 1;
    }
    uint8_t *b = st + kStButtons;
    b[0] = protect;
    b[1] = protect;
    b[2] = unprotect;
    b[3] = upload;
    b[4] = 0;
    b[5] = 0;
    b[6] = 0;
    b[7] = 0;
}

extern "C" U3X_FN void u3x_cin_scan(uintptr_t base, void *s, uint8_t *st) {
    uint8_t *list = rd<uint8_t *>(st, kStListA);
    if (list == nullptr) {
        put<int32_t>(st, kStLocalCount, 0);
        return;
    }
    uint8_t *x = u3h_ext();
    const int64_t opened = fn_at<FileOpenFn>(s, kSFileOpen)(film_dir(st), kOpenDir, 0);
    const int32_t dh = lower_half(opened);
    put<uint32_t>(x, kXDirOpen, static_cast<uint32_t>(dh));
    int found = 0;
    if (dh >= 0) {
        found = collect_films(base, s, st, list, dh);
        fn_at<FileCloseFn>(s, kSFileClose)(dh);
        if (found > 1) u3x_sort_films(list, found, sort_scratch);
    }
    put<int32_t>(st, kStLocalCount, found);
    put<uint32_t>(x, kXListed, static_cast<uint32_t>(found));
}

extern "C" U3X_FN void u3x_cin_scan_free(uintptr_t base, void *s, uint8_t *st) {
    u3x_cin_scan(base, s, st);
    if (rd<int32_t>(st, kStLocalCount) == kMaxFilms) drop_oldest_open_film(st);
}

extern "C" U3X_FN void u3x_cin_netinit(uintptr_t base, void *s, const char *data_root) {
    uint8_t *x = u3h_ext();
    if (!cinema_on(x)) return;
    clear_list(x + kXListA);
    clear_list(x + kXListB);
    ready_bit_stream(base + kBitsWriter, x + kXWriterBuf);
    ready_bit_stream(base + kBitsSecond, x + kXSecondBuf);
    bump(x, kXBitsReady, 2);

    uint8_t *w = writer(base);
    u3x_cin_stream_init(base, w, data_root);
    u3x_cin_stream_init(base, reinterpret_cast<uint8_t *>(base + kFilmReader), data_root);
    for (uintptr_t i = 0; i < 8; ++i) w[kStButtons + i] = 0;
    write_rel_dir(reinterpret_cast<char *>(w + kStRelDir), reinterpret_cast<const char *>(base + kOnlineId));
    put<uint8_t *>(w, kStListA, x + kXListA);
    put<uint8_t *>(w, kStListB, x + kXListB);
    put<int32_t>(w, kStNoFilm, -1);
    w[kStCleared] = 0;

    put<uint32_t>(x, kXMkdirs, static_cast<uint32_t>(u3x_cin_mkdirs(s, film_dir(w))));
    put<uint32_t>(x, kXSetupDone, 1);
    bump(x, kXSetups, 1);
}

extern "C" U3X_FN int u3x_film_select(uintptr_t base, void *s, int idx) {
    uint8_t *w = writer(base);
    uint8_t *list = rd<uint8_t *>(w, kStListA);
    if (list == nullptr || idx >= rd<int32_t>(w, kStLocalCount)) return -1;

    char path[kPathSize];
    u3h_cin_path(path, kPathSize, film_dir(w), entry_name(film_entry(list, idx)));
    const int32_t h = open_for_reading(s, path);
    put<int32_t>(w, kStSelected, idx);
    if (h < 0) return -1;
    uint64_t words = 0;                                        // the two stream words after the header
    if (read_up_to(s, h, w + kStHeader, kHeaderSize) == kHeaderSize)
        read_up_to(s, h, reinterpret_cast<uint8_t *>(&words), 8);
    fn_at<FileCloseFn>(s, kSFileClose)(h);

    uint8_t *x = u3h_ext();
    int16_t game = static_cast<int16_t>(static_cast<uint16_t>(words >> 32));
    put<uint32_t>(x, kXLastWord, static_cast<uint32_t>(words));
    put<uint32_t>(x, kXLastGame, static_cast<uint32_t>(static_cast<int32_t>(game)));
    if (u3h_cin_game(base, s, &game, w) != 0) pick_net_game(base, s, game);
    u3x_cin_flags(w);
    return 0;
}

extern "C" U3X_FN int u3x_film_protect(uintptr_t base, void *s, int on) {
    uint8_t *w = writer(base);
    uint8_t *list = rd<uint8_t *>(w, kStListA);
    if (list == nullptr) return 1;
    uint8_t *x = u3h_ext();
    if (!cinema_on(x)) return 1;

    uint8_t *e = film_entry(list, rd<int32_t>(w, kStSelected));
    char pdir[kPathSize], marker[kPathSize];
    marker_paths(pdir, marker, film_dir(w), entry_name(e));
    fn_at<MakeDirFn>(x, kXMakeDir)(pdir, kPermDir);
    if (on != 0) {
        const int32_t h = lower_half(fn_at<FileOpenFn>(s, kSFileOpen)(marker, kOpenWriteNew, kPermFile));
        if (h >= 0) {
            fn_at<FileCloseFn>(s, kSFileClose)(h);
            put<uint32_t>(e, kEntryMode, kModeKept);
        }
    } else {
        fn_at<UnlinkFn>(x, kXUnlink)(marker);
        uint8_t stat_rec[kStatRecord];
        if (fn_at<StatFileFn>(x, kXStatFile)(marker, stat_rec) != 0) put<uint32_t>(e, kEntryMode, kModeOpen);
    }
    u3x_cin_flags(w);
    return 1;
}

extern "C" U3X_FN int u3x_film_open(uintptr_t base, void *s, const uint64_t *r) {
    uint8_t *x = u3h_ext();
    bump(x, kXOpenHooks, 1);
    uint8_t *w = writer(base);
    if ((r[5] & 0xff) != 0 || r[4] != reinterpret_cast<uintptr_t>(w) || !cinema_on(x)) return 0;
    if (rd<uint32_t>(x, kXSetupDone) == 0) u3h_cin_netinit(base, s);
    u3h_j07_rec(base);
    u3x_cin_scan_free(base, s, w);
    if (rd<int32_t>(w, kStLocalCount) != kMaxFilms) {
        u3x_film_record_header(base, w);
        bump(x, kXHeaders, 1);
    }
    return 0;
}

extern "C" U3X_FN int u3x_film_toggle_list(uintptr_t base, void *s) {
    uint8_t *x = u3h_ext();
    if (!cinema_on(x)) return 1;
    uint8_t &flag = at<uint8_t>(base + kListFlag);
    const uint8_t was = flag;
    flag = static_cast<uint8_t>(was ^ 1u);
    show_progress(base, s, 0);
    bump(x, kXToggles, 1);
    if (was == 0) u3x_cin_scan(base, s, writer(base));
    put<uint32_t>(x, kXRefreshDone, 1);
    return 1;
}

extern "C" U3X_FN int u3x_film_progress_page(uintptr_t base, void *s, const uint64_t *r) {
    uint8_t *x = u3h_ext();
    if (!cinema_on(x)) return 1;
    const int32_t *event = reinterpret_cast<const int32_t *>(r[4]);
    if (event == nullptr) return 1;
    const int32_t kind = event[0];
    if (kind == 6) {
        if (rd<uint32_t>(x, kXRefreshDone) != 0) refresh_finished(base, s);
    } else if (kind == 2 || kind == 3 || kind == 4) {
        u3x_cin_flags(writer(base));
    }
    return 1;
}

extern "C" U3X_FN void u3x_cinema(uintptr_t base, void *s) {
    if (u3h_lan_party_size(base) > 1) {
        u3h_show_dialog(base, s, kNoCinemaInParty, kDialogTitle, kPartyDialogAction, 0, 0, kDialogClose);
        return;
    }
    if (rd<uintptr_t>(s, kSNative2) == 0) {
        put<uint32_t>(s, kSLobbyError, kLobbyErrorCinema);
        return;
    }
    at<uint32_t>(base + kNetMenuMode) = 4;
    lock_party_if_free(base);
    uint8_t *x = u3h_ext();
    const bool on = cinema_on(x);
    if (on) {
        if (rd<uint32_t>(x, kXSetupDone) == 0) u3h_cin_netinit(base, s);
        u3x_cin_scan(base, s, writer(base));
    }
    pick_net_game(base, s, -1);
    if (on) u3x_film_select(base, s, 0);
    show_progress(base, s, kFilmListPage);
    put<uint32_t>(x, kXRefreshDone, 1);
}

}  // namespace g05cin
