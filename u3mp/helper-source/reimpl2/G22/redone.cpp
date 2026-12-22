// g22-rank-xp: rank level, XP thresholds, profile box, Records Legacy picture, post-match challenges.
// Clean-room code written from spec/G22_rank_xp.md only. It is appended to u3x_fixes.cpp, so the shared tools of
// CONVENTIONS.h (U3X_FN, U3X_RO, rd, at, game_call, ext_ea) are in scope.

extern "C" {
// C part exports
uint8_t *u3h_lg_profile(uintptr_t base, uint32_t user);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
void u3h_set_text(int32_t *ev, const char *t);
int u3h_gate_closed(uintptr_t base, int32_t *ev);
// kept G22 functions and other groups' functions
uint8_t *u3x_lg_rec(uintptr_t base, void *s, uint8_t *p);
int32_t u3x_lg_thresh(void *s, int32_t level, int32_t legacy);
int32_t u3x_lg_from_xp(uintptr_t base, void *s, int32_t xp, int32_t legacy);
int32_t u3x_xp_percent(int32_t low, int32_t high, int32_t xp);
uint32_t u3x_rank_bits(const uint8_t *rec, uint32_t star_old);
uint32_t u3x_rank_word(int32_t level, uint32_t legacy, uint32_t badge_bits);
void u3x_legacy_back_name(char *out, char *end, int32_t legacy);
void u3x_image_answer(int32_t *ev, void *texture);
uint8_t *u3x_sym_table(void *s, uint32_t id);
const uint8_t *u3x_challenge_entry(const uint8_t *table, int32_t number);
int u3x_n32_records(uintptr_t base);
int u3x_n32_call(uintptr_t base, int32_t *ev, void *s, void (*native)(int32_t *));
uint8_t *u3x_pm_ngentry(uintptr_t base, void *s);
int32_t u3x_pm_type(uintptr_t base, void *s);
int u3x_pm_coop(uintptr_t base, void *s);
}

