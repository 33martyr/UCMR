// g18-friends: friend list fetch, own presence data, match time, friend row actions.
// Clean-room implementation written from spec/G18_friends_list.md only. Placed inside u3x_fixes.cpp, where
// CONVENTIONS.h tools, QuickActions and the u3h_* / u3x_* project functions of the spec are already in scope.

// this group's own entry point, used by the record builder before its definition below
extern "C" int u3x_match_end_time(uintptr_t base, void *s, int64_t *out);

namespace frx {

// game objects (image offsets)
constexpr uintptr_t kFriends = 0x17caeb0;      // NF
constexpr uintptr_t kNet = 0x17d5c58;          // NET
constexpr uintptr_t kSession = 0x17dc298;      // SES
constexpr uintptr_t kNetGames = 0x17cb060;     // NGM
constexpr uintptr_t kGameClock = 0x17b4ba4;
constexpr uintptr_t kSecondClock = 0x17b4ca4;
constexpr uintptr_t kLockSetting = 0x17c3570;
constexpr uintptr_t kSelectedId = 0x17c3871;
constexpr uintptr_t kSelectedOtherId = 0x17c3898;
constexpr uintptr_t kFnPartySize = 0x7a2b10;
constexpr uintptr_t kFnNetGameByte = 0x727290;

constexpr uint32_t kRecordSize = 0x60;
constexpr uint32_t kDetailsSize = 0x190;
constexpr uint32_t kIdSize = 0x24;

// 300 ticks per second x 7158279 / 2^31 (one tick in seconds, as an exact fraction) = 2147483700 / 2^31
constexpr uint64_t kTickNumer = 7158279u;
constexpr uint64_t kTicksTimesNumer = 300u * kTickNumer;   // 2147483700

U3X_FN uint8_t *obj(uintptr_t base, uintptr_t off) { return reinterpret_cast<uint8_t *>(base + off); }
U3X_FN void put32(uint8_t *p, uint32_t off, uint32_t v) { *reinterpret_cast<uint32_t *>(p + off) = v; }
U3X_FN void put64(uint8_t *p, uint32_t off, uint64_t v) { *reinterpret_cast<uint64_t *>(p + off) = v; }

U3X_FN void zero_bytes(uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) p[i] = 0;
}
U3X_FN void copy_bytes(uint8_t *dst, const uint8_t *src, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) dst[i] = src[i];
}
U3X_FN bool same_bytes(const uint8_t *a, const uint8_t *b, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i)
        if (a[i] != b[i]) return false;
    return true;
}

// trunc(v x mul / 2^31) toward zero, from the magnitude so negative values truncate (not floor); returns the magnitude
// quotient and leaves the sign to the caller
U3X_FN uint64_t scaled_magnitude(int64_t v, uint64_t mul) {
    const uint64_t mag = v < 0 ? 0ull - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
    return (mag * mul) >> 31;
}

// s32 result with the "out of range -> INT32_MIN" rule
U3X_FN int32_t signed_or_min(bool negative, uint64_t mag) {
    if (mag > 0x7fffffffu) return static_cast<int32_t>(0x80000000u);
    const int32_t m = static_cast<int32_t>(mag);
    return negative ? -m : m;
}

// trunc(d x 300 x 7158279 / 2^31), exact
U3X_FN int32_t ticks_from_clock_diff(int32_t d) {
    return signed_or_min(d < 0, scaled_magnitude(d, kTicksTimesNumer));
}

// trunc(f x 300), exact, f given as its 32-bit float pattern; inf / NaN / out of range -> INT32_MIN
U3X_FN int32_t ticks_from_seconds_float(uint32_t bits) {
    const uint32_t exponent = (bits >> 23) & 0xffu;
    uint64_t mantissa = bits & 0x7fffffu;
    if (exponent == 0xffu) return static_cast<int32_t>(0x80000000u);
    // value = mantissa x 2^(exponent - 150) for normal numbers (hidden bit added), mantissa x 2^-149 for denormals
    uint32_t shift = 149;
    if (exponent != 0) {
        mantissa |= 0x800000u;
        if (exponent >= 150) return static_cast<int32_t>(0x80000000u);   // >= 2^23 x 300 > s32 range
        shift = 150 - exponent;
    }
    const uint64_t product = mantissa * 300u;
    const uint64_t mag = shift >= 64 ? 0 : product >> shift;
    return signed_or_min((bits >> 31) != 0, mag);
}

