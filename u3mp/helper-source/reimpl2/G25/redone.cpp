// g25-coop-lists: the co-op weapon list, the co-op weapon mods list and the hunter class list.
// Appended to u3x_fixes.cpp after the kept r2_G25::g25b code; CONVENTIONS.h tools are in scope.

extern "C" {
void u3x_money_text(uintptr_t base, void *s, int32_t *ev);
int u3h_j11_rowimg(int32_t *ev, uint32_t weapon);
void u3h_lock_overlay(int32_t *ev);
void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);
int u3h_gate_closed(uintptr_t base, int32_t *ev);
void u3h_coop_mod_sound(uintptr_t base, void *s, uint32_t user, uint32_t weapon, uint8_t *mods, uint32_t n, int32_t row);
void u3h_preview_mods(uintptr_t base, uint32_t mask);
int u3h_show(uintptr_t base, void *s, uint32_t page, int silent);
int u3x_menu_back(uintptr_t base, uint8_t *m, int silent);
void u3x_menu_close(uintptr_t base, uint8_t *m);
uint8_t *u3x_coop_weapon(void *s, uint32_t i);
int32_t u3x_coop_weapon_count(void *s);
uint8_t *u3x_weapon_def(void *s, uint32_t id);
uint32_t u3x_mod_icon(void *s, uint32_t bit);
int u3x_unlock_status(uintptr_t base, void *s, uint32_t user, uint32_t id, uint32_t mod);
uint32_t u3x_unlock_icon(int status);
int32_t u3x_spoiler_rows(uintptr_t base);
int u3x_spoiler_can_pick(uintptr_t base, void *s, uint8_t *p);
int u3h_sym_ready(uintptr_t base, void *s, uint32_t id);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
uint32_t u3h_crc_sid(const char *name);
uint8_t *u3h_ext(void);
uint8_t *u3x_spoiler_entry(uintptr_t base, void *s, int32_t row, int32_t *index);   // defined at the end of this part
}

