// g45-medals: nine medal checks over the score manager's kill history (clean-room,
// written from spec/G45_medal_conditions.md only). Appended to u3x_fixes.cpp: the CONVENTIONS.h tools
// (rd, at, game_call, f_*, U3X_FN) are in scope there.

extern "C" {
void u3h_kr_stat(uintptr_t base, void *s, uint32_t id, uint32_t amount, uint8_t *np);
uint8_t *u3h_kr_prec(uint8_t *S, uint8_t *np);
uint32_t u3x_net_player_id(const uint8_t *np);
int u3x_net_player_in_game(const uint8_t *np);
uint32_t u3x_weapon_for_stat(const uint32_t *fixed, const uint32_t *extra, uint32_t number);
uint32_t u3x_weapon_stat_number(const uint32_t *fixed, const uint32_t *extra, uint32_t weapon);
int u3x_kr_weapon_group(uintptr_t base, uint32_t weapon);
int u3x_kr_3590b0(uintptr_t base, uint8_t *np);
int32_t u3h_kr_mode_type(uintptr_t base);
int u3x_kr_friendly(uintptr_t base, const uint8_t *a, const uint8_t *b);
int u3x_med_np_index(uintptr_t base, uint32_t id);
}

namespace {
namespace g45m {

// ---- image locations (offsets from the image base)
constexpr uintptr_t kSymbolLookup = 0x11f2bf0;          // (u32 symbol id) -> pointer to the symbol's data pointer
constexpr uintptr_t kFirstSlot = 0x17cb060 + 0x390;      // net player of slot 0
constexpr uintptr_t kSlotStride = 0x9c0;
constexpr uintptr_t kSlotsFlag = 0x17d5c61;              // u8; 0 = the slots hold no players
constexpr uintptr_t kWeaponsF = 0x13a6170;               // u32 table F
constexpr uintptr_t kWeaponsG = 0x13a66d0;               // u32 table G
constexpr uintptr_t kWeaponQ5b = 0xc478bb;               // unaligned u32
constexpr int kSlots = 10;
constexpr int32_t kNoTeamsMode = 0xe;

// ---- symbols
constexpr uint32_t kSymExtraWeapons = 0x9e354807u;
constexpr uint32_t kSymPlainWindow = 0x47efb8e4u;
constexpr uint32_t kSymSpecialWindow = 0xee602459u;
constexpr uint32_t kSymDownedNeeded = 0xa84641ccu;
constexpr uint32_t kSymStreakNeeded = 0xdd9356ecu;

// ---- stat events
constexpr uint32_t kEvExplosiveMulti = 0x5bc68f9cu;
constexpr uint32_t kEvExplosiveG17Team = 0x2de62476u;
constexpr uint32_t kEvExplosiveF5Team = 0x55917637u;
constexpr uint32_t kEvCloseStreak = 0xd2b04848u;
constexpr uint32_t kEvF13Kills = 0x7fdbcbbfu;
constexpr uint32_t kEvPlainChain = 0xf2c76c63u;
constexpr uint32_t kEvSpecialChain = 0x4bae48b4u;
constexpr uint32_t kEvLeastKilled = 0x610ae399u;
constexpr uint32_t kEvTradeKill = 0x9d715fdau;
constexpr uint32_t kEvAllDown = 0x4a9da8a5u;
constexpr uint32_t kEvStreakEnded = 0xf69e35a3u;
constexpr uint32_t kEvRevenge = 0x6623a3f4u;

constexpr uint32_t kTicksToSeconds = 0x3b5a740eu;       // float, about 1/300
constexpr int32_t kExplosiveSpread = 299;               // ticks either side of the message time

// ---- kill history
struct History {
    const uint8_t *S;
    uint32_t n;
    [[gnu::always_inline]] const uint8_t *at(uint32_t i) const { return S + 0xe4 + 0x28 * static_cast<uintptr_t>(i); }
};
[[gnu::always_inline]] inline History history(const uint8_t *S) { return History{S, rd<uint32_t>(S, 0xe0)}; }

[[gnu::always_inline]] inline uint8_t kind(const uint8_t *e) { return e[0]; }
[[gnu::always_inline]] inline uint32_t killer(const uint8_t *e) { return rd<uint16_t>(e, 2); }
[[gnu::always_inline]] inline uint32_t victim(const uint8_t *e) { return rd<uint16_t>(e, 4); }
[[gnu::always_inline]] inline int8_t killer_side(const uint8_t *e) { return static_cast<int8_t>(e[6]); }
[[gnu::always_inline]] inline int8_t victim_side(const uint8_t *e) { return static_cast<int8_t>(e[7]); }
[[gnu::always_inline]] inline uint16_t sides(const uint8_t *e) { return rd<uint16_t>(e, 6); }
[[gnu::always_inline]] inline int32_t clock(const uint8_t *e) { return rd<int32_t>(e, 8); }
[[gnu::always_inline]] inline uint32_t weapon_number(const uint8_t *e) { return e[0xc]; }
[[gnu::always_inline]] inline int32_t objective(const uint8_t *e) { return rd<int32_t>(e, 0x1c); }
[[gnu::always_inline]] inline bool tagged(const uint8_t *e) { return e[0x21] != 0 || e[0x22] != 0; }
[[gnu::always_inline]] inline bool exempt(const uint8_t *e) { return e[0x25] != 0; }
[[gnu::always_inline]] inline bool cross_team(const uint8_t *e) { return e[6] != e[7]; }

// ---- kill message
[[gnu::always_inline]] inline int32_t msg_time(const uint8_t *m) { return rd<int32_t>(m, 0); }
[[gnu::always_inline]] inline uint32_t msg_killer(const uint8_t *m) { return rd<uint32_t>(m, 0x30); }
[[gnu::always_inline]] inline uint32_t msg_victim(const uint8_t *m) { return rd<uint32_t>(m, 0x34); }
[[gnu::always_inline]] inline uint32_t msg_weapon(const uint8_t *m) { return rd<uint32_t>(m, 0x38); }
[[gnu::always_inline]] inline bool msg_explosive(const uint8_t *m) { return (rd<uint32_t>(m, 0x60) & 0x20) != 0; }

// ---- net players
[[gnu::always_inline]] inline uint32_t id16(const uint8_t *np) { return u3x_net_player_id(np) & 0xffffu; }
[[gnu::always_inline]] inline int32_t team(const uint8_t *np) { return rd<int32_t>(np, 0x21c); }
[[gnu::always_inline]] inline int32_t last_death(const uint8_t *np) { return rd<int32_t>(np, 0x39c); }
[[gnu::always_inline]] inline int32_t last_spawn(const uint8_t *np) { return rd<int32_t>(np, 0x3a0); }
[[gnu::always_inline]] inline uint8_t *slot_np(uintptr_t base, int i) {
    return reinterpret_cast<uint8_t *>(base + kFirstSlot + kSlotStride * static_cast<uintptr_t>(i));
}
[[gnu::always_inline]] inline bool slots_filled(uintptr_t base) { return at<uint8_t>(base + kSlotsFlag) != 0; }
// The player at slot position i, or null when the slots flag says the slots hold no players.
[[gnu::always_inline]] inline uint8_t *slot_player(uintptr_t base, int i) {
    return slots_filled(base) ? slot_np(base, i) : nullptr;
}
[[gnu::always_inline]] inline int joined_count(uintptr_t base) {
    int j = 0;
    for (int i = 0; i < kSlots; ++i)
        if (u3x_net_player_in_game(slot_np(base, i))) ++j;
    return j;
}
[[gnu::always_inline]] inline bool opponent(uintptr_t base, const uint8_t *knp, const uint8_t *p) {
    return u3x_kr_friendly(base, knp, p) == 0;
}
[[gnu::always_inline]] inline bool no_teams_mode(uintptr_t base) { return u3h_kr_mode_type(base) == kNoTeamsMode; }

// ---- symbols and weapon tables
[[gnu::always_inline]] inline const uint8_t *symbol_data(uintptr_t base, uint32_t symbol) {
    uint8_t *const *ref = game_call<uint8_t *const *>(base + kSymbolLookup, symbol);
    return ref ? *ref : nullptr;
}
struct Weapons {
    uintptr_t base;
    const uint32_t *fixed;
    const uint32_t *extra;
    [[gnu::always_inline]] uint32_t f(int k) const { return fixed[k]; }
    [[gnu::always_inline]] uint32_t g(int k) const {
        return at<uint32_t>(base + kWeaponsG + 4 * static_cast<uintptr_t>(k));
    }
    [[gnu::always_inline]] uint32_t q5b() const {
        const uint8_t *b = reinterpret_cast<const uint8_t *>(base + kWeaponQ5b);
        return b[0] | (uint32_t{b[1]} << 8) | (uint32_t{b[2]} << 16) | (uint32_t{b[3]} << 24);
    }
    [[gnu::always_inline]] uint32_t of(const uint8_t *e) const {   // wid(e)
        return u3x_weapon_for_stat(fixed, extra, weapon_number(e));
    }
    [[gnu::always_inline]] uint32_t number_of(uint32_t weapon) const {
        return u3x_weapon_stat_number(fixed, extra, weapon);
    }
};
[[gnu::always_inline]] inline Weapons weapons(uintptr_t base) {
    return Weapons{base, reinterpret_cast<const uint32_t *>(base + kWeaponsF),
                   reinterpret_cast<const uint32_t *>(symbol_data(base, kSymExtraWeapons))};
}

// ---- chain time test: is clock time x outside window w (float bits, seconds) of a chain at reference time ref
[[gnu::always_inline]] inline uint32_t seconds(int32_t ticks) { return f_mul(f_from_int(ticks), kTicksToSeconds); }
[[gnu::always_inline]] inline bool outside_window(uint32_t w, int32_t ref, int32_t x) {
    return f_less(w, f_sub(seconds(ref), seconds(x)));
}

// Size of a chain that starts with e0 at the message time. Links: older entries inside the window that pass is_link;
// each link moves the reference time to its own. The first entry outside the window ends the chain.
template <typename Link>
[[gnu::always_inline]] inline uint32_t chain_size(const History &h, int32_t start, uint32_t w, bool skip_exempt,
                                                  Link is_link) {
    uint32_t size = 1;
    int32_t ref = start;
    for (uint32_t i = 1; i < h.n; ++i) {
        const uint8_t *e = h.at(i);
        if (skip_exempt && exempt(e)) continue;
        if (outside_window(w, ref, clock(e))) break;
        if (is_link(e)) {
            ++size;
            ref = clock(e);
        }
    }
    return size;
}

}  // namespace g45m
}  // namespace