U3X_FN bool type_without_limit(int32_t type) {
    return type == 4 || type == 9 || type == 11 || type == 13 || type == 16 || type == 18;
}

U3X_FN int64_t seconds_now() {
    const uint32_t *eb = ext_eb();
    const uint64_t fn = *reinterpret_cast<const uint64_t *>(eb + 4);
    if (!fn) return 0;
    return reinterpret_cast<int64_t (*)(void *)>(fn)(nullptr);
}

// the own statistics part of the record (0x30..0x57)
U3X_FN void fill_own_stats(uintptr_t base, void *s, uint8_t *rec) {
    uint8_t *profile = u3h_lg_profile(base, 0);
    if (!profile) return;   // stays zero
    const uint8_t *r = u3h_lg_rec(base, s, profile);
    // the state is judged only now: the record lookup can change it
    if (rd<uint32_t>(profile, 0x7ae8) == 3) {
        put32(rec, 0x30, rd<uint32_t>(r, 0x4fc));
        put32(rec, 0x34, rd<uint32_t>(r, 0x504));
    }
    put32(rec, 0x38, rd<uint32_t>(r, 0x5a4));
    put32(rec, 0x3c, rd<uint32_t>(r, 0x5a8));
    put32(rec, 0x40, rd<uint32_t>(r, 0x5ac));
    put32(rec, 0x44, rd<uint32_t>(r, 0x5b0));
    put32(rec, 0x48, rd<uint32_t>(r, 0x5b4));
    put32(rec, 0x4c, rd<uint32_t>(r, 0x5b8));
    put32(rec, 0x50, rd<uint32_t>(r, 0x5c0));
    put32(rec, 0x54, rd<uint32_t>(r, 0x5bc));
}

// the 0x60-byte presence data record
U3X_FN void build_record(uintptr_t base, void *s, uint8_t *rec) {
    zero_bytes(rec, kRecordSize);
    const uint8_t *net = obj(base, kNet);
    const uint8_t *ses = obj(base, kSession);
    const uint8_t *ngm = obj(base, kNetGames);

    const bool match = rd<int32_t>(ngm, 0x6808) != 0;
    const bool over = match && rd<uint8_t>(ngm, 0x6a24) != 0;
    const bool running = match && !over;

    put32(rec, 0x00, u3h_fr_key(base));
    rec[0x04] = running ? 2 : over ? 3 : (rd<int32_t>(net, 0x40) != 0 ? 1 : 0);
    rec[0x05] = static_cast<uint8_t>(game_call<int>(base + kFnPartySize, base + kSession));
    if (running) rec[0x06] = static_cast<uint8_t>(game_call<int>(base + kFnNetGameByte, base + kNetGames));
    rec[0x07] = (rd<uint32_t>(ses, 0x204) & 1u) ? 1 : at<uint8_t>(base + kLockSetting);
    rec[0x08] = rd<uint8_t>(net, 0x3e4);

    if (match) {
        put32(rec, 0x14, static_cast<uint32_t>(static_cast<int32_t>(rd<int16_t>(ngm, 0x661c))));
        put32(rec, 0x18, rd<uint8_t>(ngm, 0x6a48));
    } else {
        put32(rec, 0x14, 0xffffffffu);
        put32(rec, 0x18, 0xffffffffu);
    }
    if (running) {
        put32(rec, 0x0c, static_cast<uint32_t>(static_cast<int32_t>(at<int16_t>(base + 0x17e338e))));
        put32(rec, 0x10, static_cast<uint32_t>(static_cast<int32_t>(at<int16_t>(base + 0x17e34be))));
        int64_t end = 0;
        if (u3x_match_end_time(base, s, &end)) put64(rec, 0x20, static_cast<uint64_t>(end));
    }
    put64(rec, 0x28, rd<uint64_t>(ses, 0x18));
    fill_own_stats(base, s, rec);
}

