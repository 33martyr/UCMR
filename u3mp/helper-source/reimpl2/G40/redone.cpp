// g40-respawn: bringing a player of this machine back into a net match (fade while the spawn area streams in, the
// spawn itself, the out-of-bounds kill, removal of the dead body) plus three level-streaming questions.
// Appended to u3x_fixes.cpp after CONVENTIONS.h (no include of its own: that header has no guard).

extern "C" {
int u3h_mp_code_is(uintptr_t base, uint32_t off, const char *hex12);
uint32_t u3h_crc_sid(const char *p);
void *u3x_dc_type_object(uintptr_t base, uint32_t key);
uint8_t *u3x_netgame_cur(uintptr_t base, void *s);
int u3x_spawn_locator(uintptr_t base, void *s, uint8_t *p, void *loc, uint32_t spawner, uint32_t index);
int u3h_spawn_locator(uintptr_t base, void *s, uint8_t *p, void *loc, uint32_t spawner, uint32_t index);
void u3h_spawn_fade(uintptr_t base, void *s, uint8_t *p, int on);
void u3h_spawn_region_request(uintptr_t base, void *s, uint8_t *p, uint32_t spawner);
int u3h_spawn_levels_ready(uintptr_t base, void *s, uint32_t spawner);
int u3h_np_has_effect(void *s, uint8_t *p, uint32_t h);
int u3h_np_alive(void *s, uint8_t *p);
uint32_t u3h_respawn_delay(void *s, uint8_t *p);
int64_t u3h_f_ticks(uint32_t f, int64_t half);
uint8_t *u3h_screen_player(uintptr_t base, uint8_t *p);
int u3h_net_late_joining(uintptr_t base);
int u3h_net_coop_mode(uintptr_t base, void *s);
int32_t u3h_netgame_type(uintptr_t base, void *s);
int u3h_vis_oob_tick(uintptr_t base, void *s, uint8_t *p, uint8_t *pl, int32_t now, int test);
void u3h_camera_tick(uintptr_t base, void *s, uint8_t *p, int idx);
int u3x_late_join_fade(uintptr_t base, void *s, const uint8_t *p);
void u3x_replication(uintptr_t base, void *s, uint8_t *np, uint8_t *player);
}

namespace {

// image offsets
constexpr uintptr_t g40_kNetClock = 0x17b4ca4;
constexpr uintptr_t g40_kNetManager = 0x17cb060;
constexpr uintptr_t g40_kStreamer = 0x1afcf10;
constexpr uintptr_t g40_kStringIdFn = 0x1702720;
constexpr uintptr_t g40_kScreenHud = 0x1805fa0;     // + 0x270 per screen
constexpr uintptr_t g40_kScreenLifeId = 0x1bb9508;  // + 0x10 per screen
constexpr uint32_t g40_kMatchLevelFn = 0x72fb00;
constexpr uint32_t g40_kHudLivingFn = 0x11b7d60;

// helper words inside the state object
constexpr uint32_t g40_kSwitches = 0x20c0;
constexpr uint32_t g40_kHudCount = 0x2098;
constexpr uint32_t g40_kRA = 0x3d40;
constexpr uint32_t g40_kRB = 0x3d78;
constexpr uint32_t g40_kLW = 0x3dc0;
constexpr uint32_t g40_kFilterBack = 0xfce0;        // the spawner filter entry sits this far below the state object

// natives
constexpr int g40_kNatSymbol = 13, g40_kNatLevel = 42, g40_kNatSpawn = 53, g40_kNatKill = 57, g40_kNatSpawner = 58, g40_kNatPending = 59,
              g40_kNatArea = 60, g40_kNatLoadLevel = 61, g40_kNatTypeId = 62;

// tags and ids
constexpr uint32_t g40_kTagNeedsLevel = 0x38a0841f;
constexpr uint32_t g40_kTagDefault = 0x5bfae217;
constexpr uint32_t g40_kEffectLeaveAlone = 0xc054e78b;

U3X_RO const char g40_code_match_level[] = "554889e553504889fbbf7d06";
U3X_RO const char g40_code_hud_living[] = "0977088b473885c0744e488d";

// 264 bytes the streamer fills with the levels it still waits for
struct alignas(16) G40Pending {
    uint32_t count;
    uint32_t pad_word;
    const char *name[32];
};

// values of one u3x_respawn_tick call, taken at its start
struct G40Frame {
    uintptr_t base;
    void *s;
    uint8_t *p;
    int idx;
    int32_t now, died, answered, team, step, screen;
    uint32_t spawner, point, delay;
};

U3X_FN uint32_t &g40_word(void *s, uint32_t off) { return *reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(s) + off); }
U3X_FN uint32_t &g40_ra(void *s, uint32_t n) { return g40_word(s, g40_kRA + 4 * n); }
U3X_FN uint32_t &g40_rb(void *s, uint32_t n) { return g40_word(s, g40_kRB + 4 * n); }
U3X_FN uint32_t &g40_lw(void *s, uint32_t n) { return g40_word(s, g40_kLW + 4 * n); }