// 6.1 explosive multi-kill and the player's best one
extern "C" U3X_FN void u3x_kr_3817b8(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info, int team_mode) {
    using namespace g45m;
    if (!msg_explosive(info)) return;
    const History h = history(S);
    const Weapons w = weapons(base);
    const uint32_t mk = msg_killer(info) & 0xffffu;
    const uint32_t mt = static_cast<uint32_t>(msg_time(info));
    const uint32_t mw = msg_weapon(info);

    uint32_t hits = 0;
    for (uint32_t i = 0; i < h.n; ++i) {
        const uint8_t *e = h.at(i);
        if (exempt(e) || killer(e) != mk || !cross_team(e)) continue;
        const int32_t d = static_cast<int32_t>(static_cast<uint32_t>(clock(e)) - mt);
        if (d < -kExplosiveSpread || d > kExplosiveSpread) continue;
        if (w.of(e) == mw) ++hits;
    }
    const uint32_t h8 = hits & 0xffu;

    uint32_t event = kEvExplosiveMulti;
    if (team_mode) {
        if (mw == w.f(10)) event = 0;
        else if (mw == w.g(17)) event = kEvExplosiveG17Team;
        else if (mw == w.f(5)) event = kEvExplosiveF5Team;
    }
    if (event) u3h_kr_stat(base, s, event, h8, knp);

    uint8_t *best = u3h_kr_prec(S, knp) + 0x52;
    if (h8 > *best) *best = static_cast<uint8_t>(h8);
}

