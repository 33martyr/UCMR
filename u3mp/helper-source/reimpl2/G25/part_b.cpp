// G25 part B: the hunter class list (list source 0xbf, the page a co-op hunter gets while dead) and its building
// blocks. Written from the behaviour description G25_coop_lists.md.

extern "C" {
// the helper's C part and other groups
int u3h_net_coop_mode(uintptr_t base, void *s);
int u3h_np_alive(void *s, uint8_t *p);
uint32_t u3h_respawn_delay(void *s, uint8_t *p);
int64_t u3h_f_ticks(uint32_t f, int64_t half);

// this part
int u3x_spoiler_list(uintptr_t base, int32_t *ev, void *s);
uint8_t *u3x_spoiler_entry(uintptr_t base, void *s, int32_t row, int32_t *index);
int32_t u3x_spoiler_rows(uintptr_t base);
int u3x_spoiler_can_pick(uintptr_t base, void *s, uint8_t *p);
}

namespace g25b {

// ---- interface facts ----
constexpr uintptr_t IMG_NET_GAME = 0x17cb060;     // net game manager
constexpr uintptr_t IMG_NET_CLOCK = 0x17b4ca4;    // s32: net clock, 300 ticks per second

constexpr uintptr_t FN_ROUND = 0x723060;          // (net game manager) -> entry of the current round

// the first 12 code bytes each of the three game functions must have (guard against another game build)
U3X_RO const uint8_t code_round[12] = {0x55, 0x48, 0x89, 0xE5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xFB, 0xBF, 0x7D};
U3X_RO const uint8_t code_game_source[12] = {0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x53, 0x48, 0x83, 0xEC};
U3X_RO const uint8_t code_menu_input[12] = {0x53, 0x48, 0x8D, 0x0D, 0x38, 0xCA, 0x15, 0x01, 0x8B, 0x99, 0x7C, 0x08};

// ---- small helpers ----

// are the 12 bytes at `code` the expected ones?
U3X_FN static bool code_is(uintptr_t code, const uint8_t *expected) {
    for (int i = 0; i < 12; ++i)
        if (at<uint8_t>(code + i) != expected[i]) return false;
    return true;
}

// the class list of the current round (s32 count at +0, pointer to u32 class ids at +8), or null
U3X_FN static uint8_t *round_classes(uintptr_t base) {
    if (!code_is(base + FN_ROUND, code_round)) return nullptr;
    uint8_t *round = game_call<uint8_t *>(base + FN_ROUND, reinterpret_cast<uint8_t *>(base + IMG_NET_GAME));
    return round ? rd<uint8_t *>(round, 0x40) : nullptr;
}

}  // namespace g25b

extern "C" {

// the number of rows = classes of the current round
U3X_FN int32_t u3x_spoiler_rows(uintptr_t base) {
    const uint8_t *round = g25b::round_classes(base);
    return round ? rd<int32_t>(round, 0) : 0;
}

// a hunter may pick while dead, past the respawn delay, with no request pending
U3X_FN int u3x_spoiler_can_pick(uintptr_t base, void *s, uint8_t *p) {
    if (!u3h_net_coop_mode(base, s)) return 0;
    if (rd<int32_t>(p, 0x21c) != 1) return 0;   // not a hunter
    if (u3h_np_alive(s, p)) return 0;
    if (rd<uint8_t>(p, 0x420)) return 0;        // respawn request pending
    if (rd<uint8_t>(p, 0x5e4)) return 0;        // leaving

    const uint32_t delay = u3h_respawn_delay(s, p);   // seconds, float pattern: must be positive and finite
    if ((delay >> 31) || !(delay & 0x7fffffffu) || ((delay >> 23) & 0xff) == 0xff) return 0;

    // time since the stamp: both s32 values widened first, so the 64-bit difference is exact
    const int64_t clock = at<int32_t>(base + g25b::IMG_NET_CLOCK);
    const int64_t stamp = rd<int32_t>(p, 0x39c);
    return u3h_f_ticks(delay, 0) < clock - stamp ? 1 : 0;
}

}  // extern "C"