namespace g25_lists {

// ---- names and the one writable buffer

U3X_RO const char icon_check_name[] = "general/net/menu-icons/icon-check";
U3X_RO const char icon_blank_name[] = "general/net/hunter-medals/hunter-medal-blank";
U3X_RO const char icon_level_stem[] = "general/net/hunter-medals/hunter-medal-";
U3X_RO const char balance_prefix[] = "x";

U3X_BSS char balance_text[16];   // "x" + up to ten digits + NUL; outlives the request

// ---- ids, tags, image fields

constexpr uint32_t TAG_WEAPONS = 0x4c414ea6u;
constexpr uint32_t TAG_MODS = 0x4c414ea7u;
constexpr uint32_t TAG_HUNTER = 0x4c414ebfu;

constexpr uint32_t SYM_WEAPON_DEFS = 0x61d589d9u;
constexpr uint32_t SYM_COOP_WEAPONS = 0x556e3fb5u;
constexpr uint32_t SYM_CLASSES = 0x2b6127a0u;

constexpr uint32_t PAGE_COOP_MODS = 0xba7ae3b4u;
constexpr uint32_t PAGE_HUNTER_BUTTON7 = 0xf3026799u;

constexpr uint32_t SLOT_BADGE = 0xbb36238eu;
constexpr uint32_t SLOT_FIT_SECOND = 0x5454b726u;
constexpr uint32_t SLOT_FIT_FIRST = 0x5095aa91u;
constexpr uint32_t SLOT_WEAPON_NAME = 0x5d822913u;
constexpr uint32_t SLOT_MOD_ICON = 0xf5a294f3u;
constexpr uint32_t SLOT_BALANCE = 0xee5350e3u;

constexpr uint32_t CELL_WIDTH = 0x43800000u;    // 256.0
constexpr uint32_t CELL_HEIGHT = 0x43000000u;   // 128.0

constexpr uintptr_t IMG_UNLOCKS = 0x17f3068;
constexpr uintptr_t IMG_MODS_CURSOR = 0x1b6ae68;
constexpr uintptr_t IMG_PROFILES = 0x17dd610;
constexpr uintptr_t IMG_CHOSEN_WEAPON = 0x17d9998;
constexpr uintptr_t IMG_MENU_USER = 0x17bf714;
constexpr uintptr_t IMG_MENU_USER_FLAG = 0x17bde75;
constexpr uintptr_t IMG_SCENE = 0x17bba90;
constexpr uintptr_t IMG_BALANCES = 0x17d79f0;
constexpr uintptr_t IMG_NET_PLAYERS = 0x17cb060 + 0x370;
constexpr uintptr_t IMG_MENU_OWNER = 0x17c23a0;
constexpr uintptr_t IMG_SCREEN0_MENU = 0x16e3188;

constexpr uintptr_t FN_MOD_DESC = 0xd47570;
constexpr uintptr_t FN_MOD_NAME = 0xd47450;
constexpr uintptr_t FN_HUNTER_SOURCE = 0x76b0f0;
constexpr uintptr_t FN_MENU_BUTTON = 0x658050;
constexpr uintptr_t FN_PREVIEW_WEAPON = 0x5b3e40;

// request words
constexpr int W_OP = 0, W_ROW = 1, W_FLAG = 0xd, W_IMAGE_SLOT = 0x14, W_TEXT_SLOT = 0x15, W_CLICK = 0x17,
              W_GRID_ROW = 0x18, W_GRID_COL = 0x19, W_CELL_W = 0x1f, W_CELL_H = 0x20;

// ---- request helpers

// true when the request's source descriptor exists and carries `tag`
U3X_FN bool has_tag(const int32_t *ev, uint32_t tag) {
    const uint8_t *desc = rd<const uint8_t *>(ev, 0x98);
    return desc != nullptr && rd<uint32_t>(desc, 0x1c) == tag;
}

U3X_FN void answer_text(int32_t *ev, const char *text) {
    *reinterpret_cast<const char **>(reinterpret_cast<uint8_t *>(ev) + 0x40) = text;
}

U3X_FN void *native(void *s, int k) { return rd<void *>(s, 768 + 8 * static_cast<uintptr_t>(k)); }

// icon id of a name stored in an U3X_RO array
U3X_FN uint32_t icon_of(const char *name) { return u3h_crc_sid(name); }

// icon id of the class level picture for level 0..10
U3X_FN uint32_t level_icon(uint32_t level) {
    char name[48];
    int n = 0;
    while (icon_level_stem[n]) { name[n] = icon_level_stem[n]; ++n; }
    if (level >= 10) { name[n++] = static_cast<char>('0' + level / 10); }
    name[n++] = static_cast<char>('0' + level % 10);
    name[n] = 0;
    return u3h_crc_sid(name);
}

// ---- the menu user of the co-op lists and its profile

U3X_FN uint32_t menu_user(uintptr_t base) {
    return at<uint8_t>(base + IMG_MENU_USER_FLAG) != 0 ? 1u : at<uint32_t>(base + IMG_MENU_USER);
}

U3X_FN uint8_t *menu_profile(uintptr_t base) {
    const uint32_t who = menu_user(base);
    uint8_t *profiles = at<uint8_t *>(base + IMG_PROFILES);
    if (who >= 4 || profiles == nullptr) return nullptr;
    return profiles + 0x7b00u * static_cast<uintptr_t>(who);
}

U3X_FN uint8_t *mask_byte(uint8_t *profile, intptr_t weapon_index) { return profile + 0x1534 + weapon_index; }

U3X_FN bool coop_symbols_ready(uintptr_t base, void *s) {
    return u3h_sym_ready(base, s, SYM_WEAPON_DEFS) != 0 && u3h_sym_ready(base, s, SYM_COOP_WEAPONS) != 0;
}

U3X_FN uint8_t *weapon_of_row(void *s, int32_t row) {
    return row < 0 ? nullptr : u3x_coop_weapon(s, static_cast<uint32_t>(row));
}

// ---- weapon list

// the mod row of the `wanted`-th (1 or 2) fitted mod of a co-op weapon (only its first 8 rows can be fitted);
// -1 when there is none
U3X_FN int32_t fitted_mod_row(const uint8_t *weapon, uint32_t mask, uint32_t wanted) {
    uint32_t rows = rd<uint32_t>(weapon, 0x10);
    if (rows > 8) rows = 8;
    uint32_t seen = 0;
    for (uint32_t k = 0; k < rows; ++k) {
        if (((mask >> k) & 1) && ++seen == wanted) return static_cast<int32_t>(k);
    }
    return -1;
}

U3X_FN void weapon_picture(uintptr_t base, int32_t *ev, void *s) {
    const int32_t row = ev[W_ROW];
    const uint32_t slot = static_cast<uint32_t>(ev[W_IMAGE_SLOT]);
    uint8_t *weapon = weapon_of_row(s, row);
    if (weapon == nullptr) return;
    const uint32_t id = rd<uint32_t>(weapon, 0);
    if (slot == SLOT_BADGE) {
        auto fresh = reinterpret_cast<uint64_t (*)(uintptr_t, uint32_t, uint32_t)>(native(s, 37));
        if (fresh != nullptr && (fresh(base + IMG_UNLOCKS, menu_user(base) & 3, id) & 0xff) != 0) u3h_lock_overlay(ev);
    } else if (slot == SLOT_FIT_FIRST || slot == SLOT_FIT_SECOND) {
        uint8_t *profile = menu_profile(base);
        const uint8_t *mods = rd<const uint8_t *>(weapon, 8);
        if (profile == nullptr || mods == nullptr) return;
        const int32_t k = fitted_mod_row(weapon, *mask_byte(profile, row), slot == SLOT_FIT_FIRST ? 1 : 2);
        if (k >= 0) u3h_set_icon(base, ev, u3x_mod_icon(s, rd<uint32_t>(mods, 0x14 * static_cast<uintptr_t>(k))));
    } else if (slot == 0) {
        u3h_j11_rowimg(ev, id);
    }
}

U3X_FN void weapon_click(uintptr_t base, int32_t *ev, void *s) {
    at<int32_t>(base + IMG_CHOSEN_WEAPON) = ev[W_CLICK];
    game_call<void>(base + FN_PREVIEW_WEAPON, reinterpret_cast<void *>(base + IMG_SCENE), 0, 0, 1);
    at<int32_t>(base + IMG_MODS_CURSOR) = 0;
    if (rd<void *>(s, 648) != nullptr) u3h_show(base, s, PAGE_COOP_MODS, 0);
}

U3X_FN void weapon_list_request(uintptr_t base, int32_t *ev, void *s) {
    switch (ev[W_OP]) {
    case 0x16: weapon_click(base, ev, s); break;
    case 0x11: ev[W_ROW] = 4; break;
    case 12:
        if (!(ext_ea()[0] & 0x20)) {
            ev[W_CELL_H] = static_cast<int32_t>(CELL_HEIGHT);
            ev[W_CELL_W] = static_cast<int32_t>(CELL_WIDTH);
        }
        break;
    case 10: *reinterpret_cast<int32_t *>(static_cast<uint8_t *>(s) + 0x3900) = ev[W_ROW]; break;
    case 6: ev[W_ROW] = static_cast<int32_t>(static_cast<uint32_t>(u3x_coop_weapon_count(s)) - 1u); break;
    case 5: ev[W_ROW] = rd<int32_t>(s, 0x3900); break;
    case 4: weapon_picture(base, ev, s); break;
    case 2:
        if (ev[W_TEXT_SLOT] == 0) {
            uint8_t *weapon = weapon_of_row(s, ev[W_ROW]);
            uint8_t *def = weapon != nullptr ? u3x_weapon_def(s, rd<uint32_t>(weapon, 0)) : nullptr;
            if (def != nullptr) answer_text(ev, u3h_text(base, s, rd<uint32_t>(def, 4)));
        }
        break;
    default: break;
    }
}

// ---- mods list

struct ModsView {
    uintptr_t base;
    void *s;
    uint32_t user;        // menu user & 3
    uint32_t weapon;      // weapon id
    uint32_t n;           // mod row count
    uint8_t *mods;        // mod rows (0x14 bytes each), may be null
    uint8_t *mask;        // fitted-mod mask byte of the chosen weapon, null without a profile
};

U3X_FN bool mod_row_exists(const ModsView &v, int32_t row) {
    return row >= 0 && static_cast<uint32_t>(row) < v.n && v.mods != nullptr;
}

U3X_FN uint32_t mod_row_bit(const ModsView &v, int32_t row) {
    if (!mod_row_exists(v, row)) return 0;
    return rd<uint32_t>(v.mods, 0x14 * static_cast<uintptr_t>(static_cast<uint32_t>(row)));
}

U3X_FN int mod_state(const ModsView &v, uint32_t bit) { return u3x_unlock_status(v.base, v.s, v.user, v.weapon, bit); }

U3X_FN void mods_text(const ModsView &v, int32_t *ev) {
    const uint32_t slot = static_cast<uint32_t>(ev[W_TEXT_SLOT]);
    if (slot == SLOT_WEAPON_NAME) {
        uint8_t *def = u3x_weapon_def(v.s, v.weapon);
        if (def != nullptr) answer_text(ev, u3h_text(v.base, v.s, rd<uint32_t>(def, 4)));
        return;
    }
    const uint32_t bit = mod_row_bit(v, ev[W_ROW]);
    if (bit == 0) return;
    if (slot == 8) {
        const int st = mod_state(v, bit);
        if (st == 1 || st == 2) u3x_money_text(v.base, v.s, ev);
    } else if (slot == 3) {
        answer_text(ev, u3h_text(v.base, v.s, game_call<uint32_t>(v.base + FN_MOD_DESC, static_cast<int32_t>(bit))));
    } else if (slot == 1) {
        auto how = reinterpret_cast<const char *(*)(uint32_t, uint32_t)>(native(v.s, 26));
        if (how != nullptr && mod_state(v, bit) != 0) answer_text(ev, how(v.weapon, bit));
    } else if (slot == 0) {
        answer_text(ev, u3h_text(v.base, v.s, game_call<uint32_t>(v.base + FN_MOD_NAME, static_cast<int32_t>(bit))));
    }
}

U3X_FN void mods_picture(const ModsView &v, int32_t *ev) {
    const int32_t row = ev[W_ROW];
    const uint32_t bit = mod_row_bit(v, row);
    if (bit == 0) return;
    const uint32_t slot = static_cast<uint32_t>(ev[W_IMAGE_SLOT]);
    if (slot == 0) {
        auto fresh = reinterpret_cast<uint64_t (*)(uintptr_t, uint32_t, uint32_t, uint32_t)>(native(v.s, 36));
        if (fresh != nullptr && (fresh(v.base + IMG_UNLOCKS, v.user, v.weapon, bit) & 0xff) != 0) {
            u3h_lock_overlay(ev);
            return;
        }
        const int st = mod_state(v, bit);
        if (st >= 1 && st <= 3) {
            u3h_set_icon(v.base, ev, u3x_unlock_icon(st));
        } else if (st == 0 && v.mask != nullptr && ((static_cast<uint32_t>(*v.mask) >> (row & 31)) & 1)) {
            u3h_set_icon(v.base, ev, icon_of(icon_check_name));
        }
    } else if (slot == SLOT_MOD_ICON) {
        u3h_set_icon(v.base, ev, u3x_mod_icon(v.s, bit));
    }
}

// click: sound first, then (owned mod) flip its fitted bit and rebuild the preview
U3X_FN void mods_click(const ModsView &v, int32_t *ev) {
    const int32_t c = ev[W_CLICK];
    u3h_coop_mod_sound(v.base, v.s, v.user, v.weapon, v.mods, v.n, c);
    if (v.mask == nullptr || !mod_row_exists(v, c)) return;
    if (mod_state(v, mod_row_bit(v, c)) == 0) *v.mask = static_cast<uint8_t>(*v.mask ^ (1u << (c & 7)));
    u3h_preview_mods(v.base, *v.mask);
}

// selection changed: mark the selected mod as seen and show the fitted mods on the preview gun
U3X_FN void mods_focus(const ModsView &v) {
    const int32_t sel = at<int32_t>(v.base + IMG_MODS_CURSOR);
    auto seen = reinterpret_cast<void (*)(uintptr_t, uint32_t, uint32_t, uint32_t)>(native(v.s, 32));
    if (mod_row_exists(v, sel) && seen != nullptr) seen(v.base + IMG_UNLOCKS, v.user, v.weapon, mod_row_bit(v, sel));
    if (v.mask != nullptr) u3h_preview_mods(v.base, *v.mask);
}

U3X_FN void mods_request(const ModsView &v, int32_t *ev) {
    switch (ev[W_OP]) {
    case 0x16: mods_click(v, ev); break;
    case 10: at<int32_t>(v.base + IMG_MODS_CURSOR) = ev[W_ROW]; break;
    case 9: mods_focus(v); break;
    case 6: ev[W_ROW] = static_cast<int32_t>(v.n - 1u); break;
    case 5: ev[W_ROW] = at<int32_t>(v.base + IMG_MODS_CURSOR); break;
    case 4: mods_picture(v, ev); break;
    case 2: mods_text(v, ev); break;
    default: break;
    }
}

// ---- hunter class list

U3X_FN uint32_t hunter_user(uintptr_t base) { return at<uint32_t>(base + IMG_MENU_OWNER) & 3; }

U3X_FN uint32_t hunter_balance(uintptr_t base, uint32_t u) { return at<uint32_t>(base + IMG_BALANCES + 0x30 * u); }

U3X_FN int32_t *hunter_selection(uint32_t u) { return reinterpret_cast<int32_t *>(u3h_ext() + 0x180 + 4 * u); }

U3X_FN uint8_t *hunter_switch(uint32_t u) { return u3h_ext() + 0x190 + u; }

// writes "x<balance>" into the helper's buffer and returns it
U3X_FN const char *balance_line(uint32_t value) {
    char digits[10];
    int k = 0;
    do { digits[k++] = static_cast<char>('0' + value % 10); value /= 10; } while (value != 0);
    int n = 0;
    for (int i = 0; balance_prefix[i]; ++i) balance_text[n++] = balance_prefix[i];
    while (k) balance_text[n++] = digits[--k];
    balance_text[n] = 0;
    return balance_text;
}

U3X_FN void hunter_buttons(uintptr_t base, void *s, uint32_t u) {
    uint8_t *menu = at<uint8_t *>(base + IMG_SCREEN0_MENU);
    if (menu == nullptr || !r2_G25::g25b::code_is(base + FN_MENU_BUTTON, r2_G25::g25b::code_menu_input)) return;
    const uint32_t fired = static_cast<uint32_t>(game_call<int32_t>(base + FN_MENU_BUTTON, static_cast<void *>(menu), 1, 0));
    if (fired == 0xc) {
        uint8_t *sw = hunter_switch(u);
        *sw = static_cast<uint8_t>(*sw ^ 1);
    } else if (fired == 7) {
        u3h_show(base, s, PAGE_HUNTER_BUTTON7, 0);
    }
}

U3X_FN void hunter_pick(uintptr_t base, void *s, int32_t *ev, uint32_t u) {
    uint8_t *player = at<uint8_t *>(base + IMG_NET_PLAYERS + 8 * static_cast<uintptr_t>(u));
    if (player == nullptr || u3x_spoiler_can_pick(base, s, player) != 1) return;
    int32_t position = 0;
    uint8_t *cls = u3x_spoiler_entry(base, s, ev[W_CLICK], &position);
    if (cls == nullptr || rd<uint32_t>(cls, 0x1c) > hunter_balance(base, u)) return;
    uint8_t *ext = u3h_ext();
    *reinterpret_cast<uint32_t *>(ext + 0x124) = static_cast<uint32_t>(position);
    *reinterpret_cast<uint32_t *>(ext + 0x120) += 1;
    *reinterpret_cast<int32_t *>(player + 0x608) = position;
    player[0x60c] = 1;
    uint8_t *menu = at<uint8_t *>(base + IMG_SCREEN0_MENU);
    u3x_menu_back(base, menu, 0);
    u3x_menu_close(base, menu);
}

U3X_FN void hunter_request(uintptr_t base, int32_t *ev, void *s) {
    const uint32_t u = hunter_user(base);
    switch (ev[W_OP]) {
    case 0x18: ev[W_ROW] = 1; break;
    case 0x17:
        if (ev[W_FLAG] != 0) *hunter_selection(u) = 0;
        break;
    case 0x16: hunter_pick(base, s, ev, u); break;
    case 0x15: {
        int32_t answer = 0;
        if (*hunter_switch(u) == 0) {
            uint8_t *cls = u3x_spoiler_entry(base, s, ev[W_CLICK], nullptr);
            answer = cls != nullptr && rd<uint32_t>(cls, 0x1c) <= hunter_balance(base, u) ? 1 : 0;
        }
        ev[W_ROW] = answer;
        break;
    }
    case 0x11: ev[W_ROW] = 3; break;
    case 0xe:
        if (ev[W_GRID_COL] == 2) {
            uint8_t *cls = u3x_spoiler_entry(base, s, ev[W_GRID_ROW], nullptr);
            if (cls != nullptr && rd<uint32_t>(cls, 0x1c) <= 10) u3h_set_icon(base, ev, level_icon(rd<uint32_t>(cls, 0x1c)));
        }
        break;
    case 10: *hunter_selection(u) = ev[W_ROW]; break;
    case 9: hunter_buttons(base, s, u); break;
    case 6: ev[W_ROW] = static_cast<int32_t>(static_cast<uint32_t>(u3x_spoiler_rows(base)) - 1u); break;
    case 5: ev[W_ROW] = *hunter_selection(u); break;
    case 4:
        if (static_cast<uint32_t>(ev[W_IMAGE_SLOT]) == SLOT_BALANCE) u3h_set_icon(base, ev, icon_of(icon_blank_name));
        break;
    case 2: {
        const uint32_t slot = static_cast<uint32_t>(ev[W_TEXT_SLOT]);
        if (slot == SLOT_BALANCE) {
            answer_text(ev, balance_line(hunter_balance(base, u)));
        } else if (slot == 0) {
            uint8_t *cls = u3x_spoiler_entry(base, s, ev[W_ROW], nullptr);
            if (cls != nullptr) answer_text(ev, u3h_text(base, s, rd<uint32_t>(cls, 4)));
        }
        break;
    }
    default: break;
    }
}

}  // namespace g25_lists