// the 0x190-byte details block handed to the account service
U3X_FN void build_details(uintptr_t base, void *s, const uint8_t *rec, uint8_t *det) {
    zero_bytes(det, kDetailsSize);
    const char *title = u3h_text(base, s, 0xfd2de693u);
    if (title)
        for (uint32_t i = 0; i < 0x7f && title[i]; ++i) det[i] = static_cast<uint8_t>(title[i]);
    copy_bytes(det + 0x100, rec, kRecordSize);
    put64(det, 0x180, kRecordSize);
}

// may the player join the friend of entry e (the friend's presence record says the party is open to join)?
U3X_FN bool friend_joinable(uintptr_t base, uint8_t *e) {
    const uint8_t *d = u3h_fr_pdata(base, e);
    if (!d) return false;
    if (rd<int32_t>(e, 0x1b0) != 1) return false;
    if (d[0x07] != 0) return false;
    if (d[0x04] == 2 && game_call<int>(base + kFnPartySize, base + kSession) >= 2) return false;
    if (d[0x08] == 1 || d[0x08] == 4) return false;
    return true;
}

}  // namespace frx

extern "C" U3X_FN void u3x_friend_list_thread(uintptr_t base) {
    uint8_t *nf = frx::obj(base, frx::kFriends);
    if (rd<uint32_t>(nf, 0x00) == 0) {
        int32_t reported = u3h_friend_count(base);
        if (reported < 0) {
            ext_ea()[68] += 1;
            reported = 0;
        }
        const uint32_t capacity = rd<uint32_t>(nf, 0x04);
        const uint32_t n = static_cast<uint32_t>(reported) < capacity ? static_cast<uint32_t>(reported) : capacity;
        alignas(8) uint8_t id[frx::kIdSize];
        alignas(8) uint8_t details[frx::kDetailsSize];
        for (uint32_t i = 0; i < n; ++i) {
            frx::zero_bytes(id, frx::kIdSize);
            frx::zero_bytes(details, frx::kDetailsSize);
            u3h_friend_get(base, i, id, details);   // a failure leaves zeros; the fetch goes on
            u3x_friend_add(base, id, details);
        }
    }
    frx::put64(nf, 0xc8, 0);
}

extern "C" U3X_FN int32_t u3x_match_time_left(uintptr_t base, void *s) {
    const uint8_t *table = u3x_sym_table(s, 0x3b9a067du);
    if (!table) return 0;
    const uint8_t *ngm = frx::obj(base, frx::kNetGames);
    const int32_t index = rd<int16_t>(ngm, 0x661c);
    if (index < 0 || index >= rd<int32_t>(table, 0)) return 0;
    const uint8_t *entries = rd<const uint8_t *>(table, 8);
    if (!entries) return 0;
    if (frx::type_without_limit(rd<int32_t>(entries + static_cast<uint32_t>(index) * 0xd0u, 0xc))) return 0;

    const uint32_t net_clock = rd<uint32_t>(frx::obj(base, frx::kNet), 0x0c);
    if (rd<uint8_t>(ngm, 0x34e))
        return frx::ticks_from_clock_diff(static_cast<int32_t>(rd<uint32_t>(ngm, 0x6a80) - net_clock));
    if (rd<uint8_t>(ngm, 0x34d))
        return frx::ticks_from_clock_diff(static_cast<int32_t>(rd<uint32_t>(ngm, 0x6a84) - net_clock));
    return frx::ticks_from_seconds_float(rd<uint32_t>(ngm, 0x6a3c));
}

