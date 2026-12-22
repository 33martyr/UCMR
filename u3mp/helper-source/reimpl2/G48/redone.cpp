// g48-player-state: the multiplayer player state message (replication schedule, message build, fill) and the
// per-screen Spotter marks. Clean-room part for the helper's C++ file: it is appended after the tools of
// CONVENTIONS.h (f_*, rd, at, game_call, u3h_ext, U3X_FN), which are in scope here.

// ---- project functions this part uses (they stay in the helper)
extern "C" {
uint32_t u3x_float_call(uintptr_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint8_t *u3h_spot_flags(void);
uint8_t *u3h_netgame(uintptr_t base, void *s);
int32_t u3h_netgame_type(uintptr_t base, void *s);
uint32_t u3h_player_fill(uintptr_t base, void *s, uint8_t *msg, uint8_t *player);
void u3h_weapons_fill(uintptr_t base, uint8_t *msg, uint8_t *pl);
uint32_t u3h_np_code(uint8_t *np);
int32_t u3h_net_now(uintptr_t base);
uint32_t *u3h_repl_error(void);
uint32_t u3h_anim_pack_full(uintptr_t base, uint8_t *msg, uint8_t *bs, uint8_t *actor, uint8_t **tabs, int32_t p5,
                            int32_t p6);
void u3h_repl_loop(uintptr_t base, uint8_t *actor, uint8_t **tabs, uint8_t *msg, uint32_t bits);
uint32_t u3x_distance(const uint8_t *a, const uint8_t *b);
uint32_t u3x_weapon_item(uintptr_t base, uint32_t id);
uint32_t u3x_weapon_mode_119(uint32_t mode);
int u3x_has_eff(uint8_t *c, uint32_t sid);
uint8_t *u3x_char_np(uintptr_t base, uint8_t *c);

// this part's entry points (defined at the end)
void u3x_spotter(uintptr_t base, void *s, uint8_t *spotter);
void u3x_send_player_state(uintptr_t base, void *s, uint8_t *player, uint32_t mask);
void u3x_replication(uintptr_t base, void *s, uint8_t *np, uint8_t *player);
uint32_t u3x_player_fill(uintptr_t base, void *s, uint8_t *msg, uint8_t *pl);
void u3x_weapons_fill(uintptr_t base, uint8_t *msg, uint8_t *pl);
}

// The two 12-byte guard signatures of the Spotter check live earlier in the helper (read-only data).
namespace r2_G48 { namespace g48a {
extern const uint8_t value_fn_code[12];
extern const uint8_t booster_fn_code[12];
} }

namespace g48_ps {
namespace {

// ---- where things are in the game image (offsets from base)
constexpr uintptr_t NET_TABLE = 0x17cb060;          // net player table; first argument of the sender
constexpr uintptr_t SLOT_FIRST = NET_TABLE + 0x390;  // slot 0 record
constexpr uintptr_t SLOT_STRIDE = 0x9c0;
constexpr int SLOT_COUNT = 10;
constexpr uintptr_t OWN_RECORDS = 0x17cb3d0;  // pointer per screen
constexpr uintptr_t MP_BYTE = 0x17d5c61;
constexpr uintptr_t NET_CLOCK = 0x17b4ca4;
constexpr uintptr_t CLOCK_OBJECT = 0x17c3580;
constexpr uintptr_t SESSION_WORD = 0x1b28330;
constexpr uintptr_t MSG_CLASS = 0x16d5b90;
constexpr uintptr_t CAMERA_LIST_1 = 0x17b39f0;
constexpr uintptr_t CAMERA_LIST_2 = 0x17b3138;
constexpr uintptr_t PERK_TABLE = 0x17c3b78;
constexpr uintptr_t ALLOC_TAG = 0x13ac250;

constexpr uintptr_t FN_PERK_VALUE = 0x689d20;
constexpr uintptr_t FN_HAS_PERK = 0x793280;
constexpr uintptr_t FN_SCOPE_ENTER = 0xda1590;
constexpr uintptr_t FN_ALLOC = 0xd9e990;
constexpr uintptr_t FN_SCOPE_LEAVE = 0xda18b0;
constexpr uintptr_t FN_SEND = 0x7336e0;
constexpr uintptr_t FN_SEND_OBJECT = 0x6ae2a0;
constexpr uintptr_t FN_FIND_CAMERA = 0x4ef790;

// ---- perk and effect ids
constexpr uint32_t PERK_SPOTTER_RADIUS = 0x01ca807au;
constexpr uint32_t PERK_AIM_MARKING = 0x974e6226u;
constexpr uint32_t PERK_UNSPOTTABLE = 0x41479fa0u;
constexpr uint32_t CARRY_REPORTED_CLASS = 0x310f465eu;
constexpr int32_t GAME_TYPE_NO_TEAMS = 0xe;

// ---- float bit patterns
constexpr uint32_t F_TICK = 0x3b5a740eu;  // seconds per net clock tick (about 1/300)
constexpr uint32_t F_7 = 0x40e00000u;
constexpr uint32_t F_8 = 0x41000000u;
constexpr uint32_t F_15 = 0x41700000u;
constexpr uint32_t F_30 = 0x41f00000u;
constexpr uint32_t F_NAN_FILL = 0x7fccccccu;  // unset bound-frame word

// ---- diagnostic words ec[] (counters other code reads)
constexpr int EC_SWITCHES = 0;
constexpr uint32_t SW_ONE_SCREEN = 0x80u;
constexpr uint32_t SW_NO_REPLICATION = 0x100u;
constexpr int EC_SPOT_CALLS = 50;       // 51 + screen: marks set
constexpr int EC_REPL_TICKS = 60;
constexpr int EC_MSG_ALLOCATED = 61;
constexpr int EC_LAST_COUNT = 62;
constexpr int EC_MAX_COUNT = 63;
constexpr int EC_MSG_SENT = 64;
constexpr int EC_LAST_MASK = 65;
constexpr int EC_NO_BLEND = 69;
constexpr int EC_PACK_OVERFLOW = 71;
constexpr int EC_AIM_MARKED = 72;
constexpr int EC_MOUNT_SENT = 73;

[[gnu::always_inline]] inline uint32_t *ec() { return reinterpret_cast<uint32_t *>(u3h_ext() + 0x4450); }

template <typename T> [[gnu::always_inline]] inline void put(uint8_t *p, uintptr_t off, T v) { *reinterpret_cast<T *>(p + off) = v; }

// Call entry `entry` (byte offset) of the function table of game object `obj`, with `obj` first.
template <typename... A> [[gnu::always_inline]] inline uint64_t method(uint8_t *obj, uintptr_t entry, A... args) {
    const uintptr_t table = rd<uintptr_t>(obj, 0);
    return game_call<uint64_t>(*reinterpret_cast<const uintptr_t *>(table + entry), obj, args...);
}
[[gnu::always_inline]] inline uint8_t *method_ptr(uint8_t *obj, uintptr_t entry) { return reinterpret_cast<uint8_t *>(method(obj, entry)); }
[[gnu::always_inline]] inline bool method_flag(uint8_t *obj, uintptr_t entry) { return (method(obj, entry) & 0xffu) != 0; }

[[gnu::always_inline]] inline uint8_t *slot_record(uintptr_t base, int i) {
    return reinterpret_cast<uint8_t *>(base + SLOT_FIRST + SLOT_STRIDE * static_cast<uintptr_t>(i));
}
[[gnu::always_inline]] inline uint8_t *own_record(uintptr_t base, int32_t screen) {
    if (screen != 0 && screen != 1) return nullptr;
    return at<uint8_t *>(base + OWN_RECORDS + 8u * static_cast<uintptr_t>(screen));
}
[[gnu::always_inline]] inline bool multiplayer_on(uintptr_t base) { return at<uint8_t>(base + MP_BYTE) != 0; }
[[gnu::always_inline]] inline uint32_t ticks_to_seconds(int32_t ticks) { return f_mul(f_from_int(ticks), F_TICK); }
[[gnu::always_inline]] inline uint32_t code_or_zero(uint8_t *rec) { return rec ? u3h_np_code(rec) : 0u; }

// Word-wise clears and copies (kept as plain loops so no library call is emitted).
[[gnu::always_inline]] inline void clear_words(uint8_t *dst, uint32_t count) {
    for (uint32_t k = 0; k < count; ++k) put<uint32_t>(dst, 4u * k, 0u);
}
[[gnu::always_inline]] inline void copy_words(uint8_t *dst, const uint8_t *src, uint32_t count) {
    for (uint32_t k = 0; k < count; ++k) put<uint32_t>(dst, 4u * k, rd<uint32_t>(src, 4u * k));
}

// ---- weapons (5.1)

[[gnu::always_inline]] inline uint8_t *weapon_in_slot(uint8_t *wc, uint64_t n) { return reinterpret_cast<uint8_t *>(method(wc, 0x70, n)); }

[[gnu::always_inline]] inline uint32_t weapon_number(uintptr_t base, uint8_t *w) { return u3x_weapon_item(base, rd<uint32_t>(w, 0x6ec)); }

// One hand slot: weapon state, ammunition bytes A and B, weapon number. Empty slot: nothing written.
struct HandFields { uint16_t state, ammo_a, ammo_b, number; };
[[gnu::always_inline]] inline void fill_hand(uintptr_t base, uint8_t *msg, uint8_t *w, HandFields f) {
    if (!w) return;
    msg[f.state] = static_cast<uint8_t>(method(w, 0x438));
    msg[f.ammo_a] = rd<uint8_t>(w, 0x6f0);
    msg[f.ammo_b] = rd<uint8_t>(w, 0x6f2);
    put<uint32_t>(msg, f.number, weapon_number(base, w));
}

[[gnu::always_inline]] inline uint32_t cover_code(uint8_t *cover) {
    if (!method_flag(cover, 0x68)) return 0;
    return method_flag(cover, 0x70) ? 2u : 1u;
}

// Name id of the carried object, when one of the reported class is carried.
[[gnu::always_inline]] inline bool carried_name(uint8_t *carry, uint32_t &name) {
    uint8_t *const obj = reinterpret_cast<uint8_t *>(method(carry, 0x120, uint64_t{0}));
    if (!obj || rd<uint32_t>(obj, 0x30) != CARRY_REPORTED_CLASS) return false;
    uint8_t *const spawner = method_ptr(obj, 0xe8);
    name = spawner ? rd<uint32_t>(spawner, 0x28) : rd<uint32_t>(obj, 0x440);
    return true;
}

// Blend value of the animation controller chain; false when a link is missing.
[[gnu::always_inline]] inline bool blend_value(uint8_t *pl, uint32_t &value) {
    uint8_t *const ctl = rd<uint8_t *>(pl, 0x138);
    uint8_t *const a1 = ctl ? rd<uint8_t *>(ctl, 0x40) : nullptr;
    uint8_t *const a2 = a1 ? rd<uint8_t *>(a1, 0x10) : nullptr;
    if (!a2) return false;
    value = rd<uint32_t>(a2, 0x120);
    return true;
}

// ---- player fill helpers (5.2)

[[gnu::always_inline]] inline uint32_t state_flags(uintptr_t base, uint8_t *pl) {
    uint32_t flags = 0x1u;
    if (rd<uint8_t>(pl, 0x1338) != 0 || u3x_has_eff(pl, 0xd69dcc37u) == 1 || u3x_has_eff(pl, 0x3eaffc07u) == 1 ||
        u3x_has_eff(pl, 0x16b32adeu) == 1)
        flags |= 0x40u;
    const bool no_move_effect = u3x_has_eff(pl, 0x5ec9a3e7u) == 1 || u3x_has_eff(pl, 0xe9be68acu) == 1;
    if (!no_move_effect) {
        const int32_t move_mode = static_cast<int32_t>(method(rd<uint8_t *>(pl, 0x550), 0x80));
        if (move_mode == 1) flags |= 0x2u;
        if (move_mode == 2) flags |= 0x20u;
    }
    uint8_t *const state = rd<uint8_t *>(pl, 0x198);
    if (at<uint64_t>(base + SESSION_WORD) != 0 && state && rd<int32_t>(state, 0x50) == 3) {
        flags |= 0x4u;
        if (!method_flag(rd<uint8_t *>(pl, 0x598), 0xa8)) flags |= 0x8u;
    }
    return flags;
}

[[gnu::always_inline]] inline bool camera_for_screen(uintptr_t base, int32_t screen) {
    uint64_t list = base + CAMERA_LIST_1;
    if (game_call<uint64_t>(base + FN_FIND_CAMERA, screen, &list) != 0) return true;
    list = base + CAMERA_LIST_2;
    return game_call<uint64_t>(base + FN_FIND_CAMERA, screen, &list) != 0;
}

[[gnu::always_inline]] inline bool may_tag(uintptr_t base, void *s, uint8_t *pl, int32_t screen) {
    if (u3h_netgame_type(base, s) == GAME_TYPE_NO_TEAMS) return false;
    if (!camera_for_screen(base, screen)) return false;
    const uint8_t *const label = method_ptr(rd<uint8_t *>(pl, 0x520), 0x78);
    if (label && label[0] != 0) return true;
    const uint8_t *const me = u3x_char_np(base, pl);
    const uint32_t marking = u3x_float_call(base + FN_PERK_VALUE, base + PERK_TABLE, PERK_AIM_MARKING,
                                            reinterpret_cast<uintptr_t>(me), 0);
    return f_less(0x3f7fffffu, marking);
}

// The aim rule: mark the net player under the crosshair as aimed at by us for 3 seconds.
[[gnu::always_inline]] inline void mark_aim_target(uintptr_t base, uint8_t *msg, uint8_t *pl, uint8_t *own) {
    struct alignas(16) Query { uint64_t w[8]; } query;
    for (int k = 0; k < 8; ++k) query.w[k] = 0;
    uint8_t *const target = reinterpret_cast<uint8_t *>(method(rd<uint8_t *>(pl, 0x528), 0xc8, &query, uint32_t{0}));
    uint8_t *const rec = target ? u3x_char_np(base, target) : nullptr;
    if (!rec) return;
    ec()[EC_AIM_MARKED] += 1;
    put<uint32_t>(msg, 0x210, u3h_np_code(rec));
    put<uint32_t>(rec, 0x9ac, code_or_zero(own));
    const uint32_t now = static_cast<uint32_t>(rd<int32_t>(at<uint8_t *>(base + CLOCK_OBJECT), 0xc));
    put<int32_t>(rec, 0x9a8, static_cast<int32_t>(now + 900u));
}

// Zero the stream, run the animation packer, store the bit count, then the loop-back hook.
[[gnu::always_inline]] inline void pack_stream(uintptr_t base, uint8_t *msg, uint8_t *pl) {
    struct alignas(16) StreamBlock { uint8_t *data; uint32_t bit_pos, bit_cap; } block;
    block.data = msg + 0x18;
    block.bit_pos = 0;
    block.bit_cap = 2400;
    clear_words(msg + 0x18, 300 / 4);
    uint8_t **const tabs = rd<uint8_t **>(pl, 0x1c20);
    uint32_t *const overflow = u3h_repl_error();
    *overflow = 0;
    uint32_t bits = u3h_anim_pack_full(base, msg, reinterpret_cast<uint8_t *>(&block), pl, tabs, 1, 3);
    if (*overflow != 0) {
        ec()[EC_PACK_OVERFLOW] += 1;
        bits = 0;
    }
    put<uint32_t>(msg, 0x144, bits);
    u3h_repl_loop(base, pl, tabs, msg, bits);
}

// ---- message object (5.3)

[[gnu::always_inline]] inline void write_start_values(uintptr_t base, uint8_t *msg) {
    put<uint64_t>(msg, 0x0, base + MSG_CLASS);
    msg[0x8] = 0x10;
    msg[0x9] = 2;
    msg[0xa] = 1;  // one holder: us
    msg[0xb] = 1;
    msg[0xc] = 1;
    msg[0xd] = 0;
    put<uint32_t>(msg, 0x148, 0);
    put<uint32_t>(msg, 0x154, 0);
    put<uint32_t>(msg, 0x158, 0);
    put<uint32_t>(msg, 0x15c, 0);
    put<uint32_t>(msg, 0x170, F_NAN_FILL);
    put<uint32_t>(msg, 0x174, F_NAN_FILL);
    put<uint64_t>(msg, 0x178, 0);
    put<uint32_t>(msg, 0x180, 0);
    clear_words(msg + 0x190, 0x40 / 4);
    put<uint32_t>(msg, 0x1ac, F_ONE);
    put<uint32_t>(msg, 0x1cc, F_ONE);
    put<uint32_t>(msg, 0x1d0, 0);
    put<uint32_t>(msg, 0x1d4, 0);
    put<uint32_t>(msg, 0x1d8, 0);
    put<uint16_t>(msg, 0x1dc, 0);
    msg[0x1de] = 0;
    msg[0x1e0] = 0;
    clear_words(msg + 0x1e4, (0x204 - 0x1e4) / 4);  // +0x1e4 .. +0x203 all zero
    put<uint32_t>(msg, 0x204, 1);
    clear_words(msg + 0x208, 3);                    // carried name, cover code, aimed-at id
    clear_words(msg + 0x220, 16 / 4);
    put<uint16_t>(msg, 0x230, 0);       // ammunition bytes A
    put<uint16_t>(msg, 0x232, 0xffff);  // ammunition bytes B
    put<uint16_t>(msg, 0x234, 0);       // weapon states
}

[[gnu::always_inline]] inline uint32_t round_up_32(uint32_t raw) { return raw > 0xffffffe0u ? 0u : (raw + 31u) & ~31u; }

[[gnu::always_inline]] inline void release_message(uint8_t *msg) {
    const uint8_t holders = static_cast<uint8_t>(msg[0xa] - 1);
    msg[0xa] = holders;
    if (holders == 0) method(msg, 0x8);
}

// ---- replication schedule (5.4)

// Seconds until the next update for a player D metres away: 15 per second up to 15 m, 8 per second from 30 m,
// linear in between.
[[gnu::always_inline]] inline uint32_t send_interval(uint32_t dist) {
    uint32_t rate;
    if (!f_less(F_15, dist))
        rate = F_15;
    else if (!f_less(dist, F_30))
        rate = F_8;
    else
        rate = f_sub(F_15, f_div(f_mul(F_7, f_sub(dist, F_15)), F_15));
    return f_div(F_ONE, rate);
}

[[gnu::always_inline]] inline bool takes_part(uint8_t *q) {
    return rd<int32_t>(q, 0x1e8) != 1 && rd<uint8_t>(q, 0x5e4) == 0 && rd<uint8_t>(q, 0xe1) != 0;
}

// Distance of slot q to the sender, or of its first-screen partner on the same machine when that is nearer.
[[gnu::always_inline]] inline uint32_t replication_distance(uintptr_t base, uint8_t *q, uint8_t *np) {
    uint32_t dist = u3x_distance(q, np);
    const uint32_t pair_id = (rd<uint32_t>(q, 0x1e4) & 0xfffu) + (rd<int32_t>(q, 0x1e8) == 0 ? 0x1000u : 0u);
    if (pair_id == 0) return dist;
    for (int j = 0; j < SLOT_COUNT; ++j) {
        uint8_t *const other = slot_record(base, j);
        if (u3h_np_code(other) != pair_id) continue;
        const uint32_t d2 = u3x_distance(other, np);
        if (f_less(d2, dist)) dist = d2;
        break;
    }
    return dist;
}

// ---- spotting (5.5)

[[gnu::always_inline]] inline bool guard_matches(const uint8_t *code, const uint8_t *expected) {
    uint8_t diff = 0;
    for (int k = 0; k < 12; ++k) diff |= static_cast<uint8_t>(code[k] ^ expected[k]);
    return diff == 0;
}

[[gnu::always_inline]] inline bool has_unspottable(uintptr_t base, uint8_t *rec) {
    return (game_call<uint64_t>(base + FN_HAS_PERK, rec, PERK_UNSPOTTABLE, uint32_t{0}) & 0xffu) != 0;
}

[[gnu::always_inline]] inline bool within_radius(const uint8_t *a, const uint8_t *b, uint32_t radius_sq) {
    const uint32_t dx = f_sub(rd<uint32_t>(a, 0), rd<uint32_t>(b, 0));
    const uint32_t dy = f_sub(rd<uint32_t>(a, 4), rd<uint32_t>(b, 4));
    const uint32_t dz = f_sub(rd<uint32_t>(a, 8), rd<uint32_t>(b, 8));
    const uint32_t sq = f_add(f_add(f_mul(dx, dx), f_mul(dy, dy)), f_mul(dz, dz));
    return f_less(sq, radius_sq);  // NaN never inside; infinity is not below infinity
}

[[gnu::always_inline]] inline bool is_down(const uint8_t *rec) { return rd<int32_t>(rec, 0x39c) > rd<int32_t>(rec, 0x3a0); }

// ---- the bodies of the five entry points

[[gnu::always_inline]] inline void weapons_fill(uintptr_t base, uint8_t *msg, uint8_t *pl) {
    uint8_t *const wc = rd<uint8_t *>(pl, 0x520);
    fill_hand(base, msg, weapon_in_slot(wc, 0), HandFields{0x234, 0x231, 0x233, 0x1f0});
    fill_hand(base, msg, weapon_in_slot(wc, 1), HandFields{0x235, 0x230, 0x232, 0x1f4});
    uint8_t *const w2 = weapon_in_slot(wc, 2);
    if (w2 && static_cast<int32_t>(method(w2, 0x398)) > 0) put<uint32_t>(msg, 0x1f8, weapon_number(base, w2));
    uint8_t *const w5 = weapon_in_slot(wc, 5);
    if (w5) put<uint32_t>(msg, 0x1fc, weapon_number(base, w5));
    put<uint32_t>(msg, 0x200, u3x_weapon_mode_119(static_cast<uint32_t>(method(wc, 0x60))));
    put<uint32_t>(msg, 0x204, static_cast<uint32_t>(method(wc, 0x198)));
    uint32_t name;
    if (carried_name(rd<uint8_t *>(pl, 0x688), name)) put<uint32_t>(msg, 0x208, name);
    put<uint32_t>(msg, 0x20c, cover_code(rd<uint8_t *>(pl, 0x5f8)));
    uint32_t blend;
    if (!blend_value(pl, blend)) {
        blend = 0;
        ec()[EC_NO_BLEND] += 1;
    }
    put<uint32_t>(msg, 0x15c, blend);
}

[[gnu::always_inline]] inline uint32_t player_fill(uintptr_t base, void *s, uint8_t *msg, uint8_t *pl) {
    const int32_t screen = rd<int32_t>(pl, 0x1c68);
    uint8_t *const own = own_record(base, screen);

    put<uint32_t>(msg, 0x148, rd<uint32_t>(msg, 0x148) | state_flags(base, pl));

    put<uint32_t>(msg, 0x14c, code_or_zero(own));
    put<uint32_t>(msg, 0x150, rd<uint32_t>(pl, 0x3c0));
    put<uint32_t>(msg, 0x154, rd<uint32_t>(pl, 0x3a8));
    put<uint32_t>(msg, 0x158, static_cast<uint32_t>(method(rd<uint8_t *>(pl, 0x548), 0x98)));
    copy_words(msg + 0x160, pl + 0x3b0, 16 / 4);
    if (uint8_t *const pose = rd<uint8_t *>(pl, 0x538)) copy_words(msg + 0x170, pose + 0x140, 0x60 / 4);
    put<uint32_t>(msg, 0x1d0, rd<uint32_t>(pl, 0x39c));
    put<uint32_t>(msg, 0x1d4, own ? rd<uint32_t>(own, 0x398) : 0u);
    put<uint32_t>(msg, 0x1d8, own ? rd<uint32_t>(own, 0x5a4) : 0u);
    put<uint16_t>(msg, 0x1dc, static_cast<uint16_t>(method(rd<uint8_t *>(pl, 0x310), 0x70)));
    msg[0x1de] = own ? rd<uint8_t>(own, 0x430) : uint8_t{0};

    if (uint8_t *const lock = method_ptr(rd<uint8_t *>(pl, 0x668), 0x60)) {
        msg[0x1e0] = 1;
        put<uint32_t>(msg, 0x1e4, rd<uint32_t>(lock, 0x98));
        put<uint32_t>(msg, 0x1e8, rd<uint32_t>(lock, 0x9ac));
        put<uint32_t>(msg, 0x1ec, rd<uint32_t>(lock, 0x9b0));
    }
    if (may_tag(base, s, pl, screen)) mark_aim_target(base, msg, pl, own);

    u3h_weapons_fill(base, msg, pl);
    put<uint32_t>(msg, 0x14, ticks_to_seconds(u3h_net_now(base)));

    pack_stream(base, msg, pl);  // last: the hook sees the finished message
    return rd<uint32_t>(msg, 0x144);
}

[[gnu::always_inline]] inline void send_player_state(uintptr_t base, void *s, uint8_t *player, uint32_t mask) {
    if (!player) return;
    alignas(8) uint32_t scope_tag = 0x14;
    game_call<void>(base + FN_SCOPE_ENTER, &scope_tag, base + ALLOC_TAG, uint64_t{0}, base + ALLOC_TAG);
    alignas(8) uint32_t alloc_tag[2] = {0x14, 0};
    uint8_t *const msg = game_call<uint8_t *>(base + FN_ALLOC, uint64_t{0x240}, &alloc_tag[0], uint64_t{0x10});
    if (msg) {
        uint32_t *const e = ec();
        e[EC_MSG_ALLOCATED] += 1;
        write_start_values(base, msg);
        const uint32_t raw = u3h_player_fill(base, s, msg, player);
        uint32_t count = 0;
        if (raw != 0) {
            count = round_up_32(raw);
            put<uint32_t>(msg, 0x144, count);
        }
        e[EC_LAST_COUNT] = count;
        if (count > e[EC_MAX_COUNT]) e[EC_MAX_COUNT] = count;
        if (count != 0) {
            game_call<void>(base + FN_SEND, base + NET_TABLE, msg, mask);
            e[EC_MSG_SENT] += 1;
            e[EC_LAST_MASK] = mask;
        }
        release_message(msg);
    }
    game_call<void>(base + FN_SCOPE_LEAVE);
}

[[gnu::always_inline]] inline void replication(uintptr_t base, void *s, uint8_t *np, uint8_t *player) {
    if ((ec()[EC_SWITCHES] & SW_NO_REPLICATION) != 0 || !player || !rd<uint8_t *>(player, 0x138)) return;
    ec()[EC_REPL_TICKS] += 1;

    const uint32_t now = ticks_to_seconds(at<int32_t>(base + NET_CLOCK));
    const int32_t screen = rd<int32_t>(np, 0x1e8);
    uint32_t mask = 0;
    if ((screen == 0 || screen == 1) && multiplayer_on(base)) {
        for (int i = 0; i < SLOT_COUNT; ++i) {
            uint8_t *const q = slot_record(base, i);
            if (!takes_part(q)) continue;
            const uint32_t dist = replication_distance(base, q, np);
            const uintptr_t due_at = 0x5f0 + 4u * static_cast<uintptr_t>(screen);
            if (f_less(now, rd<uint32_t>(q, due_at))) continue;  // not due yet (NaN counts as due)
            mask |= 1u << i;
            put<uint32_t>(q, due_at, f_add(now, send_interval(dist)));
        }
    }
    if (mask == 0) return;

    u3x_send_player_state(base, s, player, mask);
    if (uint8_t *const mount = rd<uint8_t *>(player, 0x6c0)) {
        if (uint8_t *const ridden = method_ptr(mount, 0x58)) {
            game_call<void>(base + FN_SEND_OBJECT, ridden, mask);
            ec()[EC_MOUNT_SENT] += 1;
        }
    }
}

[[gnu::always_inline]] inline void spotter_marks(uintptr_t base, void *s, uint8_t *spotter) {
    uint32_t *const e = ec();
    e[EC_SPOT_CALLS] += 1;
    if (!guard_matches(reinterpret_cast<const uint8_t *>(base + FN_PERK_VALUE), r2_G48::g48a::value_fn_code) ||
        !guard_matches(reinterpret_cast<const uint8_t *>(base + FN_HAS_PERK), r2_G48::g48a::booster_fn_code))
        return;

    const uint32_t radius = u3x_float_call(base + FN_PERK_VALUE, base + PERK_TABLE, PERK_SPOTTER_RADIUS,
                                           reinterpret_cast<uintptr_t>(spotter), 0);
    if (!f_less(0u, radius)) return;  // zero, negative or NaN: no marks
    if (!multiplayer_on(base)) return;
    const uint32_t radius_sq = f_mul(radius, radius);

    // Screens in use, and whether each one may mark (with two screens, not while its own player is unspottable).
    const int screens = (e[EC_SWITCHES] & SW_ONE_SCREEN) != 0 ? 1 : 2;
    bool screen_marks[2] = {true, true};
    if (screens == 2) {
        for (int n = 0; n < 2; ++n) {
            uint8_t *const own = own_record(base, n);
            screen_marks[n] = !own || !has_unspottable(base, own);
        }
    }
    const uint8_t *const game = u3h_netgame(base, s);
    const bool teams = !(game && rd<int32_t>(game, 0xc) == GAME_TYPE_NO_TEAMS);
    const int32_t my_team = rd<int32_t>(spotter, 0x21c);
    uint8_t *const screen1_marks = u3h_spot_flags();

    for (int i = 0; i < SLOT_COUNT; ++i) {
        uint8_t *const t = slot_record(base, i);
        if (t == spotter || is_down(t) || (teams && rd<int32_t>(t, 0x21c) == my_team)) continue;
        if (!within_radius(t, spotter, radius_sq)) continue;
        for (int n = 0; n < screens; ++n) {
            uint8_t &mark = n == 0 ? t[0x9b1] : screen1_marks[i];
            if (!screen_marks[n] || mark != 0 || has_unspottable(base, t)) continue;
            mark = 1;
            e[EC_SPOT_CALLS + 1 + n] += 1;
        }
    }
}

}  // namespace
}  // namespace g48_ps

// ---- the five entry points (section 2)

extern "C" U3X_FN void u3x_weapons_fill(uintptr_t base, uint8_t *msg, uint8_t *pl) {
    g48_ps::weapons_fill(base, msg, pl);
}
extern "C" U3X_FN uint32_t u3x_player_fill(uintptr_t base, void *s, uint8_t *msg, uint8_t *pl) {
    return g48_ps::player_fill(base, s, msg, pl);
}
extern "C" U3X_FN void u3x_send_player_state(uintptr_t base, void *s, uint8_t *player, uint32_t mask) {
    g48_ps::send_player_state(base, s, player, mask);
}
extern "C" U3X_FN void u3x_replication(uintptr_t base, void *s, uint8_t *np, uint8_t *player) {
    g48_ps::replication(base, s, np, player);
}
extern "C" U3X_FN void u3x_spotter(uintptr_t base, void *s, uint8_t *spotter) {
    g48_ps::spotter_marks(base, s, spotter);
}
