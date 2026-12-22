// ---- g30-post-match: the end of a multiplayer match (clean-room, written from the group's behaviour spec)
// The handler u3x_pm119 puts the profile, menus and timers back, requests the menu level, tells the session backend
// and the party whether this console leaves or stays, counts the match for each local user and sets the page stack.
// Small tools used elsewhere: u3x_pm_ranked, u3x_pm_pg_push, u3x_pm_menu_reset, u3x_pm_user, u3x_pm_weapon_stats.
// Appended to u3x_fixes.cpp: the CONVENTIONS.h names (U3X_FN, game_call, at, rd, ext_ea, f_*) are in scope.

extern "C" {
uint8_t *u3h_lg_profile(uintptr_t base, uint32_t user);
uint8_t *u3h_lg_rec(uintptr_t base, void *s, uint8_t *profile);
int u3h_publish(uintptr_t base, void *s, uint8_t *profile);
int u3h_party_send(uintptr_t base, uint32_t msg, const void *data, uint32_t len);
void u3x_pmsg_ps3(uintptr_t base, uint32_t type, const void *d, uint32_t n);
int u3x_session_host(const uint8_t *session);
uint32_t u3x_net_player_id(const uint8_t *np);
int u3x_match_stats_shown(uintptr_t base, uint32_t mode, int flag);
int u3x_lg_beta(uintptr_t base);
void u3x_menu_set_state(uintptr_t base, uint8_t *menu, uint32_t state);
void u3x_pm_challenge(uintptr_t base, void *s, uint32_t u, uint32_t id, int32_t v, int bit);
void u3x_pm_365c5c(uintptr_t base, void *s, uint32_t u, int32_t mine, int32_t theirs);
void u3x_pm_365da8(uintptr_t base, void *s, uint32_t u, uint32_t map, int32_t a3);
uint8_t *u3x_pm_ngentry(uintptr_t base, void *s);
int32_t u3x_pm_type(uintptr_t base, void *s);
int u3x_pm_coop(uintptr_t base, void *s);
uint32_t u3x_pm_map(uintptr_t base, void *s);
int u3x_pm_map_is(uintptr_t base, void *s, uint32_t id);
void u3x_pm_party_vcall(uintptr_t base, uint32_t off, int arg, int three);
void u3x_pm_pg_clear(uintptr_t base);
int u3x_n13_on(void);
void u3x_n13_rearm(uintptr_t base, void *s);
void u3x_pm_lb_submits(uintptr_t base, void *s, uint32_t u);

int u3x_pm_ranked(uintptr_t base, void *s);
void u3x_pm_pg_push(uintptr_t base, uint32_t id);
void u3x_pm_menu_reset(uintptr_t base, uintptr_t menu);
void u3x_pm_user(uintptr_t base, void *s, uint32_t u);
void u3x_pm_weapon_stats(uintptr_t base);
void u3x_pm119(uintptr_t base, void *s, uint8_t *param);
}

