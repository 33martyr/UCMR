// G45 part A: medal conditions over the kill history (weapons and float maths).
// Written from spec/G45_medal_conditions.md.

extern "C" {
void u3h_kr_stat(uintptr_t base, void *s, uint32_t id, uint32_t amount, uint8_t *np);
uint8_t *u3h_kr_prec(uint8_t *S, uint8_t *np);
uint32_t u3x_net_player_id(const uint8_t *np);
uint32_t u3x_weapon_for_stat(const uint32_t *fixed, const uint32_t *extra, uint32_t number);
uint32_t u3x_weapon_stat_number(const uint32_t *fixed, const uint32_t *extra, uint32_t weapon);
int u3x_kr_weapon_group(uintptr_t base, uint32_t weapon);

void u3x_kr_379c18(uintptr_t base, void *s, uint8_t *knp, uint8_t *info);
void u3x_kr_37952c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp);
void u3x_kr_3817b8(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info, int team_mode);
void u3x_kr_37992c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info);
void u3x_kr_37ab00(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info);
void u3x_kr_37a4bc(uintptr_t base, void *s, uint8_t *S, uint8_t *knp);
}

namespace g45a {

// stat event ids, one per condition
constexpr uint32_t EV_STEEP_ABOVE = 0x427bfc52u;        // victim steeply above the killer
constexpr uint32_t EV_STEEP_BELOW = 0x8a14a6a4u;        // victim steeply below the killer
constexpr uint32_t EV_DEATHS_BEFORE_KILL = 0x5852e7edu; // deaths before this kill
constexpr uint32_t EV_LONG_RANGE = 0xa8932480u;         // long range

// script symbols
constexpr uint32_t SYM_LONG_RANGE = 0x42b7081bu;

// float patterns
constexpr uint32_t F_FIVE = 0x40a00000u, F_MINUS_FIVE = 0xc0a00000u;
constexpr uint32_t F_SIN60 = 0x3f5db3d7u, F_MINUS_SIN60 = 0xbf5db3d7u;
constexpr uint32_t F_SIXTEENTH = 0x3d800000u;     // 1/16

// image offsets
constexpr uintptr_t FN_SYMBOL = 0x11f2bf0;

// ---- kill history
U3X_FN static uint32_t record_count(const uint8_t *S) { return rd<uint32_t>(S, 0xe0); }
U3X_FN static const uint8_t *record(const uint8_t *S, uint32_t i) { return S + 0xe4 + 0x28 * static_cast<uintptr_t>(i); }
U3X_FN static uint32_t killer_of(const uint8_t *r) { return rd<uint16_t>(r, 2); }
U3X_FN static uint32_t victim_of(const uint8_t *r) { return rd<uint16_t>(r, 4); }
U3X_FN static bool enemy_kill(const uint8_t *r) { return rd<int8_t>(r, 6) != rd<int8_t>(r, 7); }
U3X_FN static bool uncounted(const uint8_t *r) { return rd<uint8_t>(r, 0x25) != 0; }

// ---- float
U3X_FN static bool f_nan(uint32_t a) { return (a & 0x7fffffffu) > 0x7f800000u; }
// a <= b (false when either is a NaN)
U3X_FN static bool f_le(uint32_t a, uint32_t b) { return !f_nan(a) && !f_nan(b) && !f_less(b, a); }

// one coordinate of a record's killer-to-victim difference, in units
U3X_FN static uint32_t record_delta(const uint8_t *r, uintptr_t coordinate) {
    const int32_t k = rd<int16_t>(r, 0xe + 2 * coordinate);
    const int32_t v = rd<int16_t>(r, 0x14 + 2 * coordinate);
    return f_mul(f_sub(f_from_int(k), f_from_int(v)), F_SIXTEENTH);
}
U3X_FN static uint32_t squared_distance(const uint8_t *r) {
    uint32_t sum = 0;
    for (uintptr_t c = 0; c < 3; ++c) {
        const uint32_t d = record_delta(r, c);
        sum = f_add(sum, f_mul(d, d));
    }
    return sum;
}

// ---- script symbols
// the data of a script symbol, or null (one game call)
U3X_FN static const uint8_t *symbol_data(uintptr_t base, uint32_t id) {
    const uint8_t *const *held = game_call<const uint8_t *const *, uint32_t>(base + FN_SYMBOL, id);
    return held ? *held : nullptr;
}

}  // namespace g45a

// steep kill
extern "C" U3X_FN void u3x_kr_379c18(uintptr_t base, void *s, uint8_t *knp, uint8_t *info) {
    using namespace g45a;
    const uint32_t dx = f_sub(rd<uint32_t>(info, 0x20), rd<uint32_t>(info, 0x10));
    const uint32_t dy = f_sub(rd<uint32_t>(info, 0x24), rd<uint32_t>(info, 0x14));
    const uint32_t dz = f_sub(rd<uint32_t>(info, 0x28), rd<uint32_t>(info, 0x18));
    if (!f_le(F_FIVE, dy) && !f_le(dy, F_MINUS_FIVE)) return;
    const uint32_t length = f_root(f_add(f_add(f_mul(dz, dz), f_mul(dx, dx)), f_mul(dy, dy)));
    const uint32_t share = f_div(dy, length);
    if (f_less(F_SIN60, share)) u3h_kr_stat(base, s, EV_STEEP_ABOVE, 1, knp);
    else if (f_less(share, F_MINUS_SIN60)) u3h_kr_stat(base, s, EV_STEEP_BELOW, 1, knp);
}

// deaths before this kill
extern "C" U3X_FN void u3x_kr_37952c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp) {
    using namespace g45a;
    const uint32_t me = u3x_net_player_id(knp) & 0xffffu;
    uint32_t count = 0;
    for (uint32_t i = 1; i < record_count(S); ++i) {
        const uint8_t *r = record(S, i);
        if (killer_of(r) == me) break;
        if (victim_of(r) == me) ++count;
    }
    u3h_kr_stat(base, s, EV_DEATHS_BEFORE_KILL, count, knp);
}

// long range
extern "C" U3X_FN void u3x_kr_37a4bc(uintptr_t base, void *s, uint8_t *S, uint8_t *knp) {
    using namespace g45a;
    const uint8_t *range = symbol_data(base, SYM_LONG_RANGE);
    if (!range) return;
    const uint32_t me = u3x_net_player_id(knp) & 0xffffu;
    const uint8_t *r0 = record(S, 0);
    if (killer_of(r0) != me || !enemy_kill(r0)) return;
    const uint32_t far2 = f_mul(rd<uint32_t>(range, 0), rd<uint32_t>(range, 0));
    if (!f_le(far2, squared_distance(r0))) return;
    uint32_t count = 1;
    for (uint32_t i = 1; i < record_count(S); ++i) {
        const uint8_t *r = record(S, i);
        if (!uncounted(r) && killer_of(r) == me && enemy_kill(r) && f_le(far2, squared_distance(r))) ++count;
    }
    u3h_kr_stat(base, s, EV_LONG_RANGE, count, knp);
}