namespace {
namespace rankxp {

// ---- game data (image offsets)
constexpr uintptr_t kMenuIsUser1 = 0x17bde75;   // u8
constexpr uintptr_t kMenuUserWord = 0x17bf714;  // u32
constexpr uintptr_t kLanByte = 0x17d5c60;       // u8
constexpr uintptr_t kMpActive = 0x17d5c61;      // u8
constexpr uintptr_t kNetWord = 0x17d5c98;       // s32
constexpr uintptr_t kNoChallenges = 0x17d1a84;  // u8
constexpr uintptr_t kCoopStep = 0x17d1aa8;      // u32
constexpr uintptr_t kLevelOverride = 0x17d7abc; // s32, level + 1
constexpr uintptr_t kTierFlag = 0x17c3a45;      // u8
constexpr uintptr_t kNewFlags = 0x17f3180;      // u32 per user
constexpr uintptr_t kRowsLan = 0x13a65f0;       // 3 rows of 16 bytes
constexpr uintptr_t kRowsOnline = 0x13a6620;    // 5 rows of 16 bytes
constexpr uintptr_t kTextureDict = 0x1b31128;
constexpr uintptr_t kFormatBuffer = 0x1b676f0;

// ---- game functions (image offsets)
constexpr uintptr_t kSymbolValue = 0x11f2e30;
constexpr uintptr_t kNumberPlain = 0xf32080;
constexpr uintptr_t kNumberGrouped = 0xf31e60;
constexpr uintptr_t kFormat = 0x62aa60;
constexpr uintptr_t kRecordsSource = 0x76e460;

// ---- profile and record fields
constexpr uintptr_t kLoadState = 0x7ae8;        // profile u32, 3 = loaded
constexpr uintptr_t kNoCounting = 0x7afc;       // profile u8
constexpr uintptr_t kBoxXp = 0x4fc;             // record s32
constexpr uintptr_t kLevelXp = 0x500;           // record s32
constexpr uintptr_t kLegacy = 0x1618;           // record s32
constexpr uintptr_t kCoopWord = 0x1624;         // record u32
constexpr uintptr_t kMapLow = 0x1630;           // record u32 per co-op map 0x00..0x1f
constexpr uintptr_t kMapHigh = 0x1cdc;          // record u32 per co-op map 0x20..0x3f

// ---- ids
constexpr uint32_t kValPercent = 0x4c4594db;
constexpr uint32_t kValBelow = 0xdaf38e1e;
constexpr uint32_t kValMaxed = 0x771d7cb7;
constexpr uint32_t kTxtThis = 0x38ece8ef;
constexpr uint32_t kTxtNext = 0x05134917;
constexpr uint32_t kTxtToGo = 0xe607d83d;
constexpr uint32_t kTxtXpLabel = 0x9f5e40e4;
constexpr uint32_t kTxtMaximum = 0x235a194e;
constexpr uint32_t kLegacyAction = 0xa0bacf62;
constexpr uint32_t kSymTier = 0x6426ff70;
constexpr uint32_t kSymChallenges = 0xb630d01c;
constexpr uint32_t kRecordsTag = 0x4c414ec7;
constexpr uint32_t kStatFirst = 0x755;
constexpr uint32_t kStatLast = 0x795;

U3X_RO const char kFmtNumber[] = "|@Cffcece7c|%s";
U3X_RO const char kFmtNumberLabel[] = "|@Cffcece7c|%s %s";

using Formatter = void (*)(const char *format, ...);
using TextureLookup = void *(*)(void *dictionary, const char *name);
using ListSource = void (*)(int32_t *request);

U3X_FN uint32_t plus_one(int32_t v) { return static_cast<uint32_t>(v) + 1u; }

U3X_FN uint32_t menu_user(uintptr_t base) {
    return at<uint8_t>(base + kMenuIsUser1) ? 1u : at<uint32_t>(base + kMenuUserWord);
}

U3X_FN bool is_loaded(const uint8_t *profile) { return rd<uint32_t>(profile, kLoadState) == 3u; }

// legacy level of a profile (0 without one); reaches the record
U3X_FN int32_t legacy_of(uintptr_t base, void *s, uint8_t *profile) {
    if (!profile) return 0;
    return rd<int32_t>(u3x_lg_rec(base, s, profile), kLegacy);
}

// box XP of a profile (0 without one or when it is not loaded); reaches the record
U3X_FN int32_t box_xp_of(uintptr_t base, void *s, uint8_t *profile) {
    if (!profile) return 0;
    const uint8_t *rec = u3x_lg_rec(base, s, profile);
    return is_loaded(profile) ? rd<int32_t>(rec, kBoxXp) : 0;
}

// current level of a user; reaches the record only when there is no debug override
U3X_FN int32_t level_of(uintptr_t base, void *s, uint32_t user) {
    const int32_t override_word = at<int32_t>(base + kLevelOverride);
    if (override_word != 0) return static_cast<int32_t>(static_cast<uint32_t>(override_word) - 1u);
    uint8_t *profile = u3h_lg_profile(base, user);
    if (!profile) return 0;
    const uint8_t *rec = u3x_lg_rec(base, s, profile);
    const int32_t xp = is_loaded(profile) ? rd<int32_t>(rec, kLevelXp) : 0;
    return u3x_lg_from_xp(base, s, xp, rd<int32_t>(rec, kLegacy));
}

// ---- thunk answers

U3X_FN uint32_t tier(uintptr_t base, void *s) {
    if (!at<uint8_t>(base + kMpActive)) return 1;
    const uint32_t *value = game_call<const uint32_t *>(base + kSymbolValue, kSymTier);
    if (value) return *value;
    return (level_of(base, s, 0) < 10 && at<uint8_t>(base + kTierFlag)) ? 2u : 1u;
}

U3X_FN uint32_t xp_gate(uintptr_t base, void *s, uint32_t user, uint32_t amount) {
    if (amount == 0) return 1;
    const uint32_t have = static_cast<uint32_t>(box_xp_of(base, s, u3h_lg_profile(base, user)));
    if (amount > have) return 0;
    const uint32_t gate = static_cast<uint32_t>(u3x_lg_thresh(s, level_of(base, s, user), 0));
    return have < gate ? 0u : 1u;
}

U3X_FN uint32_t rank_of(uintptr_t base, void *s, uint8_t *profile) {
    const uint8_t *rec = u3x_lg_rec(base, s, profile);
    const int32_t legacy = rd<int32_t>(rec, kLegacy);
    const int32_t level = u3x_lg_from_xp(base, s, rd<int32_t>(rec, kLevelXp), legacy);
    const uint32_t high_star = ((rd<uint32_t>(rec, kCoopWord) >> 24) & 0x1fu) == 0x1fu ? 1u : 0u;
    return u3x_rank_word(level, static_cast<uint32_t>(legacy), u3x_rank_bits(rec, high_star));
}

// ---- profile box

U3X_FN bool box_request_is_ours(const int32_t *event) {
    if (event[0] == 0xb) {
        const uint32_t id = static_cast<uint32_t>(event[0x13]);
        return id == kValPercent || id == kValBelow || id == kValMaxed;
    }
    if (event[0] == 2) {
        const uint32_t id = static_cast<uint32_t>(event[1]);
        return event[0x15] == 0 && (id == kTxtThis || id == kTxtNext || id == kTxtToGo);
    }
    return false;
}

// number text of `value` by the game's number function `writer`, then formatted (with the "XP" label when `labelled`);
// the answer is the formatter's static buffer
U3X_FN void number_answer(uintptr_t base, void *s, int32_t *event, uintptr_t writer, int32_t value, bool labelled) {
    char number[0x20];
    game_call<void>(base + writer, &number[0], static_cast<int32_t>(sizeof number), value);
    const Formatter format = reinterpret_cast<Formatter>(base + kFormat);
    if (labelled)
        format(kFmtNumberLabel, &number[0], u3h_text(base, s, kTxtXpLabel));
    else
        format(kFmtNumber, &number[0]);
    u3h_set_text(event, reinterpret_cast<const char *>(base + kFormatBuffer));
}

// ---- Records list

// the table row a Records request row stands for, or null
U3X_FN const uint8_t *records_row(uintptr_t base, uint32_t row, bool extra_rows) {
    uintptr_t table = kRowsOnline;
    uint32_t count = 5;
    if (!extra_rows && at<uint8_t>(base + kLanByte)) {
        table = kRowsLan;
        count = 3;
    }
    if (extra_rows) {
        if (row == 5) row = 4;
        else if (row > 3) return nullptr;
    } else if (row >= count) {
        return nullptr;
    }
    return reinterpret_cast<const uint8_t *>(base + table + 16u * static_cast<uintptr_t>(row));
}

// the Legacy row picture; false when the request is not one
U3X_FN bool legacy_picture(uintptr_t base, int32_t *event, void *s, bool extra_rows) {
    if (event[0] != 4 || event[0x14] != 0) return false;
    const uint8_t *row = records_row(base, static_cast<uint32_t>(event[1]), extra_rows);
    if (!row || rd<uint32_t>(row, 8) != kLegacyAction) return false;
    const uint32_t user = menu_user(base);
    uint8_t *profile = u3h_lg_profile(base, user);
    if (!profile) return false;
    if (at<uint32_t>(base + kNewFlags + 4u * static_cast<uintptr_t>(user)) & rd<uint32_t>(row, 12)) return false;

    const int32_t legacy = legacy_of(base, s, profile);
    const TextureLookup lookup = rd<TextureLookup>(s, 928);
    if (lookup) {
        char name[48];   // the name needs at most 31 bytes; `end` stays inside whether it is inclusive or not
        u3x_legacy_back_name(&name[0], &name[47], legacy);
        void *texture = lookup(reinterpret_cast<void *>(base + kTextureDict), &name[0]);
        if (texture && legacy >= 1 && legacy <= 5) {
            u3x_image_answer(event, texture);
            ext_ea()[33] += 1;
        }
    }
    return true;
}

// ---- challenges

// one challenge attempt (spec 6.6)
U3X_FN void challenge(uintptr_t base, void *s, uint32_t u, uint32_t id, int32_t v, int bit) {
    uint32_t *ea = ext_ea();
    ea[57] += 1;
    uint8_t *profile = u3h_lg_profile(base, u);
    if (!profile || rd<uint8_t>(profile, kNoCounting) != 0) return;
    if (id < kStatFirst || id > kStatLast) return;
    if (at<int32_t>(base + kNetWord) == 0 && u3x_pm_coop(base, s) == 0) return;
    if (at<uint8_t>(base + kNoChallenges) != 0) return;
    const uint8_t *definitions = u3x_sym_table(s, kSymChallenges);
    if (!definitions) return;
    const uint8_t *entry = u3x_challenge_entry(definitions, static_cast<int32_t>(id - kStatFirst));
    if (!entry || rd<uint32_t>(entry, 0x20) == 0) return;

    uint8_t *rec = u3x_lg_rec(base, s, profile);
    uint32_t *counter = reinterpret_cast<uint32_t *>(rec + 4u * static_cast<uintptr_t>(id) + 8u);
    if (bit == 0) {
        *counter += static_cast<uint32_t>(v);
    } else {
        const uint8_t *game = u3x_pm_ngentry(base, s);
        if (!game) return;
        const uint32_t map = rd<uint32_t>(game, 0xb8) & 0x3fu;
        if (map < 32) *counter |= 1u << map;
    }
    ea[57] += 0x10000;
}

// the counter of stat `id` of user `u`, +1 directly (no conditions)
U3X_FN void bump_stat(uintptr_t base, void *s, uint32_t u, uint32_t id) {
    uint8_t *profile = u3h_lg_profile(base, u);
    if (!profile) return;
    uint8_t *rec = u3x_lg_rec(base, s, profile);
    *reinterpret_cast<uint32_t *>(rec + 4u * static_cast<uintptr_t>(id) + 8u) += 1u;
}

// games completed on co-op map `map` of user `u`, +1 (maps 0x00..0x3f)
U3X_FN void bump_map(uintptr_t base, void *s, uint32_t u, uint32_t map) {
    if (map >= 0x40) return;
    uint8_t *profile = u3h_lg_profile(base, u);
    if (!profile) return;
    uint8_t *rec = u3x_lg_rec(base, s, profile);
    const uintptr_t field = map < 0x20 ? kMapLow + 4u * static_cast<uintptr_t>(map)
                                       : kMapHigh + 4u * static_cast<uintptr_t>(map - 0x20);
    *reinterpret_cast<uint32_t *>(rec + field) += 1u;
}

// ---- bodies of the entry points

U3X_FN int thunk_answer(uintptr_t base, void *s, uint64_t *ev, int kind) {
    uint32_t answer;
    if (kind == 60) {
        answer = static_cast<uint32_t>(level_of(base, s, static_cast<uint32_t>(ev[1])));
    } else if (kind == 61) {
        int32_t legacy = static_cast<int32_t>(static_cast<uint32_t>(ev[2]));
        if (legacy == -1) legacy = legacy_of(base, s, u3h_lg_profile(base, menu_user(base)));
        answer = static_cast<uint32_t>(
            u3x_lg_from_xp(base, s, static_cast<int32_t>(static_cast<uint32_t>(ev[1])), legacy));
    } else if (kind == 62) {
        answer = tier(base, s);
    } else if (kind == 63) {
        answer = xp_gate(base, s, static_cast<uint32_t>(ev[1]), static_cast<uint32_t>(ev[2]));
    } else if (kind == 64) {
        answer = rank_of(base, s, reinterpret_cast<uint8_t *>(static_cast<uintptr_t>(ev[0])));
        ext_ea()[35] += 1;
    } else if (kind == 65) {
        const int32_t legacy = legacy_of(base, s, u3h_lg_profile(base, menu_user(base)));
        const int32_t level = static_cast<int32_t>(static_cast<uint32_t>(ev[0]));
        ev[1] = static_cast<uint32_t>(u3x_lg_thresh(s, level, legacy));
        ev[2] = static_cast<uint32_t>(u3x_lg_thresh(s, static_cast<int32_t>(plus_one(level)), legacy));
        ext_ea()[34] += 1;
        return 1;
    } else {
        return 0;
    }
    ev[3] = answer;
    return 1;
}

U3X_FN int profile_box(uintptr_t base, void *s, int32_t *event) {
    if (ext_ea()[1] & 1u) return 0;
    if (!box_request_is_ours(event)) return 0;
    const uint32_t user = menu_user(base);
    uint8_t *profile = u3h_lg_profile(base, user);
    if (!profile) return 0;

    const uint8_t *rec = u3x_lg_rec(base, s, profile);   // reached (and reset when due) before anything is read
    const int32_t legacy = rd<int32_t>(rec, kLegacy);
    const int32_t xp = is_loaded(profile) ? rd<int32_t>(rec, kBoxXp) : 0;
    const int32_t level = level_of(base, s, user);
    const int32_t here = u3x_lg_thresh(s, level, legacy);
    const int32_t next = u3x_lg_thresh(s, static_cast<int32_t>(plus_one(level)), legacy);

    if (event[0] == 0xb) {
        const uint32_t id = static_cast<uint32_t>(event[0x13]);
        if (id == kValPercent) event[0xe] = u3x_xp_percent(here, next, xp);
        else if (id == kValBelow) event[0xe] = static_cast<uint32_t>(xp) < static_cast<uint32_t>(here) ? 1 : 0;
        else event[0xe] = next <= xp ? 1 : 0;
    } else {
        const uint32_t id = static_cast<uint32_t>(event[1]);
        if (id == kTxtThis) {
            number_answer(base, s, event, kNumberPlain, here, false);
        } else if (id == kTxtNext) {
            number_answer(base, s, event, kNumberGrouped, next, true);
        } else if (next <= xp) {
            u3h_set_text(event, u3h_text(base, s, kTxtMaximum));
        } else {
            const int32_t to_go = static_cast<int32_t>(static_cast<uint32_t>(next) - static_cast<uint32_t>(xp));
            number_answer(base, s, event, kNumberGrouped, to_go, true);
        }
    }
    ext_ea()[32] += 1;
    return 1;
}

U3X_FN int records_source(uintptr_t base, int32_t *event, void *s) {
    const uint8_t *descriptor = rd<const uint8_t *>(event, 0x98);
    if (!descriptor || rd<uint32_t>(descriptor, 0x1c) != kRecordsTag) return 0;
    if (u3h_gate_closed(base, event)) return 1;

    const bool extra_rows = u3x_n32_records(base) != 0;
    if (legacy_picture(base, event, s, extra_rows)) return 1;
    const ListSource game_source = reinterpret_cast<ListSource>(base + kRecordsSource);
    if (extra_rows && u3x_n32_call(base, event, s, game_source)) return 1;
    game_source(event);
    return 1;
}

}  // namespace rankxp
}  // namespace