namespace {
namespace pm30 {

// game objects and data (image offsets)
constexpr uintptr_t kNetGame = 0x17cb060, kMatchSess = 0x17d6420, kPartySess = 0x17dc298, kScore = 0x17dd778,
                    kWeapons = 0x17d3630, kMenu0 = 0x17bd080, kMenu1 = 0x17bfa10, kClock = 0x17b4ba4,
                    kAbort = 0x16e7170, kSearch = 0x17d5c98, kRoomId = 0x17d5cd0;
constexpr uintptr_t kBoosterMgr = 0x17c3b40, kKickArg = 0x17d79f0, kFilm = 0x17c3ba8, kLevelMgr = 0x1afcf10,
                    kMenuLevelName = 0x145e7f2, kNameIdFn = 0x1702720, kTimer = 0x17bb860, kTickRate = 0x16e7918,
                    kMatchTime = 0x17d79e0, kNetState = 0x1b68810, kResultsFlag = 0x1b68a18, kLeftMatch = 0x1b68a20,
                    kCustomMark = 0x17fa983, kBackToLobby = 0x16e7171, kMenuMode = 0x17d603c, kLan = 0x17d5c60,
                    kMpActive = 0x17d5c61, kLanCoop = 0x17d6065, kDebugOpt = 0x17d7b27, kWeaponIds = 0x13a6170,
                    kDefMember = 0x1b7f070, kDefStats = 0x1b7f114, kK0 = 0x1443b34, kK2 = 0x1443b38,
                    kKT = 0x1443b3c, kK1 = 0x17b9d18;
// the match clocks (300 ticks a second): a pointer to the net clock (ticks at +0xc), the local one, the stamp of the match start
constexpr uintptr_t kNetClock = 0x17c3580, kLocalClock = 0x17b4ca4, kRoundStart = 0x17d5c64;
// game functions (image offsets)
constexpr uintptr_t gBooster = 0x688160, gKickback = 0x74e6d0, gLbAllowed = 0x729b10, gTeamCount = 0x7210a0,
                    gScriptSym = 0x11f2e30, gAddWeapon = 0x748ef0, gNameHash = 0x10e95b0, gLevelReq = 0x10eb990,
                    gDropSends = 0x74b290, gEndFilm = 0x6a3130, gRoomNote = 0x74d1f0, gGameMsg = 0x6b85a0,
                    gShowPage = 0x751aa0;
// page ids
constexpr uint32_t pRoot = 0x37656388, pMp = 0x53cbb5f2, pLobby = 0xb99a3235, pFind = 0xe35f0f1a,
                   pStats = 0x0c3a3716, pExit = 0xb808d03c, kShowArg = 0x5ef96af1;
// backend table entries (u3x_pm_party_vcall)
constexpr uint32_t vLeave = 0x38, vRoomFlags = 0x58, vSetAttr4 = 0x68, vSetAttr = 0x40;
constexpr uint32_t kNoRankKey = 0x5242014b;   // NR, the special playlist key
// game types as bit sets (types are below 32)
constexpr uint32_t kCoopNo18 = (1u << 4) | (1u << 8) | (1u << 9) | (1u << 11) | (1u << 13) | (1u << 16) | (1u << 17);
constexpr uint32_t kNoS8Sc = (1u << 2) | (1u << 0xf) | (1u << 0x12);

U3X_RO const char kStatsName[14] = {'_', 'w', 'e', 'a', 'p', 'o', 'n', '-', 's', 't', 'a', 't', 's', 0};

[[gnu::always_inline]] inline bool type_in(int32_t type, uint32_t set) {
    return static_cast<uint32_t>(type) < 32 && ((set >> type) & 1u) != 0;
}
[[gnu::always_inline]] inline uint8_t *obj(uintptr_t base, uintptr_t off) { return &at<uint8_t>(base + off); }
template <typename T> [[gnu::always_inline]] inline T &fld(uint8_t *p, intptr_t off) {
    return *reinterpret_cast<T *>(p + off);
}
[[gnu::always_inline]] inline void bump(uint8_t *rec, intptr_t off, uint32_t v) { fld<uint32_t>(rec, off) += v; }

[[gnu::always_inline]] inline void set_net_state(uintptr_t base, uint32_t state) {
    at<uint32_t>(base + kNetState) = state;
    at<uint32_t>(base + kNetState + 4) = at<uint32_t>(base + kClock);
}

// team block t of the score object: place (s16 at +0) and score (s16 at +2)
[[gnu::always_inline]] inline int32_t team_place(uintptr_t base, uint32_t t) {
    return rd<int16_t>(obj(base, kScore), 0x5c14 + 0x130 * static_cast<uintptr_t>(t));
}
[[gnu::always_inline]] inline int32_t team_score(uintptr_t base, uint32_t t) {
    return rd<int16_t>(obj(base, kScore), 0x5c14 + 0x130 * static_cast<uintptr_t>(t) + 2);
}

// time-stamp counter
[[gnu::always_inline]] inline uint64_t read_tsc() {
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return (static_cast<uint64_t>(hi) << 32) | lo;
}
// float pattern of ticks / rate + kt (worked in double, one final rounding to float); rate 0 gives +infinity
[[gnu::always_inline]] inline uint32_t seconds_plus(uint64_t ticks, uint64_t rate, uint32_t kt) {
    if (rate == 0) return 0x7f800000u;
    uint32_t r;
    __asm__("cvtsi2sdq %1,%%xmm0\n\tcvtsi2sdq %2,%%xmm1\n\tdivsd %%xmm1,%%xmm0\n\tmovd %3,%%xmm1\n\t"
            "cvtss2sd %%xmm1,%%xmm1\n\taddsd %%xmm1,%%xmm0\n\tcvtsd2ss %%xmm0,%%xmm0\n\tmovd %%xmm0,%0"
            : "=r"(r) : "r"(ticks), "r"(rate), "r"(kt) : "xmm0", "xmm1");
    return r;
}
// float pattern of clock / k0 + k
[[gnu::always_inline]] inline uint32_t clock_plus(int32_t clock, uint32_t k0, uint32_t k) {
    return f_add(f_div(f_from_int(clock), k0), k);
}

// ---- match counting for one user

enum MatchResult : int { kNone = 0, kWin, kLoss, kTie };

struct UserMatch {
    uint8_t *rec;            // REC(u)
    const uint8_t *member;   // member record (M)
    const uint8_t *stats;    // stat block (S)
    uint32_t user;
    uint32_t team;
    uint32_t mode;           // W
    uint32_t key;            // playlist key
    int32_t type;
    int coop;                // coopflag (types 4, 8, 9, 11, 13, 16, 17, 18)
    uint8_t abort_entry;     // A
    uint8_t session_abort;   // Z
    bool both_teams_joined;  // J0 and J1 non-zero
    int32_t score[3];        // scores of teams 0..2 before the booster / kickback calls (decide the result)
};

[[gnu::always_inline]] inline uint32_t st_u16(const UserMatch &m, uintptr_t off) { return rd<uint16_t>(m.stats, off); }
[[gnu::always_inline]] inline uint32_t st_pts(const UserMatch &m) { return static_cast<uint32_t>(int32_t(rd<int16_t>(m.stats, 2))); }
[[gnu::always_inline]] inline uint32_t st_tot(const UserMatch &m) { return rd<uint32_t>(m.stats, 0x24); }

// Seconds the player was in the match. The member record holds the game's own number, but the game works it out with a
// wall clock that this version always reads as 0 (+0xd4 of the score object is 0 then), so the number stays near 0.
// Then the match clock's time since the first round began counts, when a start is known and it is within one day.
U3X_FN uint32_t played_seconds(uintptr_t base, const UserMatch &m) {
    const uint32_t own = rd<uint32_t>(m.member, 0x14), began = at<uint32_t>(base + kRoundStart);
    if (rd<uint32_t>(obj(base, kScore), 0xd4) != 0 || began == 0) return own;
    const uint8_t *net_clock = at<const uint8_t *>(base + kNetClock);
    const uint32_t now = net_clock ? rd<uint32_t>(net_clock, 0xc) : at<uint32_t>(base + kLocalClock);
    const int32_t ticks = static_cast<int32_t>(now - began);   // 300 a second
    return ticks > 0 && ticks < 86400 * 300 ? static_cast<uint32_t>(ticks) / 300 : own;
}

// member record and stat block of a net player id (defaults when it is not among the members)
U3X_FN void find_member(uintptr_t base, uint32_t id, UserMatch &m) {
    const uint8_t *sm = obj(base, kScore);
    const uint32_t count = rd<uint32_t>(sm, 8);
    for (uint32_t i = 0; i < count; ++i) {
        const uintptr_t mrec = 0x50ec + 0xa4 * static_cast<uintptr_t>(i);
        if (rd<uint32_t>(sm, mrec) == id) {
            m.member = sm + mrec;
            m.stats = sm + 0x60d4 + 0x130 * static_cast<uintptr_t>(i);
            return;
        }
    }
    m.member = obj(base, kDefMember);
    m.stats = obj(base, kDefStats);
}

// true when both team 0 and team 1 have a joined player slot (and multiplayer is active)
U3X_FN bool teams_both_joined(uintptr_t base) {
    if (at<uint8_t>(base + kMpActive) == 0) return false;
    const uint8_t *slots = obj(base, kNetGame + 0x390);
    bool team0 = false, team1 = false;
    for (uintptr_t i = 0; i < 10; ++i) {
        const uint8_t *slot = slots + 0x9c0 * i;
        if (rd<uint8_t>(slot, 0xe1) == 0) continue;
        const uint32_t t = rd<uint32_t>(slot, 0x21c);
        if (t == 0) team0 = true;
        if (t == 1) team1 = true;
    }
    return team0 && team1;
}

// uses of the two booster slots and of the kickback
U3X_FN void count_loadout(uintptr_t base, const UserMatch &m) {
    for (int slot = 0; slot < 2; ++slot) {
        const int32_t r = game_call<int32_t>(base + gBooster, base + kBoosterMgr, static_cast<uint64_t>(m.user), slot, -1);
        bump(m.rec, 0x13fc + 4 * static_cast<intptr_t>(r), 1);
    }
    const int32_t k = game_call<int32_t>(base + gKickback, base + kKickArg + 0xc * static_cast<uintptr_t>(m.user), -1, m.coop);
    bump(m.rec, 0x14fc + 4 * static_cast<intptr_t>(k), 1);
}

U3X_FN void count_coop(uintptr_t base, void *s, const UserMatch &m) {
    at<uint32_t>(base + kResultsFlag + 4 * static_cast<uintptr_t>(m.user)) = 1;
    const uint32_t tot = st_tot(m), m14 = played_seconds(base, m);
    bump(m.rec, 0x5bc, tot);
    bump(m.rec, 0x5c0, m14);
    bump(m.rec, 0x1f28, m14);
    bump(m.rec, 0x1f2c, tot);
    if (m.session_abort != 0) return;
    bump(m.rec, 0x65c, st_u16(m, 0xa));
    bump(m.rec, 0x15fc, 1);
    if (m.mode != 4) return;
    bump(m.rec, 0x1600, 1);
    const uint32_t step = rd<uint32_t>(obj(base, kNetGame), 0x6a48);
    if (step >= 1 && step <= 4) bump(m.rec, 0x65c + 4 * static_cast<intptr_t>(step), 1);
    if (const uint8_t *entry = u3x_pm_ngentry(base, s))
        u3x_pm_365da8(base, s, m.user, rd<uint32_t>(entry, 0xb8), static_cast<int32_t>(st_u16(m, 0xc)));
}

// win / loss / tie of a scored match; asks the team count, *teams = its answer
U3X_FN int match_outcome(uintptr_t base, const UserMatch &m, int32_t *teams) {
    const int32_t n = game_call<int32_t>(base + gTeamCount, base + kNetGame);
    *teams = n;
    const uint32_t t = m.team;
    if (n == 3) {
        if (t > 2) return kNone;
        if (team_place(base, t) != 1) return kLoss;
        for (uint32_t o = 0; o < 3; ++o)
            if (o != t && m.score[o] == m.score[t]) return kTie;
        return kWin;
    }
    if (n != 2) return kNone;
    if (!m.both_teams_joined) return kWin;
    if (m.score[0] == m.score[1]) return kTie;
    return team_place(base, t) == 1 ? kWin : kLoss;
}

// leaderboard totals: asks 0x729b10 whenever the key is not NR
U3X_FN bool leaderboard_totals(uintptr_t base, const UserMatch &m) {
    if (m.key == kNoRankKey) return false;
    const bool allowed = game_call<int>(base + gLbAllowed, base + kNetGame) != 0;
    if (m.type == 2 || m.type == 0xf) return false;
    if (m.type == 10 || m.type == 0xe) return true;
    return allowed;
}

U3X_FN void count_competitive(uintptr_t base, void *s, const UserMatch &m) {
    uint8_t *rec = m.rec;
    at<uint32_t>(base + kResultsFlag + 4 * static_cast<uintptr_t>(m.user)) = 1;
    const uint32_t s8 = st_u16(m, 8), sc = st_u16(m, 0xc), pts = st_pts(m), m14 = played_seconds(base, m);
    if (!type_in(m.type, kNoS8Sc)) {
        bump(rec, 0x5a4, s8);
        bump(rec, 0x5a8, sc);
    }
    bump(rec, 0x5b4, st_u16(m, 0x48));
    bump(rec, 0x5b8, m14);
    bump(rec, 0x65c, st_u16(m, 0xa));
    bump(rec, 0x1604, 1);
    bump(rec, 0x1f30, m14);
    if (m.type == 2) bump(rec, 0x654, pts);
    if (m.type == 0xf) {
        bump(rec, 0x658, pts);
        u3x_pm_challenge(base, s, m.user, 0x765, static_cast<int32_t>(pts), 0);
    }
    if (leaderboard_totals(base, m)) {
        bump(rec, 0x1c54, s8);
        bump(rec, 0x1c58, sc);
    }
    if (m.abort_entry == 0 && u3x_pm_map_is(base, s, kNoRankKey) != 0) u3x_pm_challenge(base, s, m.user, 0x78b, 1, 0);
    if (m.coop == 0 && (m.abort_entry != 0 || m.session_abort != 0)) {   // abort loss
        bump(rec, 0x5b0, 1);
        bump(rec, 0x1f24, 1);
    }
    if (u3x_session_host(obj(base, kMatchSess)) != 0 && m.user == 0) u3x_pm_weapon_stats(base);

    if (m.key == kNoRankKey || !(m.mode == 2 || m.mode == 6 || m.mode == 9)) return;
    int32_t teams = 0;
    const int outcome = match_outcome(base, m, &teams);
    if (outcome == kNone) return;
    const uint8_t *ngm = obj(base, kNetGame);
    // two-team pair: which pair of fields (0x614/0x618 or 0x61c/0x620), if any
    intptr_t pair = 0;
    if (teams == 2) {
        if (rd<uint8_t>(ngm, 0x34e) != 0) pair = 0x61c;
        else if (rd<uint8_t>(ngm, 0x34d) != 0) pair = 0x614;
    }
    if (outcome == kTie) {
        bump(rec, 0x60c, 1);
    } else if (outcome == kWin) {
        bump(rec, 0x5ac, 1);
        bump(rec, 0x1f34, 1);
        if (pair) bump(rec, pair, 1);
        // the win challenges get the scores as they are now, not the snapshot
        u3x_pm_365c5c(base, s, m.user, team_score(base, m.team), team_score(base, m.team == 0 ? 1 : 0));
    } else {
        bump(rec, 0x5b0, 1);
        bump(rec, 0x1f24, 1);
        if (pair) bump(rec, pair + 4, 1);
    }
}

// ---- handler pieces

// page stack of MENU = ROOT, MP, third[, fourth] (fourth 0 = none), through the push rule
U3X_FN void set_pages(uintptr_t base, uint32_t third, uint32_t fourth) {
    u3x_pm_pg_clear(base);
    u3x_pm_pg_push(base, pRoot);
    u3x_pm_pg_push(base, pMp);
    u3x_pm_pg_push(base, third);
    if (fourth) u3x_pm_pg_push(base, fourth);
}

// the reset stores (end state of the handler's reset)
U3X_FN void reset_state(uintptr_t base, void *s, uint8_t *param) {
    fld<uint32_t>(u3h_lg_rec(base, s, u3h_lg_profile(base, 0)), 0x558) = 0;
    const int32_t clock = at<int32_t>(base + kClock);
    fld<int32_t>(param, 0x18) = clock;
    fld<uint32_t>(param, 0x1c) = 0;
    uint8_t *q = fld<uint8_t *>(param, 8);
    fld<uint32_t>(q, 0x19c) = F_ONE;
    fld<uint32_t>(q, 0x1a0) = F_ONE;
    at<uint8_t>(base + kCustomMark) = 0;
    fld<uint32_t>(obj(base, kNetGame), 0x6808) = 0;
    uint8_t *boosters = obj(base, kBoosterMgr);
    fld<uint32_t>(boosters, 0) = 0;
    fld<uint32_t>(boosters, 4) = 0;
    fld<uint32_t>(boosters, 0x14) = 0;
    at<uint8_t>(base + kLeftMatch) = 0;
    uint8_t *timer = obj(base, kTimer);
    if (timer[0] != 1) {
        timer[0] = 1;
        const uint32_t k0 = at<uint32_t>(base + kK0);
        fld<uint32_t>(timer, 4) = clock_plus(clock, k0, at<uint32_t>(base + kK1));
        fld<uint32_t>(timer, 8) = clock_plus(clock, k0, at<uint32_t>(base + kK2));
    }
    if (rd<uint8_t>(obj(base, kMatchSess), 0x1339) != 0) {   // every console dropped the match
        at<uint8_t>(base + kAbort) = 1;
        uint8_t *ps = obj(base, kPartySess);
        if (rd<uint64_t>(ps, 0x18) != 0) fld<uint8_t>(ps, 0x1334) = 1;
    }
}

// the reset calls, in their required order
U3X_FN void reset_calls(uintptr_t base, void *s) {
    u3h_publish(base, s, u3h_lg_profile(base, 0));
    game_call<void>(base + gDropSends);
    game_call<void>(base + gEndFilm, obj(base, kFilm));
    u3x_pm_menu_reset(base, kMenu0);
    u3x_pm_menu_reset(base, kMenu1);
    const char *name = reinterpret_cast<const char *>(obj(base, kMenuLevelName));
    uint64_t request[3] = {0, 0, 0};
    request[0] = game_call<uint64_t>(base + gNameHash, name);
    request[1] = game_call<uint32_t>(at<uintptr_t>(base + kNameIdFn), 0, name, 0);
    reinterpret_cast<uint8_t *>(request)[0xe] = 0x0a;
    game_call<void>(base + gLevelReq, obj(base, kLevelMgr), reinterpret_cast<uint8_t *>(request));
}

// this console leaves the match
U3X_FN void depart_match(uintptr_t base, uint8_t *param, bool rearm) {
    if (rearm || at<uint32_t>(base + kSearch) != 0) set_pages(base, pExit, 0);   // SEARCH after the reset calls
    else set_pages(base, pLobby, pExit);
    if (rearm) ext_ea()[91] += 1;
    uint8_t *ps = obj(base, kPartySess);
    const void *room = obj(base, kRoomId);
    if (u3x_session_host(ps) != 0) {
        if (at<uint32_t>(base + kSearch) == 0) {
            u3h_party_send(base, 0x117, room, 8);
            u3x_pmsg_ps3(base, 0x117, room, 8);
        } else {
            fld<uint8_t>(ps, 0x1334) = 1;
        }
    } else if (rd<uint8_t>(fld<uint8_t *>(param, 8), 0x198) == 0) {
        fld<uint8_t>(ps, 0x1334) = 1;
    }
    const uint8_t *ms = obj(base, kMatchSess);
    game_call<void>(base + gRoomNote, rd<uint8_t>(ms, 0xc8) != 0 ? rd<uint64_t>(ms, 0x18) : uint64_t(0));
    u3x_pm_party_vcall(base, vLeave, 0, 0);
    set_net_state(base, 0x26);
    at<uint32_t>(base + kSearch) = 0;
    at<uint8_t>(base + kLeftMatch) = 1;
}

// this console stays: room flags, then tell the host which player and room
U3X_FN void stay_in_match(uintptr_t base) {
    u3x_pm_party_vcall(base, vRoomFlags, 0, 1);
    const uint8_t *ngm = obj(base, kNetGame);
    const uint8_t *local = rd<const uint8_t *>(ngm, 0x370);
    const uint8_t *host = rd<const uint8_t *>(ngm, 0x380);
    if (!local || !host) return;
    const uint64_t room = at<uint64_t>(base + kRoomId);
    uint32_t msg[4];
    msg[0] = u3x_net_player_id(local);
    msg[1] = 0;
    msg[2] = static_cast<uint32_t>(room);
    msg[3] = static_cast<uint32_t>(room >> 32);
    game_call<void>(base + gGameMsg, rd<uint32_t>(host, 0x5b4), 0x105, reinterpret_cast<uint8_t *>(msg), 0x10);
}

// the stats page test, with W and Z as they are now (called once the show-page call has returned)
[[gnu::always_inline]] inline bool stats_due(uintptr_t base) {
    const uint32_t mode = rd<uint32_t>(obj(base, kNetGame), 0x680c);
    const int session_abort = rd<uint8_t>(obj(base, kMatchSess), 0x1339);
    return u3x_match_stats_shown(base, mode, session_abort) != 0;
}

// where the player goes next (after both users are counted)
U3X_FN void route_pages(uintptr_t base, void *s, bool rearm) {
    if (at<uint8_t>(base + kAbort) != 0) return;
    uint32_t *ea = ext_ea();
    ea[61] += 1;
    if (rearm) {
        u3x_n13_rearm(base, s);
        ea[92] += 1;
        return;
    }
    const uint8_t *ms = obj(base, kMatchSess);
    if (at<uint32_t>(base + kSearch) == 0) {   // back to the lobby
        at<uint8_t>(base + kBackToLobby) = 1;
        at<uint8_t>(base + kBackToLobby + 1) = 1;
        u3x_pm_party_vcall(base, vLeave, 0, 0);
        set_pages(base, pLobby, 0);
        game_call<void>(base + gShowPage, pLobby, kShowArg);
        if (stats_due(base) && u3x_pm_ranked(base, s) != 0) u3x_pm_pg_push(base, pStats);
        set_net_state(base, u3x_session_host(ms) != 0 ? 3u : 0x12u);
        return;
    }
    // matchmaking: next search
    at<uint32_t>(base + kMatchTime) = seconds_plus(read_tsc(), at<uint64_t>(base + kTickRate), at<uint32_t>(base + kKT));
    set_pages(base, pFind, 0);
    game_call<void>(base + gShowPage, pFind, kShowArg);
    if (stats_due(base)) u3x_pm_pg_push(base, pStats);
    if (u3x_session_host(ms) != 0) {
        u3x_pm_party_vcall(base, vSetAttr4, 0, 1);
        u3x_pm_party_vcall(base, vSetAttr, 0, 1);
    }
}

}  // namespace pm30
}  // namespace

