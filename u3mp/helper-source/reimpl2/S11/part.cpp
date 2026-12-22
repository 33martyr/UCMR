// enter-play: closing the menu popup, the play entry of the match loading page, and re-dressing a character.
// Written from spec/S11_enter_play.md. Uses the shared tools of CONVENTIONS.h (ptr_ok, rd, game_call).

namespace mm_play {

namespace {

// menu fields
constexpr uintptr_t MN_STATE = 0x8;
constexpr uintptr_t MN_POPUP = 0x898;
constexpr uintptr_t MN_LAST_CLOSED = 0x8a0;
constexpr uintptr_t MN_PAGES = 0x8b0;
constexpr uintptr_t MN_TOP = 0xdb0;
constexpr uintptr_t MN_TIMER = 0xdb4;
constexpr uintptr_t MN_SPEED = 0xdb8;
constexpr int32_t MN_PAGE_SLOTS = 160;

constexpr uint32_t ST_IDLE = 0, ST_CLOSING = 5, ST_CLOSED = 6;

// page / character / sub-object virtual slots (byte offsets into the function table)
constexpr uintptr_t VS_SET_ACTIVE = 0x30;
constexpr uintptr_t VS_SUB_OBJECT = 0x1f8;
constexpr uintptr_t VS_MESSAGE = 0x38;
constexpr uintptr_t PAGE_ID = 0x10;

constexpr int SND_CLOSE = 0xd;
constexpr int NOTE_POPUP_CLOSED = 3;
constexpr int PHASE_BEFORE = 3, PHASE_AFTER = 0;
constexpr int FADE_COMMAND = 2;
constexpr int32_t FADE_TICKS = 150;   // half a second at 300 Hz
constexpr uint32_t DC_ARG_A = 0x9f2aeafb, DC_ARG_B = 0xd3b86d60;

using SoundFn = void (*)(int sound);
using MenuNoteFn = void (*)(void *menu, int kind, uint32_t id);

template <typename T> [[gnu::always_inline]] inline void ep_put(void *p, uintptr_t off, T v) {
    *reinterpret_cast<T *>(static_cast<uint8_t *>(p) + off) = v;
}

// address of the function in virtual slot `byte` of `obj`
[[gnu::always_inline]] inline uintptr_t ep_vslot(const void *obj, uintptr_t byte) {
    return rd<uintptr_t>(rd<const void *>(obj, 0), byte);
}

[[gnu::always_inline]] inline void ep_set_active(void *page, int on) {
    game_call<void>(ep_vslot(page, VS_SET_ACTIVE), page, on);
}

// a part name the game may be given as it is
[[gnu::always_inline]] inline bool ep_name_usable(const char *name) {
    const uintptr_t v = reinterpret_cast<uintptr_t>(name);
    return v >= 0x10000u && v < (1ull << 47) && name[0] != 0;
}

// One popup close, shared by both callers. The popup stays recorded at +0x898 (and the old last-closed at +0x8a0)
// while the game's callbacks run; the two slots change only afterwards. Last-closed and the report are always about
// the popup this close closed. Returns without any effect when no popup is open.
U3X_FN void ep_close_popup(uint8_t *menu, SoundFn sound, MenuNoteFn note) {
    void *const popup = rd<void *>(menu, MN_POPUP);
    if (!popup) return;

    game_call<void>(reinterpret_cast<uintptr_t>(sound), SND_CLOSE);
    ep_set_active(popup, 0);
    game_call<void>(reinterpret_cast<uintptr_t>(note), static_cast<void *>(menu), NOTE_POPUP_CLOSED,
                    rd<uint32_t>(popup, PAGE_ID));

    const int32_t top = rd<int32_t>(menu, MN_TOP);
    if (top >= 0 && top < MN_PAGE_SLOTS) {
        void *const page = rd<void *>(menu, MN_PAGES + static_cast<uintptr_t>(top) * 8);
        if (ptr_ok(page)) ep_set_active(page, 1);
    }

    ep_put<void *>(menu, MN_LAST_CLOSED, popup);
    ep_put<void *>(menu, MN_POPUP, nullptr);
}

// Switch a shown menu to "closing", announcing the change to its listeners before and after.
U3X_FN void ep_close_menu(uintptr_t base, uint8_t *menu) {
    const uint32_t state = rd<uint32_t>(menu, MN_STATE);
    if (state == ST_IDLE || state == ST_CLOSING || state == ST_CLOSED) return;

    alignas(16) uint8_t event[0x100];   // filled only by the game's event init
    game_call<void>(base + FN_F23970, static_cast<void *>(event), uintptr_t{0}, uintptr_t{0});
    game_call<void>(base + FN_6534E0, static_cast<void *>(menu), static_cast<void *>(event), PHASE_BEFORE);
    ep_put<uint32_t>(menu, MN_STATE, ST_CLOSING);
    ep_put<uint32_t>(menu, MN_TIMER, 0u);
    ep_put<uint32_t>(menu, MN_SPEED, F_ONE);
    game_call<void>(base + FN_6534E0, static_cast<void *>(menu), static_cast<void *>(event), PHASE_AFTER);
}

// The fade that covers the stage logout, sent to the DC object of the keyed process (when there is one).
U3X_FN void ep_fade_out_stage(uintptr_t base) {
    void *const process = u3x_dc_type_object(base, KEY);   // passed on as it is, null included
    void *const target = game_call<void *>(base + FN_125FDB0, process, DC_ARG_A, DC_ARG_B);
    if (!ptr_ok(target)) return;
    int32_t ticks = FADE_TICKS;
    game_call<void>(base + FN_1266080, target, FADE_COMMAND, &ticks, uintptr_t{0});
}

}  // namespace

U3X_FN void enter_play(uintptr_t base) {
    uint8_t *const menu = reinterpret_cast<uint8_t *>(base + MENU);
    ep_close_popup(menu, reinterpret_cast<SoundFn>(base + FN_651FA0), reinterpret_cast<MenuNoteFn>(base + FN_6531F0));
    ep_close_menu(base, menu);
    ep_fade_out_stage(base);
}

U3X_FN void redress(uintptr_t base, uint8_t *ch) {
    const char *const empty = reinterpret_cast<const char *>(base + EMPTY_TEXT);

    // what the character wears now, decided before any game call can change it
    const char *wear[PARTS];
    bool named[PARTS];
    for (int k = 0; k < PARTS; ++k) {
        const char *const n = rd<const char *>(ch, CH_PARTS + static_cast<uintptr_t>(k) * 8);
        named[k] = ep_name_usable(n);
        wear[k] = named[k] ? n : empty;
    }

    // register the real names of the plain slots, then put those slots on
    const uintptr_t name_id = rd<uintptr_t>(reinterpret_cast<const void *>(base), NAME_ID_FN);
    for (int k = 0; k < PARTS - 1; ++k)
        if (named[k]) game_call<uint32_t>(name_id, 0, wear[k], 1);
    for (int k = 0; k < PARTS - 1; ++k) game_call<void>(base + FN_SET_PART, static_cast<void *>(ch), wear[k], k);

    // the last slot rebuilds the model from all eleven
    game_call<void>(base + FN_SET_PART_REBUILD, static_cast<void *>(ch), wear[PARTS - 1], PARTS - 1);

    void *const sub = game_call<void *>(ep_vslot(ch, VS_SUB_OBJECT), static_cast<void *>(ch));
    if (ptr_ok(sub)) game_call<void>(ep_vslot(sub, VS_MESSAGE), sub, MODEL_CHANGED);

    game_call<void>(base + FN_LOOK_COLOURS, static_cast<void *>(ch));
}

}  // namespace mm_play

extern "C" U3X_FN void u3x_close_popup(uint8_t *menu, void (*sound)(int sound),
                                       void (*note)(void *menu, int kind, uint32_t id)) {
    mm_play::ep_close_popup(menu, sound, note);
}
