// G48 part A: the per-player, per-screen "spotted" flags (Spotter booster), by the spec G48_player_state.md
// (the kept functions).

extern "C" uint8_t *u3h_ext(void);
extern "C" uint8_t *u3h_spot_flags(void);

extern "C" void u3x_spotter(uintptr_t base, void *s, uint8_t *spotter);
extern "C" void u3x_spot_clear(uintptr_t base, uint8_t *np);
extern "C" uint8_t u3x_spot_flag(uintptr_t base, uint8_t *np);
extern "C" void u3x_spot_read(uintptr_t base, uint8_t *np);

namespace g48a {

constexpr uintptr_t MANAGER = 0x17cb060;          // the net game manager
constexpr uintptr_t RECORDS = 0x390;              // manager: the ten net player records
constexpr uintptr_t RECORD_SIZE = 0x9c0;
constexpr int RECORD_COUNT = 10;
constexpr uintptr_t HUD_DRAWN = 0x1806480;

// the first 12 code bytes the two game functions must start with
U3X_RO const uint8_t value_fn_code[12] = {0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54};
U3X_RO const uint8_t booster_fn_code[12] = {0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53, 0x49};

[[gnu::always_inline]] inline uint32_t *ec() { return reinterpret_cast<uint32_t *>(u3h_ext() + 0x4450); }

[[gnu::always_inline]] inline uint8_t *record(uintptr_t base, int i) {
    return reinterpret_cast<uint8_t *>(base + MANAGER + RECORDS + RECORD_SIZE * static_cast<uintptr_t>(i));
}

// the slot number of a net player record, or -1 when the address is not one of the ten records
[[gnu::always_inline]] inline int slot_of(uintptr_t base, const uint8_t *np) {
    const uintptr_t first = base + MANAGER + RECORDS;
    const uintptr_t a = reinterpret_cast<uintptr_t>(np);
    if (a < first) return -1;
    const uintptr_t d = a - first;
    if (d % RECORD_SIZE != 0 || d / RECORD_SIZE >= static_cast<uintptr_t>(RECORD_COUNT)) return -1;
    return static_cast<int>(d / RECORD_SIZE);
}

}  // namespace g48a

// clears second-screen flags: the one of `np`, or (null) of every record that is not leaving
U3X_FN void u3x_spot_clear(uintptr_t base, uint8_t *np) {
    using namespace g48a;
    uint8_t *const second = u3h_spot_flags();
    if (np) {
        const int i = slot_of(base, np);
        if (i >= 0) second[i] = 0;
        return;
    }
    for (int i = 0; i < RECORD_COUNT; i++)
        if (rd<uint8_t>(record(base, i), 0x5e4) == 0) second[i] = 0;
}

// the spotted flag of `np` for the screen being drawn
U3X_FN uint8_t u3x_spot_flag(uintptr_t base, uint8_t *np) {
    using namespace g48a;
    const uint8_t *const hud = at<const uint8_t *>(base + HUD_DRAWN);
    if ((ec()[0] & 0x80u) == 0 && hud && rd<int32_t>(hud, 0x1d0) == 1) {
        ec()[53] += 1;
        const int i = slot_of(base, np);
        if (i >= 0) return u3h_spot_flags()[i];
    }
    return rd<uint8_t>(np, 0x9b1);
}

// stores that flag for the hook stub
U3X_FN void u3x_spot_read(uintptr_t base, uint8_t *np) {
    using namespace g48a;
    const uint32_t v = np ? u3x_spot_flag(base, np) : 0u;
    ec()[54] = v;
}