U3X_FN uintptr_t g40_native(void *s, int k) { return rd<uint64_t>(s, 768 + 8 * static_cast<uint32_t>(k)); }
U3X_FN void *g40_streamer(uintptr_t base) { return reinterpret_cast<void *>(base + g40_kStreamer); }

U3X_FN void g40_clear(uint64_t *q, uint32_t words) {
    for (uint32_t i = 0; i < words; ++i) q[i] = 0;
}

U3X_FN bool g40_has_text(const char *t) { return t != nullptr && t[0] != 0; }

// the game's string id of a text; 0 for no text (the id function never sees one)
U3X_FN uint32_t g40_text_id(uintptr_t base, const char *t) {
    if (!g40_has_text(t)) return 0;
    return game_call<uint32_t>(at<uintptr_t>(base + g40_kStringIdFn), static_cast<int32_t>(0), t, static_cast<int32_t>(1));
}

// the streamer's level object for a level name (null when unknown); the name must hold text
U3X_FN uint8_t *g40_level_of(uintptr_t base, void *s, const char *name) {
    return game_call<uint8_t *>(g40_native(s, g40_kNatLevel), g40_streamer(base), u3h_crc_sid(name));
}

U3X_FN bool g40_level_failed(uintptr_t base, void *s, const char *name) {
    if (!g40_has_text(name)) return false;
    const uint8_t *lv = g40_level_of(base, s, name);
    return lv != nullptr && rd<uint32_t>(lv, 0x30) == 0xc;
}

// id named by the value of a "needs level" tag
U3X_FN uint32_t g40_needed_level_id(uintptr_t base, const uint8_t *value) {
    if (!value) return 0;
    const uint16_t type = rd<uint16_t>(value, 0);
    const uint8_t *cell = rd<const uint8_t *>(value, 8);
    if (type == 0xd) return rd<uint32_t>(cell, 0);
    if (type == 5) return g40_text_id(base, rd<const char *>(cell, 0));
    return 0;
}

// the first tag entry with the default tag decides: a type-1 value leading to a non-zero word
U3X_FN bool g40_default_marked(const uint8_t *spawner) {
    const uint8_t *table = rd<const uint8_t *>(spawner, 0x68);
    if (!table) return false;
    const uint8_t *entries = rd<const uint8_t *>(table, 0);
    if (!entries) return false;
    const uint32_t count = rd<uint32_t>(table, 8);
    for (uint32_t e = 0; e < count; ++e) {
        const uint8_t *entry = entries + 16ull * e;
        if (rd<uint32_t>(entry, 0) != g40_kTagDefault) continue;
        const uint8_t *value = rd<const uint8_t *>(entry, 8);
        if (!value || rd<uint16_t>(value, 0) != 1) return false;
        const uint8_t *mark_word = rd<const uint8_t *>(value, 8);
        return mark_word != nullptr && rd<uint32_t>(mark_word, 0) != 0;
    }
    return false;
}

