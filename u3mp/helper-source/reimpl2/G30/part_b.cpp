// G30 part B: one local user's match at the end of a multiplayer match: the counters of the multiplayer record,
// the weapon statistics block, the leaderboard blob and submits. Written from spec G30_post_match.md.

extern "C" {
// the helper's C part
uint8_t *u3h_lg_profile(uintptr_t base, uint32_t user);
uint8_t *u3h_lg_rec(uintptr_t base, void *s, uint8_t *profile);
// other groups
int u3x_lb_off(void);
int u3x_lb_submit(uintptr_t base, void *s, uint32_t board, int64_t score, const uint8_t *blob);
// part A of this group
int u3x_pm_coop(uintptr_t base, void *s);
int u3x_pm_ranked(uintptr_t base, void *s);
// this part
void u3x_pm_user(uintptr_t base, void *s, uint32_t u);
void u3x_pm_weapon_stats(uintptr_t base);
void u3x_pm_lb_submits(uintptr_t base, void *s, uint32_t u);
}

// The leaderboard blob of local user u and the scores of the kind of match.
extern "C" U3X_FN void u3x_pm_lb_submits(uintptr_t base, void *s, uint32_t u) {
    uint8_t *profile = u3h_lg_profile(base, u);
    const uint8_t *r = u3h_lg_rec(base, s, profile);
    uint32_t words[16];   // the 0x40-byte blob
    for (uint32_t i = 0; i < 16; i++) words[i] = 0;
    words[0] = game_call<uint32_t>(base + 0x781ea0, profile);   // rank word
    words[1] = rd<uint32_t>(r, 0x1f30) + rd<uint32_t>(r, 0x1f28);
    words[2] = rd<uint32_t>(r, 0x1c58);
    words[3] = rd<uint32_t>(r, 0x1f24);
    words[4] = rd<uint32_t>(r, 0x1eac);
    const uint8_t *blob = reinterpret_cast<const uint8_t *>(words);

    if (!u3x_lb_off()) {
        if (u3x_pm_coop(base, s)) {   // type 0x12 counts as co-op here
            u3x_lb_submit(base, s, 0x517, rd<int32_t>(r, 0x1f2c), blob);
            u3x_lb_submit(base, s, 0x515, rd<int32_t>(r, 0x1f38), blob);
        } else if (u3x_pm_ranked(base, s)) {
            u3x_lb_submit(base, s, 0x514, rd<int32_t>(r, 0x1c54), blob);
            u3x_lb_submit(base, s, 0x515, rd<int32_t>(r, 0x1f38), blob);
            u3x_lb_submit(base, s, 0x516, rd<int32_t>(r, 0x1f34), blob);
        }
    }
    ext_ea()[60] += 1;   // submit rounds
}