// 6.2 close-combat weapon tallies and streak
extern "C" U3X_FN void u3x_kr_37992c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info) {
    using namespace g45m;
    const History h = history(S);
    if (!cross_team(h.at(0))) return;
    const Weapons w = weapons(base);
    const uint32_t mk = msg_killer(info);   // full width: an id of 0x10000 or more matches no entry
    const uint32_t mw = msg_weapon(info);

    uint32_t same_weapon = 0, same_or_close = 0, streak = 0;
    bool streak_open = true;
    for (uint32_t i = 0; i < h.n; ++i) {
        const uint8_t *e = h.at(i);
        const bool hit = killer(e) == mk && cross_team(e);
        if (!hit) {
            if (streak_open && victim(e) == mk) streak_open = false;
            continue;
        }
        const uint32_t weapon = w.of(e);
        const bool close = u3x_kr_weapon_group(base, weapon) == 6;
        if (!exempt(e)) {
            if (weapon == mw) ++same_weapon;
            if (weapon == mw || close) ++same_or_close;
        }
        if (streak_open) {
            if (close) ++streak;
            else streak_open = false;
        }
    }

    u3h_kr_stat(base, s, w.f(1), same_or_close, knp);
    u3h_kr_stat(base, s, kEvCloseStreak, streak, knp);
    if (mw == w.f(6) || mw == w.f(7) || mw == w.f(8) || mw == w.f(9))
        u3h_kr_stat(base, s, mw, same_weapon, knp);
    else if (mw == w.f(13) || mw == w.q5b())
        u3h_kr_stat(base, s, kEvF13Kills, same_weapon, knp);
}