// ---- u3x_respawn_tick pieces

U3X_FN void g40_fade(const G40Frame &f, int on) { u3h_spawn_fade(f.base, f.s, f.p, on); }

U3X_FN void g40_hud_request(const G40Frame &f) {
    if (f.screen < 0 || f.screen > 1) return;
    if (g40_word(f.s, g40_kSwitches) & 1u) return;
    if (!u3h_np_alive(f.s, f.p)) return;
    if (!u3h_mp_code_is(f.base, g40_kHudLivingFn, g40_code_hud_living)) return;
    void *hud = reinterpret_cast<void *>(f.base + g40_kScreenHud + 0x270u * static_cast<uint32_t>(f.screen));
    game_call<void>(f.base + g40_kHudLivingFn, hud, static_cast<uint32_t>(0x100000));
    g40_word(f.s, g40_kHudCount) += 1;
}

U3X_FN uintptr_t g40_entry(const uint8_t *object, uint32_t at_off) {
    return rd<uint64_t>(rd<const uint8_t *>(object, 0), at_off);
}

// the character dies of having left the play area
U3X_FN void g40_kill(const G40Frame &f, uint8_t *ch, uint32_t rb0) {
    uint8_t *health = rd<uint8_t *>(ch, 0x598);
    if (!health) return;
    game_call<void>(g40_entry(health, 0x78), health);
    uint8_t *damage = game_call<uint8_t *>(g40_entry(health, 0x118), health);
    if (!damage) return;
    if (!(rb0 & 4u)) *reinterpret_cast<uint32_t *>(u3h_ext() + 0x2094) += 1;
    g40_rb(f.s, 10) += 1;
    *reinterpret_cast<uint64_t *>(damage + 0x14) = 0x0000000011a89844ull;
    game_call<void>(g40_entry(ch, 0x530), ch);
}

U3X_FN bool g40_delay_over(const G40Frame &f) {
    const uint32_t d = f.delay;
    if (d == 0 || (d >> 31) != 0 || ((d >> 23) & 0xffu) == 0xffu) return false;
    const int64_t since = static_cast<int32_t>(static_cast<uint32_t>(f.now) - static_cast<uint32_t>(f.died));
    return since > u3h_f_ticks(d, 1);
}

U3X_FN void g40_remove_body(const G40Frame &f) {
    const uint8_t *slot = rd<const uint8_t *>(f.p, 0x10);
    const uint32_t id = rd<uint32_t>(f.p, 0x18);
    if (!slot || !id) return;
    uint8_t *body = rd<uint8_t *>(slot, 0);
    if (!body || rd<uint32_t>(body, 0x7c) != id) return;
    game_call<void>(g40_native(f.s, g40_kNatKill), body);
    g40_ra(f.s, 5) += 1;
}