// ---- entry points

extern "C" U3X_FN int32_t u3x_lg_cur_level(uintptr_t base, void *s, uint32_t user) {
    ext_ea()[28] += 1;
    return rankxp::level_of(base, s, user);
}

extern "C" U3X_FN int u3x_legacy_kind(uintptr_t base, void *s, uint64_t *ev, int kind) {
    return rankxp::thunk_answer(base, s, ev, kind);
}

extern "C" U3X_FN int u3x_lg_profile_box(uintptr_t base, void *s, int32_t *event) {
    return rankxp::profile_box(base, s, event);
}

extern "C" U3X_FN int u3x_records_source(uintptr_t base, int32_t *event, void *s) {
    return rankxp::records_source(base, event, s);
}

extern "C" U3X_FN void u3x_pm_challenge(uintptr_t base, void *s, uint32_t u, uint32_t id, int32_t v, int bit) {
    rankxp::challenge(base, s, u, id, v, bit);
}

extern "C" U3X_FN void u3x_pm_365c5c(uintptr_t base, void *s, uint32_t u, int32_t mine, int32_t theirs) {
    using rankxp::challenge;
    const int32_t type = u3x_pm_type(base, s);
    if (type == 0) {
        challenge(base, s, u, 0x76f, 1, 0);
    } else if (type == 1) {
        challenge(base, s, u, 0x77c, 1, 0);
    } else if (type == 2) {
        challenge(base, s, u, 0x768, 1, 0);
        if (mine == 5 && theirs == 0) challenge(base, s, u, 0x776, 1, 0);
    } else if (type == 10) {
        challenge(base, s, u, 0x777, 1, 0);
    } else if (type == 0xf) {
        challenge(base, s, u, 0x780, 1, 0);
    } else if (type == 0x13) {
        rankxp::bump_stat(base, s, u, 0x75c);
    }
}

extern "C" U3X_FN void u3x_pm_365da8(uintptr_t base, void *s, uint32_t u, uint32_t map, int32_t a3) {
    using rankxp::challenge;
    rankxp::bump_map(base, s, u, map);
    const int32_t type = u3x_pm_type(base, s);
    const uint32_t step = at<uint32_t>(base + rankxp::kCoopStep);
    const bool add = a3 == 0;
    if (type == 0xb) {
        if (add && step >= 2) challenge(base, s, u, 0x75d, 1, 0);
        if (add && step >= 3) challenge(base, s, u, 0x769, 1, 0);
        if (add && step >= 4) challenge(base, s, u, 0x773, 1, 0);
        if (step == 4) challenge(base, s, u, 0x77f, 1, 1);
    } else if (type == 0x11) {
        if (add && step >= 3) challenge(base, s, u, 0x76a, 1, 0);
        if (add && step >= 4) challenge(base, s, u, 0x77b, 1, 0);
        if (step == 4) challenge(base, s, u, 0x771, 1, 1);
    } else if (type == 8) {
        if (add && step >= 2) challenge(base, s, u, 0x75e, 1, 0);
    }
}
