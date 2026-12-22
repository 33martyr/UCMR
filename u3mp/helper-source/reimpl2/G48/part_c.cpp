// G48 part C: filling the player state message (spec G48_player_state.md).
// Written from the behaviour description only.

// ---- functions of other groups and of the C part
extern "C" uint8_t *u3h_np_by_id(uintptr_t base, uint32_t id);

// ---- this part's entry points
extern "C" uint32_t u3x_player_fill(uintptr_t base, void *s, uint8_t *msg, uint8_t *pl);
extern "C" void u3x_weapons_fill(uintptr_t base, uint8_t *msg, uint8_t *pl);
extern "C" uint32_t u3x_weapon_item(uintptr_t base, uint32_t id);
extern "C" uint32_t u3x_weapon_fixed_id(uintptr_t base, uint32_t index);
extern "C" uint32_t u3x_weapon_mode_119(uint32_t mode);
extern "C" int u3x_has_eff(uint8_t *c, uint32_t sid);
extern "C" uint8_t *u3x_char_np(uintptr_t base, uint8_t *c);

namespace g48c {

// image offsets
constexpr uintptr_t IMG_LOCAL_NP = 0x17cb3d0;      // manager + 0x370: local net player record of screen 0, 1
constexpr uintptr_t IMG_NET_ACTIVE = 0x17d5c61;    // u8: multiplayer active
constexpr uintptr_t IMG_FIXED_WEAPONS = 0x13a6170; // 19 u32: fixed weapon ids, numbers 0..18
constexpr uintptr_t FN_SCRIPT_SYMBOL = 0x11f2e30;

// ids and numbers
constexpr uint32_t WEAPON_NUMBER_19 = 0x2daa4324;  // the one fixed weapon PS3 1.19 added (number 19)
constexpr uint32_t IMAGE_WEAPON_COUNT = 19;        // numbers held by the image
constexpr uint32_t FIXED_WEAPON_COUNT = 20;        // first number of the extra list
constexpr uint32_t SYM_EXTRA_WEAPONS = 0x9e354807;
constexpr uint32_t CLASS_LOCAL_PLAYER = 0xa5a63e9b;
constexpr uint32_t CLASS_NET_CHARACTER = 0xf2c86c22;

// the local net player record of a screen, null for a screen other than 0 and 1
[[gnu::always_inline]] inline uint8_t *local_np(uintptr_t base, int32_t screen) {
    if (screen != 0 && screen != 1) return nullptr;
    return at<uint8_t *>(base + IMG_LOCAL_NP + 8u * static_cast<uint32_t>(screen));
}

}  // namespace g48c

// 1 when the character's current effect record has id sid
extern "C" U3X_FN int u3x_has_eff(uint8_t *c, uint32_t sid) {
    const uint8_t *const *slot = rd<const uint8_t *const *>(c, 0x80);
    if (!slot) return 0;
    const uint8_t *entry = *slot;
    if (!entry) return 0;
    const uint8_t *record = rd<const uint8_t *>(entry, 0x10);
    return rd<uint32_t>(record, 0x18) == sid ? 1 : 0;
}

// the net player record behind a character
extern "C" U3X_FN uint8_t *u3x_char_np(uintptr_t base, uint8_t *c) {
    if (!c || at<uint8_t>(base + g48c::IMG_NET_ACTIVE) == 0) return nullptr;
    const uint32_t cls = rd<uint32_t>(c, 0x30);
    if (cls == g48c::CLASS_LOCAL_PLAYER) return g48c::local_np(base, rd<int32_t>(c, 0x1c68));
    if (cls == g48c::CLASS_NET_CHARACTER) {
        const uint32_t id = rd<uint32_t>(c, 0x3f8);
        return id ? u3h_np_by_id(base, id) : nullptr;
    }
    return nullptr;
}

// the game's weapon mode in 1.19's numbering
extern "C" U3X_FN uint32_t u3x_weapon_mode_119(uint32_t mode) {
    if (mode == 0) return 0;
    if (mode == 1) return 1;
    if (mode == 5) return 3;
    return 4;
}

// the weapon id of fixed number index
extern "C" U3X_FN uint32_t u3x_weapon_fixed_id(uintptr_t base, uint32_t index) {
    if (index < g48c::IMAGE_WEAPON_COUNT) return at<uint32_t>(base + g48c::IMG_FIXED_WEAPONS + 4u * index);
    if (index == g48c::IMAGE_WEAPON_COUNT) return g48c::WEAPON_NUMBER_19;
    return 0;
}

// the wire number of a weapon id: fixed numbers first, then the script's extra list
extern "C" U3X_FN uint32_t u3x_weapon_item(uintptr_t base, uint32_t id) {
    for (uint32_t n = 0; n < g48c::FIXED_WEAPON_COUNT; n++)
        if (u3x_weapon_fixed_id(base, n) == id) return n;
    const uint8_t *extra = game_call<const uint8_t *, uint32_t>(base + g48c::FN_SCRIPT_SYMBOL, g48c::SYM_EXTRA_WEAPONS);
    if (!extra) return 0;
    const int32_t count = rd<int32_t>(extra, 0);
    const uint32_t *ids = rd<const uint32_t *>(extra, 8);
    if (!ids) return 0;
    for (int32_t k = 0; k < count; k++)
        if (ids[k] == id) return g48c::FIXED_WEAPON_COUNT + static_cast<uint32_t>(k);
    return 0;
}