U3X_FN void g40_embodied(const G40Frame &f, uint8_t *ch) {
    g40_ra(f.s, 2 + f.idx) = 0x200u | static_cast<uint32_t>(f.step);

    const uintptr_t lifeAt = f.base + g40_kScreenLifeId + static_cast<uintptr_t>(static_cast<intptr_t>(f.screen) * 0x10);
    const uint32_t life = at<uint32_t>(lifeAt);
    if (g40_lw(f.s, 2 + f.idx) != life) {
        g40_lw(f.s, f.idx) = static_cast<uint32_t>(f.now);
        g40_lw(f.s, 2 + f.idx) = life;
    }
    const int32_t age = static_cast<int32_t>(static_cast<uint32_t>(f.now) - g40_lw(f.s, f.idx));

    const uint32_t rb0 = g40_rb(f.s, 0);
    int32_t *killAt = reinterpret_cast<int32_t *>(f.p + 0x848);
    if (!(rb0 & 4u)) {
        u3h_vis_oob_tick(f.base, f.s, f.p, ch, f.now, ((rb0 & 0x20u) && age > 6000) ? 1 : 0);
    } else if (age <= 4500) {
        *killAt = 0;
    } else if (*killAt <= 0) {
        *killAt = static_cast<int32_t>(static_cast<uint32_t>(f.now) + 1500u);
    }

    const int32_t due = *killAt;
    if (u3h_np_alive(f.s, f.p) && due > 0 && due <= f.now) {
        g40_kill(f, ch, rb0);
        *killAt = 0;
    }

    u3x_replication(f.base, f.s, f.p, u3h_screen_player(f.base, f.p));

    if (u3h_np_alive(f.s, f.p)) {
        g40_fade(f, 0);
        return;
    }
    if (g40_delay_over(f)) g40_remove_body(f);
}

U3X_FN void g40_spawn(const G40Frame &f) {
    g40_fade(f, 0);
    uint8_t *gate = static_cast<uint8_t *>(f.s) + g40_kRA;   // lowest byte of RA[0]
    f.p[0x420] = 0;
    *gate = 1;
    const uint8_t result = game_call<uint8_t>(g40_native(f.s, g40_kNatSpawn), f.p, f.spawner, static_cast<int32_t>(1));
    *gate = 0;
    *reinterpret_cast<int32_t *>(f.p + 0x39c) = f.died;
    *reinterpret_cast<int32_t *>(f.p + 0x3a0) = at<int32_t>(f.base + g40_kNetClock);
    *reinterpret_cast<int32_t *>(f.p + 0x3a8) = f.answered;
    f.p[0x420] = 0;
    *reinterpret_cast<int32_t *>(f.p + 0x7c0) = 0;
    g40_ra(f.s, 4) += 1;
    g40_rb(f.s, 9) += 1;
    g40_ra(f.s, 6) = result;
    g40_rb(f.s, 8) = result;
}

U3X_FN void g40_spawn_sequence(const G40Frame &f) {
    alignas(16) uint64_t loc[8];
    g40_clear(loc, 8);
    if (!u3h_spawn_locator(f.base, f.s, f.p, loc, f.spawner, f.point)) {
        g40_ra(f.s, 9) += 1;
        return;
    }
    int32_t *step = reinterpret_cast<int32_t *>(f.p + 0x7c0);
    if (f.step == 0) {
        *step = 1;
        g40_fade(f, 1);
        u3h_spawn_region_request(f.base, f.s, f.p, f.spawner);
    } else if (f.step == 1) {
        const bool skipLevels = f.p[0x5f9] == 0 && u3h_netgame_type(f.base, f.s) == 0xb;
        if (skipLevels || u3h_spawn_levels_ready(f.base, f.s, f.spawner)) *step = 2;
        g40_fade(f, 1);
    } else if (f.step == 2) {
        g40_spawn(f);
    }
}

U3X_FN void g40_bodiless(const G40Frame &f) {
    g40_ra(f.s, 2 + f.idx) = 0x100u | static_cast<uint32_t>(f.step);
    const bool hunter = u3h_net_coop_mode(f.base, f.s) && f.team == 1;
    const bool late = u3h_net_late_joining(f.base) != 0;
    const bool mayAsk = f.answered >= 1 || (!hunter && !(late && f.answered == 0));
    if (mayAsk && f.answered >= f.died && f.p[0x61] == 0) {
        g40_spawn_sequence(f);
    } else if (!hunter && f.answered == 0 && late) {
        g40_fade(f, u3x_late_join_fade(f.base, f.s, f.p));
    } else {
        g40_fade(f, 0);
    }
}

}  // namespace

