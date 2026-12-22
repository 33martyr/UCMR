// ---- film-cameras: the film player's follow camera, death look and scope HUD ----
// Appended to u3x_fixes.cpp: the names of CONVENTIONS.h (f_add, f_less, rd, at, game_call, U3X_FN, ...) are in scope.
// Floats are 32-bit patterns throughout; no float arithmetic or comparison happens outside the pattern helpers.

extern "C" {
uint8_t *u3x_rp_h(const uint8_t *handle);
uint8_t *u3x_rp_trk(uintptr_t base, uint32_t index);
int u3x_rp_dead(const uint8_t *tracker);
void u3x_rp_send(uintptr_t base, uint32_t message, uint8_t *target);
void u3x_frame_identity(uint8_t *frame);
void u3x_frame_parent(uintptr_t base, uint8_t *frame);
void u3x_rp_hud_flag(uintptr_t base, uint32_t flag);
void u3x_rp_hud_fade(uintptr_t base, uint32_t a, uint32_t b, uint32_t c, uint32_t i, uint8_t by);
void u3x_rp_hud_weapon(uintptr_t base, const uint8_t *w);
int u3x_rp_isa(uintptr_t base, uint8_t *obj, uint32_t hash);
void u3x_rp_axis_x(const float *q, float *out);
void u3x_rp_axis_z(const float *q, float *out);
void u3x_rp_unit_or(const float *v, const float *fallback, float *out);
void u3x_rp_look_at(const float *dir, const float *up, float *out);
void u3x_rp_slerp(const float *q0, const float *q1, uint32_t t_bits, float *out);
void u3x_rp_frame_world(uintptr_t base, uint8_t *frame, float *out);
void u3x_rp_frame_local_pos(uint8_t *frame, const float *p);
void u3x_rp_frame_local_rot(uint8_t *frame, const float *q);
void u3x_rp_follow_cam(uintptr_t base, uint8_t *own, uint8_t *target, uint8_t *frame, uint32_t fov_bits, int ok);

void u3x_rp_cam_target(uintptr_t base, uint8_t *own);
void u3x_rp_follow_set(uintptr_t base, uint8_t *cam, const uint8_t *target);
void u3x_rp_death_look(uintptr_t base, uint8_t *frame, const uint8_t *tracker);
void u3x_rp_scope_hud(uintptr_t base, uint8_t *player, uint32_t fov_bits);
}

