// G45 part B: medal conditions over the kill history (players and teams).
// Written from spec/G45_medal_conditions.md.

extern "C" {
void u3h_kr_stat(uintptr_t base, void *s, uint32_t id, uint32_t amount, uint8_t *np);
uint32_t u3x_net_player_id(const uint8_t *np);
int u3x_net_player_in_game(const uint8_t *np);

void u3x_kr_379ed8(uintptr_t base, void *s, uint8_t *S);
void u3x_kr_379ff0(uintptr_t base, void *s, uint8_t *S, uint8_t *knp);
void u3x_kr_379430(uintptr_t base, void *s, uint8_t *S, uint8_t *knp);
void u3x_kr_3791ec(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *vnp, uint8_t *info);
void u3x_kr_37a914(uintptr_t base, void *s, uint8_t *S, uint8_t *knp);
void u3x_kr_37a16c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp);
void u3x_kr_37a32c(uintptr_t base, void *s, uint8_t *S, uint8_t *knp, uint8_t *info);
int u3x_kr_3590b0(uintptr_t base, uint8_t *np);
}

namespace g45b {

// stat event id
constexpr uint32_t EV_FLAGGED_KILLS = 0x8d70ef29u;      // flagged kills

constexpr uint32_t EFFECT_UP = 0xc054e78bu;

// image offsets
constexpr uintptr_t FN_HAS_EFFECT = 0x793280;

// ---- kill history
U3X_FN static uint32_t record_count(const uint8_t *S) { return rd<uint32_t>(S, 0xe0); }
U3X_FN static const uint8_t *record(const uint8_t *S, uint32_t i) { return S + 0xe4 + 0x28 * static_cast<uintptr_t>(i); }
U3X_FN static uint32_t killer_of(const uint8_t *r) { return rd<uint16_t>(r, 2); }
U3X_FN static uint32_t victim_of(const uint8_t *r) { return rd<uint16_t>(r, 4); }
U3X_FN static bool flag_a(const uint8_t *r) { return rd<uint8_t>(r, 0x21) != 0; }

// ---- net players
U3X_FN static int32_t death_time(const uint8_t *np) { return rd<int32_t>(np, 0x39c); }
U3X_FN static int32_t spawn_time(const uint8_t *np) { return rd<int32_t>(np, 0x3a0); }

// the character handle of the player points to a live object
U3X_FN static bool character_valid(const uint8_t *np) {
    const uint8_t *const *holder = rd<const uint8_t *const *>(np, 0x10);
    const uint32_t id = rd<uint32_t>(np, 0x18);
    if (!holder || !id) return false;
    const uint8_t *object = *holder;
    return object && rd<uint32_t>(object, 0x7c) == id;
}

}  // namespace g45b

// flagged kills
extern "C" U3X_FN void u3x_kr_379430(uintptr_t base, void *s, uint8_t *S, uint8_t *knp) {
    using namespace g45b;
    const uint8_t *r0 = record(S, 0);
    const uint32_t killer = killer_of(r0);
    if (killer != (u3x_net_player_id(knp) & 0xffffu) || victim_of(r0) == killer || !flag_a(r0)) return;
    uint32_t count = 1;
    for (uint32_t i = 1; i < record_count(S); ++i) {
        const uint8_t *r = record(S, i);
        if (killer_of(r) == killer && victim_of(r) != killer && flag_a(r)) ++count;
    }
    u3h_kr_stat(base, s, EV_FLAGGED_KILLS, count, knp);
}

// player is up
extern "C" U3X_FN int u3x_kr_3590b0(uintptr_t base, uint8_t *np) {
    using namespace g45b;
    if (game_call<uint64_t, uint8_t *, uint32_t, uint32_t>(base + FN_HAS_EFFECT, np, EFFECT_UP, 0u) & 0xffu) return 1;
    if (character_valid(np) && death_time(np) <= spawn_time(np)) return 1;
    return rd<uint8_t>(np, 0x770);
}
