// ---- G26: the co-op missions list, taking a mission, the time-left texts (written from spec/G26_missions.md)

extern "C" {
// the C part and other groups
int u3h_gate_closed(uintptr_t base, int32_t *ev);
int u3h_sym_ready(uintptr_t base, void *s, uint32_t id);
uint32_t u3h_active_page(uintptr_t base);
uint32_t u3h_current_tab(uintptr_t base, void *s);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
void u3h_text_num(uintptr_t base, void *s, char *buf, uint32_t size, uint32_t id, int32_t value);
int32_t u3h_icon_index(uintptr_t base, uint32_t id);
void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);
void u3h_show_dialog(uintptr_t base, void *s, uint32_t body, uint32_t title, uint32_t action, int32_t buttons,
                     uint32_t extra, uint32_t close);
uint32_t u3h_crc_sid(const char *name);

// this group
int u3x_missions_source(uintptr_t base, int32_t *ev, void *s);
int u3x_take_mission(uint8_t *owner, uint8_t *profile, const uint8_t *set, uint32_t row,
                     uint8_t (*can)(uint8_t *owner, uint8_t *mission, int flag),
                     int (*done)(uint8_t *profile, uint32_t id), int64_t (*clock)(int64_t *out));
uint8_t *u3x_mission_set(uintptr_t base, void *s, int32_t set);
int32_t u3x_mission_seconds_left(const uint8_t *pr);
void u3x_x79_num(char *o, int32_t v);
void u3x_mission_time_text(uintptr_t base, void *s, int32_t t, char *o);
uint8_t *u3x_mission_obj(uintptr_t base);
uint8_t *u3x_mission_profile(uintptr_t base);
int u3x_mission_finished(const uint8_t *pr, uint32_t id);
int32_t u3x_player_level(uintptr_t base, void *s, uint8_t *pr);
}

