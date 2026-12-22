// g42-death-cameras: what a dead local net player's screen shows (fixed locator cameras, follow cameras, black fade).
// Appended to u3x_fixes.cpp; uses the names of CONVENTIONS.h (U3X_FN, game_call, at, rd, u3h_ext, F_ONE).
// Everything internal stays in namespace deathcam; the four extern "C" entry points at the end only forward to it.
// Written from the group's behaviour spec only. No float arithmetic: every float-looking value is a copied bit pattern.

extern "C" {
int u3h_mp_code_is(uintptr_t base, uint32_t off, const char *hex12);
int u3h_net_coop_mode(uintptr_t base, void *s);
int u3h_net_late_joining(uintptr_t base);
int32_t u3h_netgame_type(uintptr_t base, void *s);
int u3h_np_alive(void *s, uint8_t *p);
void u3h_spawn_fade(uintptr_t base, void *s, uint8_t *p, int on);
int u3h_cam_fixed(uintptr_t base, void *s, uint8_t *p, int32_t idx);
uint32_t u3x_entity_sid(uintptr_t base, const uint8_t *e);
uint32_t u3x_entity_tag(const uint8_t *e, uint32_t tag, uint32_t fallback);
uint32_t u3x_xz_dist2(const uint32_t *a, const uint32_t *b);
int u3x_bf_handle_valid(uintptr_t base, const uint8_t *bf);
void u3x_follow_fx(uintptr_t base, void *s, uint8_t *p);
int u3x_coop_spectate(uintptr_t base, void *s, uint8_t *p, uint8_t *menu);
uint32_t u3x_pad_pressed(uintptr_t base, int32_t screen);
uint8_t *u3x_screen_menu(uintptr_t base, int32_t screen);
uint32_t u3x_menu_page(const uint8_t *m);
int u3x_menu_back(uintptr_t base, uint8_t *m, int silent);
void u3x_menu_close(uintptr_t base, uint8_t *m);
void u3x_frame_identity(uint8_t *frame);
int u3x_cam_fixed(uintptr_t base, void *s, uint8_t *p, int32_t idx);
void u3x_follow_aim(uintptr_t base, void *s, uint8_t *p, uint8_t *q);
void u3x_follow_update(uintptr_t base, void *s, uint8_t *p);
void u3x_camera_tick(uintptr_t base, void *s, uint8_t *p, int idx);
}

