// G40 part B: the respawn of a local net player, frame by frame (spec G40_respawn.md).
// Written from the behaviour description only.

extern "C" {
// other groups, the C part and shared ones
int u3x_type_is_coop(uintptr_t base, int32_t type);
int32_t u3x_netgame_type(uintptr_t base, void *s);
int32_t u3h_netgame_type(uintptr_t base, void *s);

// this part
int u3x_late_join_fade(uintptr_t base, void *s, const uint8_t *p);
void u3x_respawn_tick(uintptr_t base, void *s, uint8_t *p, int idx);
int u3x_net_late_joining(uintptr_t base);
int u3x_net_coop_mode(uintptr_t base, void *s);
}

namespace g40b {

// image data
constexpr uintptr_t MANAGER = 0x17cb060;
constexpr uintptr_t ROUND_START = MANAGER + 0x66e8;
constexpr uintptr_t NET_CLOCK_OBJECT = 0x17c3580;
constexpr uintptr_t MP_ACTIVE = 0x17d5c61;
constexpr uintptr_t MATCH_SESSION = 0x17d6420;
constexpr uintptr_t LATE_JOIN_STATUS = 0x1b69530;

// ids
constexpr int32_t TYPE_ELIMINATION = 10;

// net player field
constexpr uintptr_t P_ROUND_SPAWNED = 0x5fa;

}  // namespace g40b

// the fade of a late joiner without a spawn: black, except in Elimination 5 s after the round's start
extern "C" U3X_FN int u3x_late_join_fade(uintptr_t base, void *s, const uint8_t *p) {
    uint32_t *ec = reinterpret_cast<uint32_t *>(u3h_ext() + 0x4450);
    if (ec[0] & 2) return 1;
    if (u3h_netgame_type(base, s) != g40b::TYPE_ELIMINATION) return 1;
    if (rd<uint8_t>(p, g40b::P_ROUND_SPAWNED) == 0) return 1;
    const uint8_t *clock = at<const uint8_t *>(base + g40b::NET_CLOCK_OBJECT);
    if (!clock) return 1;
    const int32_t passed = static_cast<int32_t>(rd<uint32_t>(clock, 0xc) - at<uint32_t>(base + g40b::ROUND_START));
    ec[17] += 1;
    return passed >= 1500 ? 0 : 1;
}

// this machine joined a running match and is past the first late-join steps
extern "C" U3X_FN int u3x_net_late_joining(uintptr_t base) {
    const uintptr_t session = base + g40b::MATCH_SESSION;
    if (at<uint64_t>(session + 0x18) == 0) return 0;
    if (at<uint32_t>(session + 0x12e4) == at<uint32_t>(session + 0x12e8)) return 0;
    return at<int32_t>(base + g40b::LATE_JOIN_STATUS) > 3 ? 1 : 0;
}

// multiplayer is active and the current net game is a co-op type
extern "C" U3X_FN int u3x_net_coop_mode(uintptr_t base, void *s) {
    if (at<uint8_t>(base + g40b::MP_ACTIVE) == 0) return 0;
    return u3x_type_is_coop(base, u3x_netgame_type(base, s));
}