namespace g26 {
namespace {

// the helper's own text
U3X_RO const char SPACE[] = " ";

// game data (image offsets)
constexpr uintptr_t IMG_MISSION_USER = 0x17c23a0;
constexpr uintptr_t IMG_MISSION_OBJECTS = 0x17da200;
constexpr uintptr_t IMG_PROFILES = 0x17dd610;
constexpr uintptr_t IMG_LEVEL_OVERRIDE = 0x17d7abc;
constexpr uintptr_t IMG_TEXT_DB = 0x17026b8;

// profile object
constexpr uintptr_t PR_COMPLETED = 0xecc, PR_START = 0x1868;

constexpr uint32_t SYM_MISSION_TABLE = 0x4360c988;
constexpr int32_t WINDOW_SECONDS = 86400;   // a mission runs 24 hours

// texts with number placeholders
constexpr uint32_t TEXT_MINUTE = 0x9d59ec8a, TEXT_MINUTES = 0x38e8ba93, TEXT_HOUR = 0x669b8ea8, TEXT_HOURS = 0x5879aefb;
constexpr uint32_t TEXT_HOUR_MINUTE = 0x7ce24100, TEXT_HOUR_MINUTES = 0x422d0b5d, TEXT_HOURS_MINUTE = 0xe8f6e6ab,
                   TEXT_HOURS_MINUTES = 0x6093ed1f;

using SymbolFn = uint8_t *(*)(uint32_t id);                                                     // native 13
using RankFn = uint32_t (*)(uint8_t *profile);                                                  // native 21
using NumberTextFn = void (*)(uintptr_t db, char *buf, uint32_t size, uint32_t id, int64_t first, int64_t second);   // 38
using ClockFn = int64_t (*)(int64_t *out);

// native k of the state object, as it is now (may be null)
template <typename F> [[gnu::always_inline]] inline F native(const void *s, int k) { return rd<F>(s, 768 + 8 * k); }

U3X_FN char *put_text(char *p, const char *t) {
    while (*t) *p++ = *t++;
    return p;
}

// decimal digits of a magnitude, with a minus sign in front and a comma between groups of three when asked
U3X_FN char *put_digits(char *p, uint32_t magnitude, bool negative, bool grouped) {
    char digit[10];
    int n = 0;
    do {
        digit[n++] = static_cast<char>('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude);
    if (negative) *p++ = '-';
    while (n) {
        *p++ = digit[--n];
        if (grouped && n && n % 3 == 0) *p++ = ',';
    }
    return p;
}

U3X_FN char *put_signed(char *p, int32_t v, bool grouped) {
    const uint32_t u = static_cast<uint32_t>(v);
    return put_digits(p, v < 0 ? 0u - u : u, v < 0, grouped);
}

// one call of native 21 (the caller has tested the pointer): the whole rank word as a signed number
U3X_FN int32_t rank_word(void *s, uint8_t *profile) { return static_cast<int32_t>(native<RankFn>(s, 21)(profile)); }

}  // namespace
}  // namespace g26

extern "C" {

// ---- the four small accessors

U3X_FN uint8_t *u3x_mission_obj(uintptr_t base) {
    const uint32_t user = at<uint32_t>(base + g26::IMG_MISSION_USER) & 3;
    return reinterpret_cast<uint8_t *>(base + g26::IMG_MISSION_OBJECTS + 0x1018 * user);
}

U3X_FN uint8_t *u3x_mission_profile(uintptr_t base) {
    uint8_t *const profiles = at<uint8_t *>(base + g26::IMG_PROFILES);
    if (!profiles) return nullptr;
    return profiles + 0x7b00 * (at<uint32_t>(base + g26::IMG_MISSION_USER) & 3);
}

U3X_FN int u3x_mission_finished(const uint8_t *pr, uint32_t id) {
    if (!pr || id >= 0x400) return 0;
    return rd<uint8_t>(pr, g26::PR_COMPLETED + id / 8) >> (id & 7) & 1;
}

U3X_FN int32_t u3x_player_level(uintptr_t base, void *s, uint8_t *pr) {
    const int32_t override_level = at<int32_t>(base + g26::IMG_LEVEL_OVERRIDE);
    if (override_level) return override_level - 1;
    if (!pr || !g26::native<g26::RankFn>(s, 21)) return 0;
    return g26::rank_word(s, pr);
}

// ---- the mission set of a number, out of the game's mission table

U3X_FN uint8_t *u3x_mission_set(uintptr_t base, void *s, int32_t set) {
    if (!u3h_sym_ready(base, s, g26::SYM_MISSION_TABLE)) return nullptr;
    const g26::SymbolFn symbol = g26::native<g26::SymbolFn>(s, 13);
    const uint8_t *const table = symbol ? symbol(g26::SYM_MISSION_TABLE) : nullptr;
    if (!table || set < 0 || static_cast<uint32_t>(set) >= rd<uint32_t>(table, 0)) return nullptr;
    return rd<uint8_t *>(table, 8) + 0x20 * static_cast<uintptr_t>(set);
}

// ---- seconds left of the active mission's 24 hours

U3X_FN int32_t u3x_mission_seconds_left(const uint8_t *pr) {
    const uint32_t start = pr ? rd<uint32_t>(pr, g26::PR_START) : 0;
    if (!start) return 0;
    const g26::ClockFn clock = rd<g26::ClockFn>(ext_eb(), 4 * 4);
    if (!clock) return 0;
    const uint64_t now = static_cast<uint64_t>(clock(nullptr));
    const int64_t left = static_cast<int64_t>(g26::WINDOW_SECONDS - (now - start));
    if (left < 0) return 0;
    if (left > g26::WINDOW_SECONDS) return g26::WINDOW_SECONDS;
    return static_cast<int32_t>(left);
}

// ---- a text without any digit gets the number put in front

U3X_FN void u3x_x79_num(char *o, int32_t v) {
    for (const char *c = o; *c; ++c)
        if (*c >= '0' && *c <= '9') return;
    char old[40];
    int n = 0;
    for (; n < 40 && o[n]; ++n) old[n] = o[n];
    char *p = g26::put_signed(o, v, false);
    p = g26::put_text(p, g26::SPACE);
    for (int i = 0; i < n; ++i) *p++ = old[i];
    *p = 0;
}

// ---- "h hours m minutes" of a time in seconds

U3X_FN void u3x_mission_time_text(uintptr_t base, void *s, int32_t t, char *o) {
    o[0] = 0;
    const g26::NumberTextFn write = g26::native<g26::NumberTextFn>(s, 38);
    if (!write) return;
    const int32_t hours = t / 3600, minutes = t / 60 % 60;
    const bool one_number = hours == 0 || minutes == 0;
    uint32_t id;
    if (hours == 0) id = minutes == 1 ? g26::TEXT_MINUTE : g26::TEXT_MINUTES;
    else if (minutes == 0) id = hours == 1 ? g26::TEXT_HOUR : g26::TEXT_HOURS;
    else if (hours == 1) id = minutes == 1 ? g26::TEXT_HOUR_MINUTE : g26::TEXT_HOUR_MINUTES;
    else id = minutes == 1 ? g26::TEXT_HOURS_MINUTE : g26::TEXT_HOURS_MINUTES;
    const int32_t first = hours == 0 ? minutes : hours;
    write(base + g26::IMG_TEXT_DB, o, 0x40, id, first, one_number ? 0 : minutes);
    if (one_number) u3x_x79_num(o, first);
}
}  // extern "C"