// ---- 6.1: may the spawn at `spawner` go ahead (no level it depends on still streaming in)
extern "C" U3X_FN int u3x_spawn_levels_ready(uintptr_t base, void *s, uint32_t spawner) {
    G40Pending pend;
    pend.count = 0;
    pend.pad_word = 0;
    for (int i = 0; i < 32; ++i) pend.name[i] = nullptr;
    game_call<void>(g40_native(s, g40_kNatPending), g40_streamer(base), static_cast<void *>(&pend));

    const uint32_t reported = pend.count;
    const uint32_t slotsInUse = reported < 32u ? reported : 32u;
    const bool dropFailed = !(g40_word(s, g40_kSwitches) & 0x20u);

    // survivors move to the front in list order; the slots behind them keep their original pointers
    uint32_t survivorCount = 0;
    for (uint32_t i = 0; i < slotsInUse; ++i) {
        const char *name = pend.name[i];
        if (dropFailed && g40_level_failed(base, s, name)) continue;
        pend.name[survivorCount++] = name;
    }
    const uint32_t failed = slotsInUse - survivorCount;
    g40_rb(s, 6) = failed;
    g40_rb(s, 5) = reported;
    g40_ra(s, 8) = reported;

    const uint32_t waiting = reported - failed;
    if (waiting == 0) return 1;

    const uint8_t *sp = game_call<uint8_t *>(g40_native(s, g40_kNatSpawner), g40_streamer(base), spawner);
    if (!sp) return 0;
    const uint8_t *table = rd<const uint8_t *>(sp, 0x68);
    if (!table) return 0;
    const uint8_t *entries = rd<const uint8_t *>(table, 0);
    const uint32_t count = rd<uint32_t>(table, 8);
    if (!entries || count == 0) return 0;

    const uint32_t cands = waiting < 32u ? waiting : 32u;
    uint32_t candId[32];
    for (uint32_t c = 0; c < cands; ++c) candId[c] = g40_text_id(base, pend.name[c]);

    for (uint32_t e = 0; e < count; ++e) {
        const uint8_t *entry = entries + 16ull * e;
        if (rd<uint32_t>(entry, 0) != g40_kTagNeedsLevel) continue;
        const uint32_t need = g40_needed_level_id(base, rd<const uint8_t *>(entry, 8));
        for (uint32_t c = 0; c < cands; ++c)
            if (candId[c] == need) return 1;
    }
    return 0;
}

// ---- 6.2: ask the streamer for the area around spawn point 0 of `spawner`, then for the match's own level
extern "C" U3X_FN void u3x_spawn_region_request(uintptr_t base, void *s, uint8_t *p, uint32_t spawner) {
    alignas(16) uint64_t loc[8];
    g40_clear(loc, 8);
    if (!u3x_spawn_locator(base, s, p, loc, spawner, 0)) return;

    void *const streamer = g40_streamer(base);
    const uint8_t *game = u3x_netgame_cur(base, s);
    const uint32_t gameId = game ? rd<uint32_t>(game, 0) : 0;
    const uint64_t typeId = game_call<uint64_t>(g40_native(s, g40_kNatTypeId), u3x_dc_type_object(base, 0x6e51b48f),
                                                static_cast<uint32_t>(0x9f2aeafb), static_cast<uint32_t>(0xd3b86d60));
    const uint8_t streamByte = rd<uint8_t>(streamer, 0x8a10);

    alignas(16) uint64_t area[4];
    area[0] = reinterpret_cast<uint64_t>(&loc[0]);          // position = the locator's first 16 bytes, in place
    area[1] = typeId;
    area[2] = 0x2743c4b0ull | (static_cast<uint64_t>(gameId) << 32);
    area[3] = static_cast<uint64_t>(streamByte) << 8;
    game_call<void>(g40_native(s, g40_kNatArea), streamer, static_cast<void *>(area));
    g40_ra(s, 7) += 1;

    if (!game) return;
    const uint8_t *mapTable = game_call<const uint8_t *>(g40_native(s, g40_kNatSymbol), static_cast<uint32_t>(0x0dec97a4));
    if (!mapTable) return;
    const int32_t mapCount = rd<int32_t>(mapTable, 0);
    const uint8_t *mapEntries = rd<const uint8_t *>(mapTable, 8);
    if (!mapEntries || mapCount <= 0) return;
    const uint32_t mapId = rd<uint32_t>(game, 4);
    int32_t i = 0;
    while (i < mapCount && rd<uint32_t>(mapEntries + 0x98ull * static_cast<uint32_t>(i), 0) != mapId) ++i;
    if (i == mapCount) return;   // only the first entry with the map id counts
    const char *levelName = rd<const char *>(mapEntries + 0x98ull * static_cast<uint32_t>(i), 0x70);
    if (!g40_has_text(levelName)) return;
    const uint8_t *lv = g40_level_of(base, s, levelName);
    if (lv && rd<uint32_t>(lv, 0x30) == 8) return;
    game_call<void>(g40_native(s, g40_kNatLoadLevel), streamer, levelName);
}