// ---- entry points

extern "C" U3X_FN uint8_t *u3x_spoiler_entry(uintptr_t base, void *s, int32_t row, int32_t *index) {
    const uint8_t *round = r2_G25::g25b::round_classes(base);
    if (round == nullptr || row < 0 || row >= rd<int32_t>(round, 0)) return nullptr;
    const uint32_t *ids = rd<const uint32_t *>(round, 8);
    auto symbol = reinterpret_cast<uint8_t *(*)(uint32_t)>(g25_lists::native(s, 13));
    if (ids == nullptr || symbol == nullptr) return nullptr;
    const uint8_t *table = symbol(g25_lists::SYM_CLASSES);
    if (table == nullptr) return nullptr;
    const int32_t count = rd<int32_t>(table, 0);
    uint8_t *records = rd<uint8_t *>(table, 8);
    if (records == nullptr) return nullptr;
    const uint32_t wanted = ids[row];
    for (int32_t i = 0; i < count; ++i) {
        uint8_t *rec = records + 0x28 * static_cast<uintptr_t>(i);
        if (rd<uint32_t>(rec, 0) != wanted) continue;
        if (index != nullptr) *index = i;
        return rec;
    }
    return nullptr;
}

namespace g25_lists {

// the bodies of the three list sources (the entry points below only forward, so no name of this part is looked up
// at file scope, where other parts of u3x_fixes.cpp may use the same names)

U3X_FN int hunter_source(uintptr_t base, int32_t *ev, void *s) {
    if (!has_tag(ev, TAG_HUNTER)) return 0;
    if (u3h_gate_closed(base, ev) != 0) return 1;
    *reinterpret_cast<uint32_t *>(u3h_ext() + 0x11c) += 1;
    if (ev[W_OP] == 1) {
        if (r2_G25::g25b::code_is(base + FN_HUNTER_SOURCE, r2_G25::g25b::code_game_source))
            game_call<void>(base + FN_HUNTER_SOURCE, ev);
        return 1;
    }
    if (u3h_sym_ready(base, s, SYM_CLASSES) != 0) hunter_request(base, ev, s);
    return 1;
}

U3X_FN int mods_source(uintptr_t base, int32_t *ev, void *s) {
    if (!has_tag(ev, TAG_MODS)) return 0;
    if (u3h_gate_closed(base, ev) != 0) return 1;
    *reinterpret_cast<uint64_t *>(static_cast<uint8_t *>(s) + 760) = base;
    const uint32_t chosen = at<uint32_t>(base + IMG_CHOSEN_WEAPON);
    uint8_t *weapon = coop_symbols_ready(base, s) ? u3x_coop_weapon(s, chosen) : nullptr;
    if (weapon == nullptr) {
        if (ev[W_OP] == 6) ev[W_ROW] = -1;
        return 1;
    }
    uint8_t *profile = menu_profile(base);
    const ModsView v{base, s, menu_user(base) & 3, rd<uint32_t>(weapon, 0), rd<uint32_t>(weapon, 0x10),
                     rd<uint8_t *>(weapon, 8), profile != nullptr ? mask_byte(profile, chosen) : nullptr};
    mods_request(v, ev);
    return 1;
}

U3X_FN int weapon_source(uintptr_t base, int32_t *ev, void *s) {
    if (!has_tag(ev, TAG_WEAPONS)) return 0;
    if (u3h_gate_closed(base, ev) != 0) return 1;
    *reinterpret_cast<uint64_t *>(static_cast<uint8_t *>(s) + 760) = base;
    if (!coop_symbols_ready(base, s)) {
        if (ev[W_OP] == 6) ev[W_ROW] = -1;
        return 1;
    }
    weapon_list_request(base, ev, s);
    return 1;
}

}  // namespace g25_lists

extern "C" U3X_FN int u3x_spoiler_list(uintptr_t base, int32_t *ev, void *s) {
    return g25_lists::hunter_source(base, ev, s);
}

extern "C" U3X_FN int u3x_coop_mods(uintptr_t base, int32_t *ev, void *s) {
    return g25_lists::mods_source(base, ev, s);
}

extern "C" U3X_FN int u3x_coop_weapon_source(uintptr_t base, int32_t *ev, void *s) {
    return g25_lists::weapon_source(base, ev, s);
}