extern "C" U3X_FN int u3x_match_end_time(uintptr_t base, void *s, int64_t *out) {
    const int32_t left = u3x_match_time_left(base, s);
    if (left == 0) return 0;
    const uint32_t net_clock = rd<uint32_t>(frx::obj(base, frx::kNet), 0x0c);
    const uint32_t second_clock = at<uint32_t>(base + frx::kSecondClock);
    const int32_t e = static_cast<int32_t>(second_clock - (net_clock + static_cast<uint32_t>(left)));
    const int64_t mag = static_cast<int64_t>(frx::scaled_magnitude(e, frx::kTickNumer));   // < 2^23, always fits
    const int64_t seconds = e < 0 ? -mag : mag;
    *out = frx::seconds_now() - seconds;
    return 1;
}

extern "C" U3X_FN void u3x_presence_tick(uintptr_t base, void *s) {
    uint8_t *nf = frx::obj(base, frx::kFriends);
    if (rd<uint8_t>(frx::obj(base, frx::kNet), 0x08)) return;
    const int32_t clock = at<int32_t>(base + frx::kGameClock);
    if (clock < rd<int32_t>(nf, 0xc0)) return;
    frx::put32(nf, 0xc0, static_cast<uint32_t>(clock) + 1500u);

    alignas(8) uint8_t rec[frx::kRecordSize];
    frx::build_record(base, s, rec);
    if (frx::same_bytes(rec, nf + 0x60, frx::kRecordSize)) return;

    frx::copy_bytes(nf + 0x60, rec, frx::kRecordSize);
    ext_ea()[70] += 1;
    alignas(8) uint8_t details[frx::kDetailsSize];
    frx::build_details(base, s, rec, details);
    if (u3h_presence_set(base, details, 3) < 0) {
        frx::zero_bytes(nf + 0x60, frx::kRecordSize);
        frx::put32(nf, 0xc0, static_cast<uint32_t>(clock) + 3000u);
        ext_ea()[71] += 1;
    }
}

extern "C" U3X_FN void u3x_friend_click(uintptr_t base, const int32_t *ev) {
    at<uint64_t>(base + frx::kSelectedOtherId) = 0;
    const uint8_t *nf = frx::obj(base, frx::kFriends);
    if (rd<uint64_t>(nf, 0xc8)) return;
    const int32_t row = ev[1];
    if (row < 0 || static_cast<uint32_t>(row) >= rd<uint32_t>(nf, 0x00)) return;
    if (!rd<const uint8_t *>(nf, 0x08)) return;

    uint8_t *e = u3h_fr_ent(base, static_cast<uint32_t>(row));
    frx::copy_bytes(frx::obj(base, frx::kSelectedId), e + 0x01, frx::kIdSize);
    ext_ea()[78] += 1;

    const uint8_t *net = frx::obj(base, frx::kNet);
    const bool online = rd<uint8_t>(net, 0x08) == 0;
    const bool free_to_party =
        u3x_friend_in_session(base, e) == 0 && rd<int32_t>(net, 0x40) == 0 && rd<int32_t>(net, 0x408) == 0;

    QuickActions q;
    q.argument = 0;
    q.page = 0xecc3219du;
    q.count = 0;
    for (uint32_t i = 0; i < 16; ++i) q.pairs[i] = 0;
    if (free_to_party && frx::friend_joinable(base, e)) u3x_quick_action_add(&q, 0xb1600ce3u, 0x0ace8463u);   // Join Party
    if (free_to_party) u3x_quick_action_add(&q, 0x4a555973u, 0x45a9c65bu);                                   // Invite to Party
    u3x_quick_action_add(&q, 0x4040b706u, 0x3fe6f70eu);                                                      // View Profile
    u3x_quick_action_add(&q, 0x2962edc6u, 0x089143eau);                                                      // Statistics
    if (online) u3x_quick_action_add(&q, 0xc5790997u, 0x0ecbd5bdu);                                          // Report Player
    u3h_fr_qa_push(base, &q);
}