// 6.3 kill chains: a plain one and one for two special weapons
extern "C" U3X_FN void u3x_kr_37ab00(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info) {
    using namespace g45m;
    const uint8_t *plain = symbol_data(base, kSymPlainWindow);
    if (!plain) return;
    const History h = history(S);
    const uint8_t *e0 = h.at(0);
    const bool e0_cross = cross_team(e0);
    const uint32_t ks = id16(knp);
    const int32_t mt = msg_time(info);

    if (e0_cross) {
        const uint32_t size = chain_size(h, mt, rd<uint32_t>(plain, 0), true,
                                         [ks](const uint8_t *e) { return killer(e) == ks && cross_team(e); });
        u3h_kr_stat(base, s, kEvPlainChain, size, knp);
    }

    const uint8_t *special = symbol_data(base, kSymSpecialWindow);
    if (!special || !e0_cross) return;
    const Weapons w = weapons(base);
    const uint32_t sp1 = w.number_of(w.g(14));
    const uint32_t sp2 = w.number_of(w.g(15));
    const auto special_weapon = [sp1, sp2](const uint8_t *e) {
        return weapon_number(e) == sp1 || weapon_number(e) == sp2;
    };
    if (!special_weapon(e0)) return;
    const uint32_t size = chain_size(h, mt, rd<uint32_t>(special, 0), false, [ks, &special_weapon](const uint8_t *e) {
        return killer(e) == ks && cross_team(e) && special_weapon(e);
    });
    u3h_kr_stat(base, s, kEvSpecialChain, size, knp);
}

// 6.4 run of kills with the same objective value, credited to the killer's team
extern "C" U3X_FN void u3x_kr_379ed8(uintptr_t base, void *s, uint8_t *S) {
    using namespace g45m;
    const History h = history(S);
    const uint8_t *e0 = h.at(0);
    const int32_t value = objective(e0);
    if (value == 0) return;

    uint32_t run = 1;
    for (uint32_t i = 1; i < h.n; ++i) {
        const uint8_t *e = h.at(i);
        if (sides(e) != sides(e0)) continue;
        if (objective(e) != value) break;
        ++run;
    }

    const int positions = joined_count(base);
    const int32_t side = killer_side(e0);
    for (int i = 0; i < positions; ++i) {
        uint8_t *p = slot_player(base, i);
        if (p && team(p) == side) u3h_kr_stat(base, s, static_cast<uint32_t>(value), run, p);
    }
}

// 6.5 the smallest number of kills the killer has on any opponent
extern "C" U3X_FN void u3x_kr_379ff0(uintptr_t base, void *s, uint8_t *S, uint8_t *knp) {
    using namespace g45m;
    const History h = history(S);
    const uint32_t ks = id16(knp);
    const int positions = joined_count(base);

    uint32_t least = 16;
    for (int j = 0; j < positions; ++j) {
        if (!opponent(base, knp, slot_player(base, j))) continue;
        uint32_t kills = 0;
        for (uint32_t i = 0; i < h.n; ++i) {
            const uint8_t *e = h.at(i);
            if (killer(e) == ks && u3x_med_np_index(base, victim(e)) == j) ++kills;
        }
        kills &= 0xffu;
        if (kills < least) least = kills;
    }
    u3h_kr_stat(base, s, kEvLeastKilled, least, knp);
}