extern "C" {

// 1 when the ended match's results count
U3X_FN int u3x_pm_ranked(uintptr_t base, void *s) {
    using namespace pm30;
    if (rd<uint8_t>(obj(base, kNetGame), 0x6a24) != 0) return 0;   // a film is playing
    const bool reason = at<uint8_t>(base + kDebugOpt) != 0 || u3x_lg_beta(base) != 0 ||
                        at<int32_t>(base + kMenuMode) == 1 || type_in(u3x_pm_type(base, s), kCoopNo18);
    if (!reason) return 0;
    if (at<uint8_t>(base + kLan) == 0) return 1;
    return at<uint8_t>(base + kLanCoop) != 0 ? 1 : 0;
}

// add id as the new top of the screen-0 page stack; a full stack (depth above 0x9f) or an equal top stays as it is
U3X_FN void u3x_pm_pg_push(uintptr_t base, uint32_t id) {
    using namespace pm30;
    uint8_t *menu = obj(base, kMenu0);
    const int32_t depth = fld<int32_t>(menu, 0xef8);
    if (depth > 0x9f) return;
    uint32_t &top = fld<uint32_t>(menu, 0xefc + 4 * static_cast<intptr_t>(depth));   // depth -1: the depth word
    if (top == id) return;
    fld<int32_t>(menu, 0xef8) = depth + 1;
    fld<uint32_t>(menu, 0xefc + 4 * (static_cast<intptr_t>(depth) + 1)) = id;
}

// a menu left in any state other than 0, 5 or 6 is switched to state 5 through its listeners
U3X_FN void u3x_pm_menu_reset(uintptr_t base, uintptr_t menu) {
    uint8_t *m = pm30::obj(base, menu);
    const uint32_t state = rd<uint32_t>(m, 8);
    if (state == 0 || state == 5 || state == 6) return;
    u3x_menu_set_state(base, m, 5);
}

// count the ended match in local user u's multiplayer record
U3X_FN void u3x_pm_user(uintptr_t base, void *s, uint32_t u) {
    using namespace pm30;
    const uint8_t *ngm = obj(base, kNetGame);
    const uint8_t *np = rd<const uint8_t *>(ngm, 0x370 + 8 * static_cast<uintptr_t>(u));
    if (!np) return;
    UserMatch m;
    m.abort_entry = at<uint8_t>(base + kAbort);
    m.user = u;
    m.rec = u3h_lg_rec(base, s, u3h_lg_profile(base, u));
    find_member(base, u3x_net_player_id(np), m);
    m.team = rd<uint8_t>(m.member, 7);
    m.both_teams_joined = teams_both_joined(base);
    m.type = u3x_pm_type(base, s);
    m.coop = u3x_pm_coop(base, s);
    for (uint32_t t = 0; t < 3; ++t) m.score[t] = team_score(base, t);   // snapshot before the loadout calls

    count_loadout(base, m);
    m.key = u3x_pm_map(base, s);   // key, Z and W as they are after the loadout calls
    m.session_abort = rd<uint8_t>(obj(base, kMatchSess), 0x1339);
    m.mode = rd<uint32_t>(ngm, 0x680c);
    bool scored = false;
    if (type_in(m.type, kCoopNo18)) {
        count_coop(base, s, m);
    } else if (u3x_pm_ranked(base, s) != 0) {
        count_competitive(base, s, m);
        scored = true;
    }
    if (!scored) u3h_publish(base, s, u3h_lg_profile(base, u));
    u3x_pm_lb_submits(base, s, u);
}

// fill the weapon-statistics block from the match's weapon entries
U3X_FN void u3x_pm_weapon_stats(uintptr_t base) {
    using namespace pm30;
    uint8_t *ws = obj(base, kWeapons);
    const uint8_t *sm = obj(base, kScore);
    fld<uint32_t>(ws, 0x24a0) = 0;
    const uint32_t entries = rd<uint32_t>(sm, 0xe8);
    for (uint32_t i = 0; i < entries; ++i) {
        const uint8_t *e = sm + 0xec + 0x28 * static_cast<uintptr_t>(i);
        if (rd<uint16_t>(e, 2) == 0 || rd<uint16_t>(e, 4) == 0) continue;
        const uint32_t b = rd<uint8_t>(e, 0xc);
        uint32_t id;
        if (b < 19) {
            id = at<uint32_t>(base + kWeaponIds + 4 * static_cast<uintptr_t>(b));
        } else {
            const uint8_t *sym_table = game_call<const uint8_t *>(base + gScriptSym, uint32_t(0x9e354807));
            if (!sym_table || b - 19 >= rd<uint32_t>(sym_table, 0)) continue;
            id = rd<const uint32_t *>(sym_table, 8)[b - 19];
        }
        game_call<void>(base + gAddWeapon, ws, id);
    }
    const uint32_t count = rd<uint32_t>(ws, 0x24a0);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *out = ws + 0x1118 + 0xa0 * static_cast<uintptr_t>(i);
        for (int k = 0; k < 14; ++k) out[k] = static_cast<uint8_t>(kStatsName[k]);
        fld<uint32_t>(out, 0x14) = uint32_t(rd<uint8_t>(ws, 0x24a4 + 4 * static_cast<uintptr_t>(i))) + 100;
        fld<uint64_t>(out, 0x18) = rd<uint64_t>(ws, 0x2528 + 8 * static_cast<uintptr_t>(i));
    }
}

// the game's end-of-match routine
U3X_FN void u3x_pm119(uintptr_t base, void *s, uint8_t *param) {
    using namespace pm30;
    uint32_t *ea = ext_ea();
    const uint8_t abort_entry = at<uint8_t>(base + kAbort);
    const uint32_t search_entry = at<uint32_t>(base + kSearch);
    const bool rearm = u3x_n13_on() != 0 && ea[94] != 0;
    ea[59] += 1;
    ea[94] = 0;
    ea[93] = (search_entry << 8) | (rearm ? 0x10u : 0u) | abort_entry;

    reset_state(base, s, param);
    reset_calls(base, s);
    if (at<uint8_t>(base + kAbort) != 0) depart_match(base, param, rearm);
    else stay_in_match(base);
    u3x_pm_user(base, s, 0);
    u3x_pm_user(base, s, 1);
    route_pages(base, s, rearm);
}

}  // extern "C"