namespace film_cameras {

// image offsets
constexpr uintptr_t G_CAM_MODE = 0x17c5a10;      // int32, 0 = the followed player's own view
constexpr uintptr_t G_NAME = 0x17c5a14;          // char[0x20], followed player's name
constexpr uintptr_t G_INDEX = 0x17c5a34;         // int32, followed index
constexpr uintptr_t G_FOV_SLIDER = 0x17c5b54;    // float
constexpr uintptr_t G_DIST_SLIDER = 0x17c5b58;   // float
constexpr uintptr_t G_FOLLOW_FLAG = 0x17c5b5c;   // int32
constexpr uintptr_t G_CUR_TRACKER = 0x17cb3d0;   // pointer
constexpr uintptr_t G_CINEMA_GATE = 0x17b4a68;   // u64, only tested for zero
constexpr uintptr_t G_CLOCK7 = 0x17b4ca4;        // int32, 1/300 s ticks
constexpr uintptr_t G_LOCATOR = 0x16ea550;       // 8 floats: position, rotation
constexpr uintptr_t G_LOCATOR_DIR = 0x16ea7c0;   // 3 floats
constexpr uintptr_t FN_PLAYER_VIEW = 0x685b80;
constexpr uintptr_t FN_WEAPON_SCOPE = 0xd436b0;
constexpr uintptr_t VT_GET_WEAPON = 0x3d8;

constexpr uint32_t CINEMA_CLASS = 0xb1f56f8cu;
constexpr uint32_t MSG_ZOOMED = 0xd8a6f55au;
constexpr uint32_t KIND_A = 0x84713f65u;
constexpr uint32_t KIND_B = 0x63b89c77u;
constexpr uint32_t HUD_WEAPON = 8;
constexpr uint32_t HUD_SCOPE = 0x40;

// float patterns
constexpr uint32_t P_ZERO = 0x00000000u;
constexpr uint32_t P_MINUS_ONE = 0xbf800000u;
constexpr uint32_t P_QUARTER = 0x3e800000u;      // 0.25
constexpr uint32_t P_THREE = 0x40400000u;        // 3.0
constexpr uint32_t P_FIVE = 0x40a00000u;         // 5.0
constexpr uint32_t P_SIX = 0x40c00000u;          // 6.0
constexpr uint32_t P_TEN = 0x41200000u;          // 10.0
constexpr uint32_t P_75 = 0x42960000u;           // 75.0
constexpr uint32_t P_150 = 0x43160000u;          // 150.0
constexpr uint32_t P_K_SEND = 0x3e19999au;       // 0.15
constexpr uint32_t P_FLAT_MIN = 0x3c23d70au;     // 0.01
constexpr uint32_t P_TINY = 0x20000000u;         // 2^-63
constexpr uint32_t SIGN = 0x80000000u;

constexpr int32_t TURN_START = 900;              // ticks after the death: 3 s
constexpr int32_t TURN_SPAN = 150;               // ticks: 0.5 s

template <typename T> [[gnu::always_inline]] inline void put(void *p, uintptr_t off, T v) {
    *reinterpret_cast<T *>(static_cast<uint8_t *>(p) + off) = v;
}
[[gnu::always_inline]] inline const float *fl(const uint32_t *v) { return reinterpret_cast<const float *>(v); }
[[gnu::always_inline]] inline float *fl(uint32_t *v) { return reinterpret_cast<float *>(v); }
[[gnu::always_inline]] inline void lanes(uint32_t *v, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    v[0] = a; v[1] = b; v[2] = c; v[3] = d;
}

// slider rules (6.1)
[[gnu::always_inline]] inline uint32_t slider_fov(uintptr_t base) {
    return f_add(f_mul(at<uint32_t>(base + G_FOV_SLIDER), P_TEN), P_75);
}
[[gnu::always_inline]] inline uint32_t slider_reach(uintptr_t base) {   // distslider * 10 (Cinema distance)
    return f_mul(at<uint32_t>(base + G_DIST_SLIDER), P_TEN);
}
[[gnu::always_inline]] inline uint8_t follow_flag(uintptr_t base) {
    return at<int32_t>(base + G_FOLLOW_FLAG) != 0 ? 1 : 0;
}

// length of (x, 0, z)
[[gnu::always_inline]] inline uint32_t flat_length(uint32_t x, uint32_t z) {
    return f_root(f_add(f_mul(x, x), f_mul(z, z)));
}

// 0x60-byte frame copy, word by word (no library copy in this build)
[[gnu::always_inline]] inline void copy_frame(uint8_t *to, const uint8_t *from) {
    for (uintptr_t o = 0; o < 0x60; o += 8) put<uint64_t>(to, o, rd<uint64_t>(from, o));
}


extern "C" U3X_FN void u3x_rp_follow_set(uintptr_t base, uint8_t *cam, const uint8_t *target) {
    put<uint64_t>(cam, 0xb0, target ? rd<uint64_t>(target, 0x70) : 0);
    put<uint32_t>(cam, 0xb8, target ? rd<uint32_t>(target, 0x7c) : 0);
    put<uint32_t>(cam, 0x1a8, 0);
    put<uint32_t>(cam, 0x1d0, 0);

    const uint8_t *loc = &at<uint8_t>(base + G_LOCATOR);
    const uint8_t *dir = &at<uint8_t>(base + G_LOCATOR_DIR);
    for (uintptr_t i = 0; i < 12; i += 4) {
        put<uint32_t>(cam, 0x1ac + i, rd<uint32_t>(loc, i));
        put<uint32_t>(cam, 0x1b8 + i, rd<uint32_t>(dir, i) ^ SIGN);
    }
    for (uintptr_t i = 0; i < 32; i += 8) put<uint64_t>(cam, 0x1e0 + i, rd<uint64_t>(loc, i));

    put<uint8_t>(cam, 0xc8, static_cast<uint8_t>(rd<uint8_t>(cam, 0xc8) | 2));
    put<uint32_t>(cam, 0x210, P_SIX);
    put<uint32_t>(cam, 0x214, slider_fov(base));
    put<uint32_t>(cam, 0x1d4, f_mul(slider_reach(base), P_QUARTER));
    put<uint8_t>(cam, 0x224, follow_flag(base));

    // flat direction: the locator's sideways (x) axis laid flat, or "up x forward" when x points (nearly) straight up
    const float *q = reinterpret_cast<const float *>(loc + 0x10);
    alignas(16) uint32_t axis[4];
    u3x_rp_axis_x(q, fl(axis));
    uint32_t hx = axis[0], hz = axis[2];
    uint32_t len = flat_length(hx, hz);
    if (f_less(len, P_FLAT_MIN)) {
        u3x_rp_axis_z(q, fl(axis));
        hx = axis[2];
        hz = axis[0] ^ SIGN;
        len = flat_length(hx, hz);
    }
    if (f_less(P_TINY, len)) {
        hx = f_div(hx, len);
        hz = f_div(hz, len);
    }
    put<uint32_t>(cam, 0x1c4, hx);
    put<uint32_t>(cam, 0x1c8, P_ZERO);
    put<uint32_t>(cam, 0x1cc, hz);
}

extern "C" U3X_FN void u3x_rp_death_look(uintptr_t base, uint8_t *frame, const uint8_t *tracker) {
    alignas(16) uint32_t world[8];   // position, rotation
    u3x_rp_frame_world(base, frame, fl(world));

    alignas(16) uint32_t to_death[4];
    for (uintptr_t i = 0; i < 3; ++i) to_death[i] = f_sub(rd<uint32_t>(tracker, i * 4), world[i]);
    to_death[3] = P_ZERO;
    alignas(16) uint32_t forward[4];   // filled lane by lane: no constant table in .rodata
    lanes(forward, P_ZERO, P_ZERO, F_ONE, P_ZERO);
    alignas(16) uint32_t dir[4];
    u3x_rp_unit_or(fl(to_death), fl(forward), fl(dir));

    alignas(16) uint32_t up[4];
    lanes(up, P_ZERO, F_ONE, P_ZERO, P_ZERO);
    alignas(16) uint32_t look[4];
    u3x_rp_look_at(fl(dir), fl(up), fl(look));

    // turn factor: 0 until 3 s after the death, 1 from 3.5 s on, linear between (wrapping tick difference)
    const int32_t elapsed = static_cast<int32_t>(static_cast<uint32_t>(at<int32_t>(base + G_CLOCK7)) -
                                                 static_cast<uint32_t>(rd<int32_t>(tracker, 0x39c)));
    uint32_t t = P_ZERO;
    if (elapsed >= TURN_START + TURN_SPAN) t = F_ONE;
    else if (elapsed > TURN_START) t = f_div(f_from_int(elapsed - TURN_START), P_150);

    alignas(16) uint32_t turned[4];
    u3x_rp_slerp(fl(world + 4), fl(look), t, fl(turned));
    u3x_frame_parent(base, frame);
    u3x_rp_frame_local_rot(frame, fl(turned));
}

extern "C" U3X_FN void u3x_rp_scope_hud(uintptr_t base, uint8_t *player, uint32_t fov_bits) {
    using GetWeapon = uint8_t *(*)(uint8_t *);
    const uint8_t *vtable = rd<const uint8_t *>(player, 0);
    uint8_t *weapon = game_call<uint8_t *>(reinterpret_cast<uintptr_t>(rd<GetWeapon>(vtable, VT_GET_WEAPON)), player);
    if (!weapon) return;
    const uint8_t *scope = game_call<const uint8_t *>(base + FN_WEAPON_SCOPE, weapon);
    if (!scope) return;

    const uint32_t f = fov_bits;
    const uint32_t s = rd<uint32_t>(scope, 0x68);
    const uint32_t n = rd<uint32_t>(scope, 0x70);
    const uint32_t l = f_sub(s, P_FIVE);
    const bool f_above_s = f_less(s, f);

    bool zoomed = false;
    if (rd<uint32_t>(scope, 0x144) == KIND_A)
        zoomed = (!f_less(l, f) && f_less(P_MINUS_ONE, n)) || rd<uint32_t>(scope, 0x184) != 0;

    if (!zoomed) {
        if (f_above_s) return;
        u3x_rp_hud_weapon(base, weapon);
        u3x_rp_hud_flag(base, HUD_WEAPON);
        u3x_rp_hud_fade(base, F_ONE, P_ZERO, F_ONE, 1, 0);
        return;
    }

    // zoom fraction, clamped to [0, 1]; a NaN quotient falls to 0, +infinity to 1, -infinity to 0
    const uint32_t ratio = f_div(f_sub(f, n), f_sub(l, n));
    uint32_t z = P_ZERO;
    if (f_less(P_ZERO, ratio)) z = f_less(ratio, F_ONE) ? ratio : F_ONE;
    const uint32_t k = f_sub(F_ONE, z);

    if (f_less(P_K_SEND, k)) u3x_rp_send(base, MSG_ZOOMED, player);
    u3x_rp_hud_weapon(base, weapon);
    if (!f_above_s) {
        const uint32_t kind2 = rd<uint32_t>(scope, 0x148);
        u3x_rp_hud_flag(base, (kind2 == KIND_A || kind2 == KIND_B) ? HUD_SCOPE : HUD_WEAPON);
    }
    u3x_rp_hud_fade(base, k, P_ZERO, F_ONE, 1, 0);
}

extern "C" U3X_FN void u3x_rp_cam_target(uintptr_t base, uint8_t *own) {
    const uint32_t sel = rd<uint32_t>(own, 0x1b8) % 10u;

    if (!rd<uint8_t>(own, 0x1b0)) {   // nobody followed: reset, and feed a Cinema camera its slider values
        at<uint8_t *>(base + G_CUR_TRACKER) = nullptr;
        put<uint32_t>(own, 0x198, P_ZERO);
        at<char>(base + G_NAME) = 0;
        uint8_t *cam = u3x_rp_h(own + 0x1a0);
        if (cam && u3x_rp_isa(base, cam, CINEMA_CLASS)) {
            const uint8_t flags = rd<uint8_t>(cam, 0xc8);
            put<uint8_t>(cam, 0xc8, static_cast<uint8_t>(at<uint64_t>(base + G_CINEMA_GATE) == 0 ? (flags | 2) : (flags & ~2)));
            put<uint32_t>(cam, 0x214, slider_fov(base));
            put<uint8_t>(cam, 0x218, follow_flag(base));
            put<uint32_t>(cam, 0x1d4, slider_reach(base));
        }
        return;
    }

    uint8_t *tracker = u3x_rp_trk(base, sel);
    if (!tracker) return;
    char *name = &at<char>(base + G_NAME);
    for (uintptr_t i = 0; i < 0x20; ++i) {
        const char c = rd<char>(tracker, 0xe1 + i);
        name[i] = c;
        if (!c) break;
    }
    at<int32_t>(base + G_INDEX) = static_cast<int32_t>(sel);

    alignas(16) uint8_t frame[0x60];

    if (uint8_t *player = u3x_rp_h(tracker + 0x10)) {   // the player: its own view
        at<uint8_t *>(base + G_CUR_TRACKER) = tracker;
        u3x_frame_identity(frame);
        uint32_t fov = P_75;
        const bool ok = game_call<uint8_t>(base + FN_PLAYER_VIEW, player + 0x400, frame, &fov) != 0;
        if (ok) {
            put<uint32_t>(own, 0x198, P_ZERO);
            if (u3x_rp_dead(tracker)) u3x_rp_death_look(base, frame, tracker);
        } else {
            put<uint32_t>(own, 0x198, F_ONE);
            put<uint32_t>(own, 0x19c, F_ONE);
        }
        u3x_rp_follow_cam(base, own, player, frame, fov, ok ? 1 : 0);
        if (at<int32_t>(base + G_CAM_MODE) == 0) u3x_rp_scope_hud(base, player, fov);
        return;
    }

    if (uint8_t *body = u3x_rp_h(tracker + 0x20)) {   // only the body is left: look from 3 m behind it
        at<uint8_t *>(base + G_CUR_TRACKER) = tracker;
        copy_frame(frame, body + 0xb0);
        alignas(16) uint32_t world[8];
        alignas(16) uint32_t back[4];
        u3x_rp_frame_world(base, frame, fl(world));
        u3x_rp_axis_z(fl(world + 4), fl(back));
        alignas(16) uint32_t pos[4];
        for (int i = 0; i < 4; ++i) pos[i] = f_sub(world[i], f_mul(P_THREE, back[i]));
        u3x_frame_parent(base, frame);
        u3x_rp_frame_local_pos(frame, fl(pos));
        put<uint32_t>(own, 0x198, P_ZERO);
        if (u3x_rp_dead(tracker)) u3x_rp_death_look(base, frame, tracker);
        u3x_rp_follow_cam(base, own, body, frame, P_75, 1);
        return;
    }

    put<uint32_t>(own, 0x19c, F_ONE);   // neither player nor body
    at<uint8_t *>(base + G_CUR_TRACKER) = nullptr;
    put<uint32_t>(own, 0x198, F_ONE);
}

}  // namespace film_cameras