// 6.6 trade kills
extern "C" U3X_FN void u3x_kr_3791ec(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *vnp, uint8_t *info) {
    using namespace g45m;
    const History h = history(S);
    const uint32_t mk = msg_killer(info) & 0xffffu;
    const uint32_t mv = msg_victim(info) & 0xffffu;
    const int32_t mt = msg_time(info);

    // part 1: the killer died shortly before, after his last spawn
    if (cross_team(h.at(0)) && msg_explosive(info)) {
        int32_t died = 0;
        for (uint32_t i = 0; i < h.n; ++i) {
            const uint8_t *e = h.at(i);
            if (!exempt(e) && victim(e) == mk) {
                died = clock(e);
                break;
            }
        }
        if (last_spawn(knp) < died && died < mt) u3h_kr_stat(base, s, kEvTradeKill, 1, knp);
    }

    // part 2: the victim made an explosive cross-team kill at the same moment
    for (uint32_t i = 0; i < h.n; ++i) {
        const uint8_t *e = h.at(i);
        if (clock(e) < mt) break;
        if (killer(e) == mv && cross_team(e) && kind(e) == 6) {
            u3h_kr_stat(base, s, kEvTradeKill, 1, vnp);
            break;
        }
    }
}

// 6.7 all opponents down
extern "C" U3X_FN void u3x_kr_37a914(uintptr_t base, void *s, uint8_t *S, uint8_t *knp) {
    using namespace g45m;
    const uint8_t *needed = symbol_data(base, kSymDownedNeeded);
    if (!needed) return;
    const History h = history(S);
    const uint32_t ks = id16(knp);

    int32_t downed = 0;
    if (slots_filled(base)) {
        for (int j = 0; j < kSlots; ++j) {
            uint8_t *p = slot_np(base, j);
            if (!u3x_net_player_in_game(p) || !opponent(base, knp, p)) continue;
            if (u3x_kr_3590b0(base, p)) return;   // an opponent is up
            const uint32_t pid = id16(p);
            for (uint32_t i = 0; i < h.n; ++i) {
                const uint8_t *e = h.at(i);
                if (victim(e) != pid) continue;
                if (killer(e) != ks) return;      // downed by someone else: spoiled
                ++downed;
                break;
            }
        }
    }
    if (rd<int32_t>(needed, 0) <= downed) u3h_kr_stat(base, s, kEvAllDown, 1, knp);
}

// 6.8 the kill ended the victim's streak
extern "C" U3X_FN void u3x_kr_37a16c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp) {
    using namespace g45m;
    const uint8_t *needed = symbol_data(base, kSymStreakNeeded);
    if (!needed) return;
    const History h = history(S);
    const uint8_t *e0 = h.at(0);
    const uint32_t v = victim(e0);
    if (killer(e0) == v) return;
    const bool by_team = !no_teams_mode(base) && !tagged(e0);   // team rules apply
    if (by_team && !cross_team(e0)) return;

    uint32_t streak = 0;
    for (uint32_t i = 1; i < h.n; ++i) {
        const uint8_t *e = h.at(i);
        if (exempt(e)) continue;
        if (victim(e) == v) break;
        if (killer(e) != v) continue;
        if (by_team && victim_side(e) == victim_side(e0)) break;   // v killed a team mate
        ++streak;
    }
    if (rd<uint32_t>(needed, 0) <= streak) u3h_kr_stat(base, s, kEvStreakEnded, 1, knp);
}

// 6.9 revenge
extern "C" U3X_FN void u3x_kr_37a32c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info) {
    using namespace g45m;
    const History h = history(S);
    const uint8_t *e0 = h.at(0);
    const bool no_teams = no_teams_mode(base);
    if (!cross_team(e0) && !no_teams) return;
    if (h.n < 2) return;
    if (last_spawn(knp) < last_death(knp)) return;
    const uint32_t mk = msg_killer(info) & 0xffffu;
    const uint32_t mv = msg_victim(info) & 0xffffu;

    for (uint32_t i = 1; i < h.n; ++i) {
        const uint8_t *e = h.at(i);
        if (exempt(e)) continue;
        if (victim(e) == mv && killer(e) == mk) return;
        if (victim(e) == mk && (no_teams || killer_side(e) == victim_side(e0))) {
            if (killer(e) == mv) u3h_kr_stat(base, s, kEvRevenge, 1, knp);
            return;
        }
    }
}