namespace {
namespace deathcam {

// ---- game image offsets
constexpr uintptr_t kAddCamera = 0x101b530;     // camera manager: add a camera
constexpr uintptr_t kEntityLocation = 0x10e6f30;
constexpr uintptr_t kAllPlayersIn = 0x746ab0;
constexpr uintptr_t kPickFollow = 0x7868a0;     // the game's next-player picker
constexpr uintptr_t kRebuildLocators = 0x73a4e0;
constexpr uintptr_t kMatchLevel = 0x72fb00;
constexpr uintptr_t kNetCharView = 0x685b80;
constexpr uintptr_t kMenu0 = 0x16e3188;
constexpr uintptr_t kNetClock = 0x17b4ca4;
constexpr uintptr_t kManager = 0x17cb060;
constexpr uintptr_t kMpOn = 0x17d5c61;
constexpr uintptr_t kDebugCam = 0x17d7b10;
constexpr uintptr_t kDeathCamType = 0x1ae95e0;
constexpr uintptr_t kStreamer = 0x1afcf10;
constexpr uintptr_t kScreenCams = 0x1d52b80;

// ---- record / object fields
constexpr uintptr_t NP_BODY = 0x010, NP_JOINED = 0x0e1, NP_SCREEN = 0x1e8, NP_TEAM = 0x21c, NP_FIXED_IDX = 0x378,
                    NP_FOLLOW_IDX = 0x37c, NP_TIMED = 0x380, NP_FOLLOWING = 0x381, NP_FIXED_TIME = 0x384,
                    NP_CAM = 0x388, NP_DIED = 0x39c, NP_SPAWNED = 0x3a0, NP_LEAVING = 0x5e4, NP_AI_SPAWNER = 0x600,
                    NP_SCREEN_START = 0x7a0;
constexpr uint32_t CLASS_NET_CHAR = 0xf2c86c22u, CLASS_PLAYER = 0xa5a63e9bu;
constexpr uint32_t CLASS_PAGE = 0xd3a938b7u, AI_CAMERA_TAG = 0x24f280a0u;
constexpr uint32_t FOV_DEFAULT = 0x42960000u;  // 75.0
constexpr int32_t FIVE_SECONDS = 1500;          // net clock ticks of 1/300 s

// ---- small accessors
template <typename T> [[gnu::always_inline]] inline void put(void *p, uintptr_t off, T v) {
    *reinterpret_cast<T *>(static_cast<uint8_t *>(p) + off) = v;
}
[[gnu::always_inline]] inline uint8_t *manager(uintptr_t base) { return reinterpret_cast<uint8_t *>(base + kManager); }
[[gnu::always_inline]] inline int32_t net_now(uintptr_t base) { return at<int32_t>(base + kNetClock); }
[[gnu::always_inline]] inline int32_t elapsed(int32_t a, int32_t b) {
    return static_cast<int32_t>(static_cast<uint32_t>(a) - static_cast<uint32_t>(b));
}
[[gnu::always_inline]] inline int32_t step(int32_t v, int32_t d) {   // v + d, wrapping in 32 bits
    return static_cast<int32_t>(static_cast<uint32_t>(v) + static_cast<uint32_t>(d));
}

// counters
[[gnu::always_inline]] inline uint32_t *sr(void *s) { return reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(s) + 0x3d78); }
[[gnu::always_inline]] inline uint32_t *xa() { return reinterpret_cast<uint32_t *>(u3h_ext() + 0x100); }
[[gnu::always_inline]] inline uint32_t *xf() { return reinterpret_cast<uint32_t *>(u3h_ext() + 0x20f0); }
[[gnu::always_inline]] inline uint32_t *xw() { return reinterpret_cast<uint32_t *>(u3h_ext() + 0x20a0); }
[[gnu::always_inline]] inline uint32_t ec0() { return *reinterpret_cast<uint32_t *>(u3h_ext() + 0x4450); }

// natives in the helper state's table
[[gnu::always_inline]] inline uintptr_t native(void *s, int n) { return rd<uint64_t>(s, 768 + 8 * n); }

// Code checks: the 12 bytes at the offset, as one u64 and one u32 (little-endian).
[[gnu::always_inline]] inline bool code_is(uintptr_t base, uintptr_t off, uint64_t lo, uint32_t hi) {
    const uint8_t *c = reinterpret_cast<const uint8_t *>(base + off);
    return rd<uint64_t>(c, 0) == lo && rd<uint32_t>(c, 8) == hi;
}
[[gnu::always_inline]] inline bool code_u(uintptr_t base, uintptr_t off) {   // 55 48 89 E5 41 57 41 56 41 55 41 54
    return code_is(base, off, 0x56415741e5894855ull, 0x54415541u);
}
[[gnu::always_inline]] inline bool code_l(uintptr_t base, uintptr_t off) {   // 55 48 89 E5 53 50 48 89 FB BF 7D 06
    return code_is(base, off, 0x89485053e5894855ull, 0x067dbffbu);
}

// Live object behind a 12-byte handle (u64 slot pointer, u32 id), or null.
U3X_FN uint8_t *live(const uint8_t *handle) {
    const uint64_t slot = rd<uint64_t>(handle, 0);
    const uint32_t id = rd<uint32_t>(handle, 8);
    if (!slot || !id) return nullptr;
    uint8_t *obj = *reinterpret_cast<uint8_t *const *>(slot);
    if (!obj || rd<uint32_t>(obj, 0x7c) != id) return nullptr;
    return obj;
}

// Camera manager of screen n.
[[gnu::always_inline]] inline uint8_t *screen_cams(uintptr_t base, int32_t n) {
    return live(reinterpret_cast<const uint8_t *>(base + kScreenCams + static_cast<intptr_t>(n) * 0x10));
}

// Record slot i of the manager; null when multiplayer is off.
[[gnu::always_inline]] inline uint8_t *net_player(uintptr_t base, int32_t i) {
    if (!at<uint8_t>(base + kMpOn)) return nullptr;
    return manager(base) + 0x390 + static_cast<intptr_t>(i) * 0x9c0;
}
[[gnu::always_inline]] inline bool present(const uint8_t *r) {
    return r && rd<uint8_t>(r, NP_JOINED) && !rd<uint8_t>(r, NP_LEAVING);
}

[[gnu::always_inline]] inline void copy_words(uint8_t *dst, const uint8_t *src, unsigned bytes) {
    for (unsigned o = 0; o < bytes; o += 8) put<uint64_t>(dst, o, rd<uint64_t>(src, o));
}
[[gnu::always_inline]] inline void clear_words(uint8_t *dst, unsigned bytes) {
    for (unsigned o = 0; o < bytes; o += 8) put<uint64_t>(dst, o, 0);
}

// End a camera through its own function table.
[[gnu::always_inline]] inline void end_camera(uint8_t *cam) {
    game_call<void>(rd<uint64_t>(rd<uint8_t *>(cam, 0), 0x158), cam);
}

// Black fade request on p's screen.
[[gnu::always_inline]] inline void fade(uintptr_t base, void *s, uint8_t *p) { u3h_spawn_fade(base, s, p, 1); }

// Rebuilds the locator list once, returns the entry with the smallest x/z distance to p (default 0).
U3X_FN int32_t winning_locator(uintptr_t base, uint8_t *p) {
    uint8_t *mgr = manager(base);
    game_call<void>(base + kRebuildLocators, mgr);
    const int32_t n = rd<int32_t>(mgr, 0x6a20);
    alignas(16) uint8_t where[0x20];
    int32_t best = 0;
    uint32_t best_d = 0x7f7fffffu;   // only distances strictly below the largest finite float can win
    for (int32_t k = 0; k < n; ++k) {
        uint8_t *e = rd<uint8_t *>(mgr, 0x6820 + 8 * static_cast<uintptr_t>(k));
        if (!e) continue;
        game_call<void>(base + kEntityLocation, where, e);
        const uint32_t d = u3x_xz_dist2(reinterpret_cast<const uint32_t *>(p), reinterpret_cast<const uint32_t *>(where));
        if (d < best_d) {   // non-negative float bits order like unsigned ints; NaN/inf/negative never pass
            best_d = d;
            best = k;
        }
    }
    return best;
}

// 6.4.4: switch p to the fixed camera nearest to it, when someone is left to watch.
U3X_FN void closest_locator_camera(uintptr_t base, void *s, uint8_t *p, bool coop) {
    int present_count = 0;
    bool living = false;
    for (int32_t i = 0; i < 10; ++i) {
        const uint8_t *r = net_player(base, i);
        if (!present(r)) continue;
        ++present_count;
        if (rd<int32_t>(r, NP_DIED) <= rd<int32_t>(r, NP_SPAWNED) && !(coop && rd<int32_t>(r, NP_TEAM) == 1)) living = true;
    }
    if (!living && present_count != 1) return;
    if (!code_u(base, kRebuildLocators) || !code_u(base, kEntityLocation)) return;
    const int32_t w = winning_locator(base, p);
    if (!u3h_cam_fixed(base, s, p, w)) return;
    put<uint8_t>(p, NP_FOLLOWING, 0);
    put<uint8_t>(p, NP_TIMED, 0);
    put<int32_t>(p, NP_FOLLOW_IDX, -1);
    if (uint8_t *body = live(p + NP_BODY)) game_call<void>(native(s, 57), body);
}

// 6.4.5 pad moves.
U3X_FN void locator_move(uintptr_t base, void *s, uint8_t *p, int32_t d) {
    put<uint8_t>(p, NP_TIMED, 0);
    put<uint8_t>(p, NP_FOLLOWING, 0);
    u3h_cam_fixed(base, s, p, step(rd<int32_t>(p, NP_FIXED_IDX), d));
    ++xa()[14];
}
U3X_FN void target_move(uintptr_t base, uint8_t *p, int32_t d) {
    put<uint8_t>(p, NP_TIMED, 0);
    if (game_call<uint8_t>(base + kPickFollow, p, d, static_cast<int32_t>(0))) put<uint8_t>(p, NP_FOLLOWING, 1);
    ++xa()[15];
}


// 6.1: spawn a fixed camera for p's screen at locator idx (or at the hunter's AI spawner). 1 = a camera was made.
[[gnu::always_inline]] inline int cam_fixed_body(uintptr_t base, void *s, uint8_t *p, int32_t idx) {
    if (!code_u(base, kAddCamera) || !code_u(base, kRebuildLocators) || !code_l(base, kMatchLevel)) return 0;
    uint8_t *mgr = manager(base);
    game_call<void>(base + kRebuildLocators, mgr);

    const int32_t n = rd<int32_t>(mgr, 0x6a20);
    int32_t index = idx;
    uint8_t *locator = nullptr;
    if (n > 0) {
        if (index < 0) index = step(index, n);
        const int32_t r = index % n;
        if (r < 0) return 0;
        locator = rd<uint8_t *>(mgr, 0x6820 + 8 * static_cast<uintptr_t>(r));
    }
    const bool hunter = u3h_net_coop_mode(base, s) && rd<int32_t>(p, NP_TEAM) == 1;
    const uint32_t ai = hunter ? rd<uint32_t>(p, NP_AI_SPAWNER) : 0;
    if (!locator && !ai) return 0;

    if (uint8_t *old = live(p + NP_CAM)) end_camera(old);   // every call past the refusals
    uint8_t *cams = screen_cams(base, rd<int32_t>(p, NP_SCREEN));
    const bool screen_start = rd<uint8_t>(p, NP_SCREEN_START) && cams;

    // anchor entity and the name id the block carries
    uint8_t *anchor = locator;
    uint32_t name = 0;
    bool name_from_level = true;
    if (ai) {
        const uintptr_t find = native(s, 58);
        const uint64_t streamer = base + kStreamer;
        if (uint8_t *spawner = game_call<uint8_t *>(find, streamer, static_cast<uint64_t>(ai))) {
            ++xa()[11];
            const uint32_t tagged = u3x_entity_tag(spawner, AI_CAMERA_TAG, ai);
            uint8_t *target = game_call<uint8_t *>(find, streamer, static_cast<uint64_t>(tagged));
            anchor = target ? target : spawner;
            name = target ? tagged : ai;
            name_from_level = false;
        }
    }
    if (name_from_level && anchor) name = u3x_entity_sid(base, anchor);
    if (!cams) return 0;

    alignas(16) uint8_t block[0x60];
    clear_words(block, 0x60);
    if (screen_start) {
        copy_words(block + 0x20, cams + 0x4c0, 0x20);
    } else {
        if (!anchor) return 0;
        game_call<void>(base + kEntityLocation, block + 0x20, anchor);
    }
    put<uint32_t>(block, 0x00, 0x50000064u);
    put<uint32_t>(block, 0x04, name);
    put<uint32_t>(block, 0x0c, 0x42aa0000u);   // 85.0
    put<uint32_t>(block, 0x10, 0xbf800000u);   // -1.0
    put<uint32_t>(block, 0x14, 0xbf800000u);
    put<uint16_t>(block, 0x50, 0x0101);

    uint64_t type_ref = base + kDeathCamType;
    uint64_t flags = 0x0000000200000000ull;
    uint8_t *cam = game_call<uint8_t *>(base + kAddCamera, cams, &type_ref, &flags, static_cast<uint8_t *>(block));

    put<int32_t>(p, NP_FIXED_IDX, index);
    put<int32_t>(p, NP_FIXED_TIME, net_now(base));
    put<uint64_t>(p, NP_CAM, cam ? rd<uint64_t>(cam, 0x70) : 0);
    put<uint32_t>(p, NP_CAM + 8, cam ? rd<uint32_t>(cam, 0x7c) : 0);
    ++sr(s)[11];
    return cam ? 1 : 0;
}

// 6.2: aim p's follow camera along q's view.
[[gnu::always_inline]] inline void follow_aim_body(uintptr_t base, uint8_t *p, uint8_t *q) {
    alignas(16) uint8_t frame[0x60];
    clear_words(frame, 0x60);
    put<uint32_t>(frame, 0x00, 0x7fccccccu);
    put<uint32_t>(frame, 0x04, 0x7fccccccu);
    put<uint32_t>(frame, 0x3c, F_ONE);
    put<uint32_t>(frame, 0x5c, F_ONE);
    uint32_t fov = FOV_DEFAULT;

    uint8_t *ch = live(q + NP_BODY);
    if (!ch) { ++xf()[4]; return; }
    const uint32_t cls = rd<uint32_t>(ch, 0x30);
    if (cls == CLASS_PLAYER) {
        const uint8_t *cams = screen_cams(base, rd<int32_t>(q, NP_SCREEN));
        if (!cams) { ++xf()[4]; return; }
        copy_words(frame + 0x40, cams + 0x4c0, 0x20);
        ++xf()[3];
    } else if (cls == CLASS_NET_CHAR) {
        if (!code_u(base, kNetCharView) ||
            !game_call<uint8_t>(base + kNetCharView, ch + 0x400, static_cast<uint8_t *>(frame), &fov)) {
            ++xf()[4];
            return;
        }
        ++xf()[2];
    } else {
        ++xf()[8];
    }

    if (at<uint8_t>(base + kDebugCam)) { ++xf()[5]; return; }
    uint8_t *cam = live(p + NP_CAM);
    if (!cam) return;
    if (rd<uint64_t>(cam, 0xf0) != base + kDeathCamType) { ++xf()[6]; return; }

    if (rd<uint64_t>(frame, 0x08) && !u3x_bf_handle_valid(base, frame)) {   // stale body handle: drop it
        put<uint64_t>(frame, 0x08, 0);
        put<uint32_t>(frame, 0x10, 0);
    }
    copy_words(cam + 0x238, frame + 0x08, 0x58);
    put<uint32_t>(cam, 0x294, fov);
    xf()[7] = fov;
}

// 6.3: keep following the current target, or let the game pick another, or fall back to a fixed camera.
[[gnu::always_inline]] inline void follow_update_body(uintptr_t base, void *s, uint8_t *p) {
    if (!rd<uint8_t>(p, NP_FOLLOWING) || !live(p + NP_CAM) || !code_u(base, kPickFollow)) return;
    u3x_follow_fx(base, s, p);

    const int32_t who = rd<int32_t>(p, NP_FOLLOW_IDX);
    uint8_t *q = (who >= 0 && who <= 9) ? net_player(base, who) : nullptr;
    bool keep = false;
    if (present(q) && u3h_np_alive(s, q)) {
        const int32_t team = rd<int32_t>(p, NP_TEAM);
        keep = u3h_netgame_type(base, s) == 10 || rd<uint8_t>(manager(base), 0x34e) ||
               (u3h_net_coop_mode(base, s) && team == 1) || rd<int32_t>(q, NP_TEAM) == team;
    }
    if (keep) {
        u3x_follow_aim(base, s, p, q);
        return;
    }
    if (!game_call<uint8_t>(base + kPickFollow, p, static_cast<int32_t>(1), static_cast<int32_t>(0))) {
        put<uint8_t>(p, NP_TIMED, 0);
        put<uint8_t>(p, NP_FOLLOWING, 0);
        u3h_cam_fixed(base, s, p, rd<int32_t>(p, NP_FIXED_IDX));
    }
    ++xa()[16];
}

// 6.4: per frame, for each local player: fade, then (while dead) pick and steer the death camera.
[[gnu::always_inline]] inline void camera_tick_body(uintptr_t base, void *s, uint8_t *p) {
    uint8_t *mgr = manager(base);
    const int32_t now = net_now(base);
    const int32_t died = rd<int32_t>(p, NP_DIED);
    const int32_t screen = rd<int32_t>(p, NP_SCREEN);
    uint8_t *menu = u3x_screen_menu(base, screen);
    const bool coop = u3h_net_coop_mode(base, s) != 0;
    const bool hunter = coop && rd<int32_t>(p, NP_TEAM) == 1;
    const bool elim_exception = u3h_netgame_type(base, s) == 10 && !(ec0() & 2);
    const bool late_cover = u3h_net_late_joining(base) && !hunter && !elim_exception;

    // 6.4.1 fade requests
    if (late_cover) fade(base, s, p);
    if (code_u(base, kAllPlayersIn) &&
        (!rd<uint8_t>(mgr, 0x31e) || !game_call<uint8_t>(base + kAllPlayersIn, mgr))) {
        fade(base, s, p);
        ++*xw();
    }
    if (rd<uint8_t>(mgr, 0x6a7c)) fade(base, s, p);

    // 6.4.2 how far this frame goes
    if (u3h_np_alive(s, p) || late_cover || rd<uint8_t>(mgr, 0x6a24)) {
        if (u3x_menu_page(menu) == CLASS_PAGE) {
            u3x_menu_back(base, menu, 0);
            u3x_menu_close(base, menu);
        }
        return;
    }
    if (hunter && (died == 0 || elapsed(now, died) > FIVE_SECONDS) && u3x_coop_spectate(base, s, p, menu)) return;
    if (!code_u(base, kPickFollow) || !screen_cams(base, screen)) return;

    // 6.4.3 camera selection
    if (!rd<uint8_t>(p, NP_FOLLOWING)) {
        const bool body_lost = elapsed(now, died) > FIVE_SECONDS || !live(p + NP_BODY);
        if (body_lost) {
            if (game_call<uint8_t>(base + kPickFollow, p, static_cast<int32_t>(1), static_cast<int32_t>(1))) {
                put<uint8_t>(p, NP_TIMED, 0);
                ++sr(s)[12];
            }
        }
        if (!rd<uint8_t>(p, NP_FOLLOWING) && !live(p + NP_CAM)) {
            if (body_lost) closest_locator_camera(base, s, p, coop);
            return;
        }
    }

    // 6.4.5 stepping
    const bool following = rd<uint8_t>(p, NP_FOLLOWING) != 0;
    if (rd<uint8_t>(p, NP_TIMED) && elapsed(now, rd<int32_t>(p, NP_FIXED_TIME)) > FIVE_SECONDS) {
        u3h_cam_fixed(base, s, p, step(rd<int32_t>(p, NP_FIXED_IDX), 1));
    } else {
        const uint8_t *menu0 = at<const uint8_t *>(base + kMenu0);
        if (menu0 && rd<uint32_t>(menu0, 8) == 0) {
            const uint32_t keys = u3x_pad_pressed(base, screen);
            const bool left = keys & 0x80, right = keys & 0x20;
            if (following) {
                if (left) target_move(base, p, 1);
                else if (right) target_move(base, p, -1);
            } else {
                if (right) locator_move(base, s, p, 1);
                else if (left) locator_move(base, s, p, -1);
            }
        }
    }

    // 6.4.6
    u3x_follow_update(base, s, p);
}

}  // namespace deathcam
}  // namespace

// The four entry points (called from the C part and the test rig by these names).
extern "C" U3X_FN int u3x_cam_fixed(uintptr_t base, void *s, uint8_t *p, int32_t idx) {
    return deathcam::cam_fixed_body(base, s, p, idx);
}
extern "C" U3X_FN void u3x_follow_aim(uintptr_t base, void *, uint8_t *p, uint8_t *q) {
    deathcam::follow_aim_body(base, p, q);
}
extern "C" U3X_FN void u3x_follow_update(uintptr_t base, void *s, uint8_t *p) {
    deathcam::follow_update_body(base, s, p);
}
extern "C" U3X_FN void u3x_camera_tick(uintptr_t base, void *s, uint8_t *p, int) {
    deathcam::camera_tick_body(base, s, p);
}
