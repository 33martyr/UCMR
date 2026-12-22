// G42 part B: the follow camera and the per-frame camera half of the death / spectate cameras.
// Written from spec G42_death_cameras.md.

extern "C" {
// other groups, the C part and part A (declared, not written here)
int u3h_mp_code_is(uintptr_t base, uint32_t off, const char *hex12);
int u3h_np_has_effect(void *s, uint8_t *p, uint32_t h);
uint64_t u3x_call_float_arg(uintptr_t fn, uint32_t f0, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);

// this part
void u3x_follow_fx(uintptr_t base, void *s, uint8_t *p);
void u3x_follow_aim(uintptr_t base, void *s, uint8_t *p, uint8_t *q);
void u3x_follow_update(uintptr_t base, void *s, uint8_t *p);
void u3x_camera_tick(uintptr_t base, void *s, uint8_t *p, int idx);
}

namespace g42b {

// the usual function start, as the text u3h_mp_code_is compares with
U3X_RO const char usual_start[] = {'5','5','4','8','8','9','e','5','4','1','5','7','4','1','5','6','4','1','5','5','4','1','5','4', 0};

// image offsets
constexpr uint32_t FN_EFFECT_UPDATE = 0xc1ccc0;

[[gnu::always_inline]] inline bool code_ok(uintptr_t base, uint32_t off) {
    return u3h_mp_code_is(base, off, usual_start) != 0;
}

[[gnu::always_inline]] inline uint32_t *follow_counters() { return reinterpret_cast<uint32_t *>(u3h_ext() + 0x20f0); }

}  // namespace g42b

// the damage screen effect of p's screen gets its update with full health
extern "C" U3X_FN void u3x_follow_fx(uintptr_t base, void *s, uint8_t *p) {
    using namespace g42b;
    const int32_t screen = rd<int32_t>(p, 0x1e8);
    if (screen < 0 || screen > 1) return;
    uint8_t *effect = at<uint8_t *>(base + 0x16fd020 + 8 * static_cast<uintptr_t>(screen));
    if (!effect) return;
    const uint8_t *table = rd<const uint8_t *>(effect, 0);
    if (!table || rd<uintptr_t>(table, 0x28) != base + FN_EFFECT_UPDATE) return;
    if (!code_ok(base, FN_EFFECT_UPDATE)) return;

    uint32_t hurt = 0;
    const uint8_t *clock = at<const uint8_t *>(base + 0x17c3580);
    // the timer is later than the clock: a plain signed comparison, no difference formed
    if (clock && rd<int32_t>(p, 0x9a0) > rd<int32_t>(clock, 0xc)) hurt = 1;
    else if (u3h_np_has_effect(s, p, 0x116b3043u)) hurt = 1;
    else if (at<uint8_t>(base + 0x17d7b05)) hurt = 1;

    u3x_call_float_arg(base + FN_EFFECT_UPDATE, F_ONE, reinterpret_cast<uint64_t>(effect), hurt, 0, 0);
    uint32_t *fcam = follow_counters();
    fcam[0] += 1;
    fcam[1] = hurt;
}
