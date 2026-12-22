// G48 part B: distance, the player state message (build, fill, send, release) and the send loop, by the spec
// G48_player_state.md (the kept functions).

extern "C" uint32_t u3x_distance(const uint8_t *a, const uint8_t *b);
extern "C" void u3x_send_player_state(uintptr_t base, void *s, uint8_t *player, uint32_t mask);
extern "C" void u3x_replication(uintptr_t base, void *s, uint8_t *np, uint8_t *player);

namespace g48b {

constexpr uint32_t F_TINY = 0x00800000u;          // smallest normal float

[[gnu::always_inline]] inline uint32_t distance(const uint8_t *a, const uint8_t *b) {
    const uint32_t dx = f_sub(rd<uint32_t>(a, 0), rd<uint32_t>(b, 0));
    const uint32_t dy = f_sub(rd<uint32_t>(a, 4), rd<uint32_t>(b, 4));
    const uint32_t dz = f_sub(rd<uint32_t>(a, 8), rd<uint32_t>(b, 8));
    const uint32_t d2 = f_add(f_add(f_mul(dx, dx), f_mul(dy, dy)), f_mul(dz, dz));
    return f_less(F_TINY, d2) ? f_root(d2) : 0u;
}

}  // namespace g48b

// distance between two positions as a float pattern; 0 for NaN and tiny values
U3X_FN uint32_t u3x_distance(const uint8_t *a, const uint8_t *b) {
    return g48b::distance(a, b);
}
