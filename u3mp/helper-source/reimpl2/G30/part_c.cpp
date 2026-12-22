// G30 part C: the post-match handler (u3x_pm119) and the search re-arm (u3x_n13_rearm).
// Written from spec G30_post_match.md.

extern "C" {
// the C part
uint32_t *u3h_m03(void);
void u3h_n09_reset(uintptr_t base);      // new export (integrator)
void u3h_n02_arm(uint32_t now);          // new export (integrator)
// other groups
int u3x_match_stats_shown(uintptr_t base, uint32_t mode, int flag);
// parts A and B of this group
void u3x_pm_pg_clear(uintptr_t base);
void u3x_pm_pg_push(uintptr_t base, uint32_t id);
// this part
void u3x_pm119(uintptr_t base, void *s, uint8_t *param);
void u3x_n13_rearm(uintptr_t base, void *s);
}

namespace g30c {

// game objects (image offsets)
constexpr uintptr_t NGM = 0x17cb060, MS = 0x17d6420;
constexpr uintptr_t CLOCK = 0x17b4ba4;
constexpr uintptr_t MATCH_MODE = NGM + 0x680c;     // u32
constexpr uintptr_t NET_STATE = 0x1b68810;         // u32 state, u32 clock of its last change at +4

// session fields
constexpr uintptr_t S_ABORTED = 0x1339;

// page ids
constexpr uint32_t PG_ROOT = 0x37656388u, PG_MULTIPLAYER = 0x53cbb5f2u;
constexpr uint32_t PG_MATCHMAKING = 0xe35f0f1au, PG_MATCH_STATS = 0x0c3a3716u;
constexpr uint32_t SHOW_PAGE_ARG = 0x5ef96af1u;

[[gnu::always_inline]] inline uint32_t clock_now(uintptr_t base) { return static_cast<uint32_t>(at<int32_t>(base + CLOCK)); }

U3X_FN void set_net_state(uintptr_t base, uint32_t state, uint32_t clock) {
    at<uint32_t>(base + NET_STATE) = state;
    at<uint32_t>(base + NET_STATE + 4) = clock;
}

// the page stack becomes root, multiplayer, `page`, and `page` is shown
U3X_FN void go_to_page(uintptr_t base, uint32_t page) {
    u3x_pm_pg_clear(base);
    u3x_pm_pg_push(base, PG_ROOT);
    u3x_pm_pg_push(base, PG_MULTIPLAYER);
    u3x_pm_pg_push(base, page);
    game_call<void>(base + 0x751aa0, page, SHOW_PAGE_ARG);
}

U3X_FN int stats_page_wanted(uintptr_t base) {
    return u3x_match_stats_shown(base, at<uint32_t>(base + MATCH_MODE), at<uint8_t>(base + MS + S_ABORTED));
}

}  // namespace g30c

// back to the matchmaking page with a new search armed
extern "C" U3X_FN void u3x_n13_rearm(uintptr_t base, void *) {
    using namespace g30c;
    go_to_page(base, PG_MATCHMAKING);
    if (stats_page_wanted(base)) u3x_pm_pg_push(base, PG_MATCH_STATS);

    at<uint8_t>(base + 0x17d7760) = 0;      // map vote: open, closed
    at<uint8_t>(base + 0x17d7761) = 0;
    u3h_n09_reset(base);                    // difficulty vote
    at<uint8_t>(base + 0x17d79e4) = 0;      // "leave Find Game" mark

    const uint32_t now = clock_now(base);
    uint32_t *standin = u3h_m03();
    standin[0] = 1;                         // armed
    standin[1] = 0;                         // not running
    u3h_n02_arm(now);
    set_net_state(base, 20, now);
}