// ---- 6.3: does the running level offer a default spawner this game may use
extern "C" U3X_FN int u3x_default_spawner_exists(uintptr_t base, void *s) {
    if (!u3h_mp_code_is(base, g40_kMatchLevelFn, g40_code_match_level)) return 1;
    void *const manager = reinterpret_cast<void *>(base + g40_kNetManager);
    const uint8_t *level = game_call<const uint8_t *>(base + g40_kMatchLevelFn, manager);
    if (!level) return 0;
    const uint8_t *list = rd<const uint8_t *>(level, 0x190);
    if (!list) return 0;
    const uintptr_t filter = reinterpret_cast<uintptr_t>(s) - g40_kFilterBack;
    if (rd<uint32_t>(reinterpret_cast<const void *>(filter), 0) != 0x68468b48u) return 1;

    uint8_t *const *spawners = rd<uint8_t *const *>(list, 8);
    const int32_t count = rd<int32_t>(list, 0x10);
    if (!spawners || count <= 0) return 0;
    const uint32_t limit = count > 4096 ? 4096u : static_cast<uint32_t>(count);
    for (uint32_t i = 0; i < limit; ++i) {
        uint8_t *sp = spawners[i];
        if (!sp || !g40_default_marked(sp)) continue;
        if (game_call<uint8_t>(filter, manager, sp)) return 1;
    }
    return 0;
}

// ---- 6.4: one frame of respawn handling for net player `p` (local player `idx`)
extern "C" U3X_FN void u3x_respawn_tick(uintptr_t base, void *s, uint8_t *p, int idx) {
    G40Frame f;
    f.base = base;
    f.s = s;
    f.p = p;
    f.idx = idx;
    f.now = at<int32_t>(base + g40_kNetClock);
    f.died = rd<int32_t>(p, 0x39c);
    f.answered = rd<int32_t>(p, 0x3a8);
    f.team = rd<int32_t>(p, 0x21c);
    f.step = rd<int32_t>(p, 0x7c0);
    f.spawner = rd<uint32_t>(p, 0x3b4);
    f.point = rd<uint32_t>(p, 0x424);
    f.screen = rd<int32_t>(p, 0x1e8);
    f.delay = u3h_respawn_delay(s, p);

    g40_hud_request(f);   // decided on the state before anything of this call happens
    if (p[0x60] || u3h_np_has_effect(s, p, g40_kEffectLeaveAlone)) return;

    g40_ra(s, 11) = static_cast<uint32_t>(f.now);
    g40_ra(s, 10) = f.delay;
    uint8_t *ch = u3h_screen_player(base, p);
    if (ch)
        g40_embodied(f, ch);
    else
        g40_bodiless(f);
    u3h_camera_tick(base, s, p, idx);
}
