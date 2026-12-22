// g23-boosters: the multiplayer boosters list and its page, the booster row pictures, and the value
// queries of the competitive weapon list. Written from spec/G23_boosters.md only. Appended to u3x_fixes.cpp, so
// the shared tools of CONVENTIONS.h (U3X_FN, U3X_RO, rd, at, game_call, ext_ea, ext_eb) are in scope.

extern "C" {
int u3h_gate_closed(uintptr_t base, int32_t *ev);
int u3h_sym_ready(uintptr_t base, void *s, uint32_t id);
void u3h_j05_inc(int i);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
int u3h_publish(uintptr_t base, void *s, uint8_t *profile);
int u3h_k46_op4(uintptr_t base, void *s, int32_t *ev, uint8_t *list, uint32_t slot, uint32_t user, int32_t loadout,
                uint8_t *profile);
void u3h_k49_booster(uintptr_t base, void *s, uint8_t *list, uint32_t slot, uint32_t user, int32_t loadout,
                     uint8_t *profile, int32_t row);
int32_t u3h_icon_index(uintptr_t base, uint32_t id);
void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);
uint32_t u3h_crc_sid(const char *name);

uint8_t *u3x_booster_list(uintptr_t base, void *s);
uint8_t *u3x_booster_def(uint8_t *list, int32_t index);
int u3x_booster_unlocked(void *s, uint32_t user, uint32_t id);
uint32_t u3x_menu_user(uintptr_t base);
void u3x_icon_answer(int32_t *ev, int32_t kind, int32_t a, int32_t b, int32_t c, int32_t index);
uint32_t u3x_unlock_icon(int status);
uint32_t u3x_booster_level_mark(int level);
int u3x_comp_weapon_answer(uint32_t query, uint32_t weapon, int locked, int32_t *answer);
uint8_t *u3x_sym_table(void *s, uint32_t id);
}

namespace {
namespace boostmenu {

// ---- the helper's own texts
U3X_RO const char col_red[] = "|@Cffff0000|";     // price above the cash
U3X_RO const char col_green[] = "|@Cff7cce96|";   // price within the cash
U3X_RO const char col_cash[] = "|@Cff00ff00|";    // the cash line
U3X_RO const char no_text[] = "";
U3X_RO const char icon_check[] = "general/net/menu-icons/icon-check";
U3X_RO const char icon_fallback[] = "general/net/boosters-0/default";

// ---- image offsets
constexpr uintptr_t UNLOCKS = 0x17f3068;      // the unlock manager (natives 24, 32, 35, 36)
constexpr uintptr_t PLAYERS = 0x17c3b40;      // first argument of native 23; also paid booster word 0
constexpr uintptr_t PAID_WORDS = 0x17c3b40;   // + 4 * (user AND 1)
constexpr uintptr_t SLOT_WORDS = 0x17c3b48;   // + 4 * slot
constexpr uintptr_t MISSIONS = 0x17da200;     // + 0x1018 * user
constexpr uintptr_t NETGAME = 0x17cb060;
constexpr uintptr_t PROFILES = 0x17dd610;
constexpr uintptr_t LOADOUT = 0x17d9988;
constexpr uintptr_t WEAPON_ROWS = 0x1b6a6b0;
constexpr uintptr_t WEAPON_ROW_MAP = 0x1b6a630;
constexpr uintptr_t WEAPON_SYMBOL_SWITCH = 0x17d9994;
constexpr uintptr_t WEAPON_GAME_SOURCE = 0x766870;

constexpr uint32_t TAG_BOOSTERS = 0x4c414e43u;
constexpr uint32_t TAG_WEAPONS = 0x4c414ea2u;
constexpr uint32_t PAGE_MARK = 0x89e96364u;
constexpr uint32_t BOOSTER_SYMBOL = 0x916e03b0u;
constexpr uint32_t OWN_ICON = 0xf5a294f3u;
constexpr uint64_t PROFILE_SIZE = 0x7b00;
constexpr uint32_t TEXT_MAX = 250;   // characters of a composed text (plus its NUL)

// ---- state object fields
constexpr uintptr_t S_BASE = 760;
constexpr uintptr_t S_TEXT = 0x2c80;
constexpr uintptr_t S_SELECTED = 0x3840;
constexpr uintptr_t S_FILLED = 0x3850;

// ---- natives (game functions held in the state object)
using N23 = int32_t (*)(uintptr_t, uint32_t, uint8_t *);
using N24 = void *(*)(uintptr_t, int32_t, int32_t);
using N26 = const char *(*)(uint32_t, uint32_t);
using N27 = uint32_t (*)(uintptr_t);
using N28 = void (*)(uint8_t *, int32_t, uint32_t, int32_t);
using N29 = void (*)(uint8_t *, uint32_t);
using N31 = const void *(*)(uintptr_t, uint32_t);
using N32 = void (*)(uintptr_t, uint32_t, uint32_t, uint32_t);
using N34 = uint32_t (*)(uint8_t *, int32_t, int32_t);
using N35 = int32_t (*)(uintptr_t, uint32_t, void *);
using N36 = uint32_t (*)(uintptr_t, uint32_t, uint32_t, uint32_t);

U3X_FN void *native(void *s, int k) { return rd<void *>(s, 768 + 8 * static_cast<uintptr_t>(k)); }

U3X_FN void keep_base(void *s, uintptr_t base) { *reinterpret_cast<uint64_t *>(static_cast<uint8_t *>(s) + S_BASE) = base; }

U3X_FN void answer_text(int32_t *ev, const char *text) {
    *reinterpret_cast<const char **>(reinterpret_cast<uint8_t *>(ev) + 0x40) = text;
}

U3X_FN bool has_tag(const int32_t *ev, uint32_t tag) {
    const uint8_t *source = rd<const uint8_t *>(ev, 0x98);
    return source && rd<uint32_t>(source, 0x1c) == tag;
}

// ---- composed texts in the shared buffer
struct Text {
    char *out;
    uint32_t len;
};

U3X_FN void add_char(Text &t, char c) {
    if (t.len < TEXT_MAX) t.out[t.len++] = c;
}

U3X_FN void add_text(Text &t, const char *piece) {
    while (*piece) add_char(t, *piece++);
}

// unsigned decimal; with commas every three digits counted from the last one
U3X_FN void add_number(Text &t, uint32_t value, bool commas) {
    char digits[10];
    uint32_t count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value);
    for (uint32_t left = count; left; --left) {
        if (commas && left != count && left % 3 == 0) add_char(t, ',');
        add_char(t, digits[left - 1]);
    }
}

U3X_FN const char *finish(Text &t) {
    t.out[t.len] = 0;
    return t.out;
}

// ---- one boosters request after the set-up (6.2)
struct Request {
    uintptr_t base;
    uint8_t *s;
    int32_t *ev;
    uint8_t *profiles;   // the profile array (may be null)
    uint8_t *profile;    // the menu user's profile, null for a menu user of 4 and up
    uint8_t *list;
    uint32_t slot;
    uint32_t user;       // menu user AND 3
    int32_t loadout;
};

U3X_FN uint32_t &filled_bits(Request &r) { return *reinterpret_cast<uint32_t *>(r.s + S_FILLED); }

U3X_FN int32_t &selected_row(Request &r) { return *reinterpret_cast<int32_t *>(r.s + S_SELECTED + 4 * r.user); }

// the level `user` has reached with a booster (native 23); -1 = none, also when the native is missing. Kept free of a
// Request so the row picture with its level mark can ask it too.
U3X_FN int32_t level_from_native(uintptr_t base, void *s, uint32_t user, uint8_t *def) {
    const N23 reached = reinterpret_cast<N23>(native(s, 23));
    return reached ? reached(base + PLAYERS, user, def) : -1;
}

U3X_FN int32_t own_level(Request &r, uint8_t *def) { return level_from_native(r.base, r.s, r.user, def); }

U3X_FN bool is_unlocked(Request &r, uint8_t *def) { return u3x_booster_unlocked(r.s, r.user, rd<uint32_t>(def, 4)) != 0; }

U3X_FN const char *game_text(Request &r, uint32_t id) { return u3h_text(r.base, r.s, id); }

U3X_FN const char *tier_text(Request &r, uint8_t *def, int32_t tier) {
    return game_text(r, rd<uint32_t>(rd<uint8_t *>(def, 0x18), 0x10 * static_cast<uintptr_t>(tier)));
}

// native 29 fills the list for its slot; returns without effect when it is missing
U3X_FN void fill_list(Request &r) {
    const N29 fill = reinterpret_cast<N29>(native(r.s, 29));
    if (!fill) return;
    fill(r.list, r.loadout == 4 ? 1u : 0u);
    filled_bits(r) |= 1u << (r.slot & 31);
}

U3X_FN void set_up(Request &r, uintptr_t base, void *s, int32_t *ev) {
    r.base = base;
    r.s = static_cast<uint8_t *>(s);
    r.ev = ev;
    keep_base(s, base);
    const uint32_t menu_user = u3x_menu_user(base);
    r.user = menu_user & 3;
    r.profiles = at<uint8_t *>(base + PROFILES);
    r.profile = (r.profiles && menu_user < 4) ? r.profiles + PROFILE_SIZE * menu_user : nullptr;
    r.loadout = at<int32_t>(base + LOADOUT);
    r.list = u3x_booster_list(base, s);
    r.slot = r.list[0];
    if (!(filled_bits(r) & (1u << (r.slot & 31)))) fill_list(r);
}

U3X_FN uint32_t cash_of(Request &r) { return r.profile ? rd<uint32_t>(r.profile, 0x74c) : 0; }

// ---- page operations (6.3)
U3X_FN void page_operation(Request &r, uint32_t op) {
    int32_t *ev = r.ev;
    if (op == 1) {
        answer_text(ev, no_text);
    } else if (op == 2) {
        if (ev[0x15] == 0) answer_text(ev, game_text(r, 0x2239ab55u));
    } else if (op == 6) {
        uint8_t *def = u3x_booster_def(r.list, selected_row(r));
        bool upgradable = false;
        if (def && is_unlocked(r, def)) {
            const uint32_t top = static_cast<uint32_t>(rd<int32_t>(def, 0x10)) - 1u;
            upgradable = static_cast<uint32_t>(own_level(r, def)) < top;
        }
        ev[1] = upgradable ? 0 : -1;
    } else if (op == 11) {
        ev[0xe] = 8;
    } else if (op == 19) {
        ev[0xe] = static_cast<int32_t>(0x92f7fefau);
    }
}

// ---- row texts (6.5)
U3X_RO const char piece_space[] = " ";
U3X_RO const char piece_line[] = "\n";
U3X_RO const char piece_colon[] = ": ";

constexpr uint32_t TEXT_LEVEL = 0xadfc7da6u;   // the word "Level"
constexpr uint32_t TEXT_PRICE = 0x6ba044a1u;   // price label
constexpr uint32_t TEXT_CASH = 0xba6d58f7u;    // cash label

U3X_FN Text text_buffer(Request &r) { return Text{reinterpret_cast<char *>(r.s + S_TEXT), 0}; }

// "Level", space, tier + 1, separator, the tier's text: the level line (slot 3) and the tier lines
U3X_FN const char *level_line(Request &r, uint8_t *def, int32_t tier, const char *separator) {
    Text t = text_buffer(r);
    add_text(t, game_text(r, TEXT_LEVEL));
    add_text(t, piece_space);
    add_number(t, static_cast<uint32_t>(tier) + 1u, false);
    add_text(t, separator);
    add_text(t, tier_text(r, def, tier));
    return finish(t);
}

// label, colour, amount with thousands commas: the price and cash lines
U3X_FN const char *amount_line(Request &r, uint32_t label, const char *colour, uint32_t amount) {
    Text t = text_buffer(r);
    add_text(t, game_text(r, label));
    add_text(t, colour);
    add_number(t, amount, true);
    return finish(t);
}

// tier line n (0, 1, 2); a booster with one tier shows its first tier's text as it is
U3X_FN void tier_line(Request &r, uint8_t *def, int32_t n) {
    const int32_t tiers = rd<int32_t>(def, 0x10);
    if (!rd<uint8_t *>(def, 0x18) || n >= tiers) return;
    answer_text(r.ev, (tiers == 1 && n == 0) ? tier_text(r, def, 0) : level_line(r, def, n, piece_colon));
}

// the level reached with its tier text; nothing for no level or a level past the tiers
U3X_FN void level_text(Request &r, uint8_t *def) {
    if (!rd<uint8_t *>(def, 0x18)) return;
    const int32_t level = own_level(r, def);
    if (level < 0 || level >= rd<int32_t>(def, 0x10)) return;
    answer_text(r.ev, level_line(r, def, level, piece_line));
}

// unlocked: the price (when cash features are on and it costs something), red when the cash does not cover it;
// locked: the game's text telling how to unlock it
U3X_FN void price_text(Request &r, uint8_t *def) {
    if (is_unlocked(r, def)) {
        const N27 features = reinterpret_cast<N27>(native(r.s, 27));
        const int32_t amount = rd<int32_t>(def, 0x20);
        if (features && static_cast<uint8_t>(features(r.base + NETGAME)) && amount >= 1) {
            const uint32_t due = static_cast<uint32_t>(amount);
            answer_text(r.ev, amount_line(r, TEXT_PRICE, cash_of(r) < due ? col_red : col_green, due));
        } else {
            answer_text(r.ev, no_text);
        }
    } else {
        const N26 unlock_hint = reinterpret_cast<N26>(native(r.s, 26));
        answer_text(r.ev, unlock_hint ? unlock_hint(rd<uint32_t>(def, 4), 0) : no_text);
    }
}

U3X_FN void row_text(Request &r) {
    uint8_t *def = u3x_booster_def(r.list, r.ev[1]);
    if (!def) return;
    r.s[S_TEXT] = 0;
    const uint32_t slot = static_cast<uint32_t>(r.ev[0x15]);
    if (slot == 0) answer_text(r.ev, game_text(r, rd<uint32_t>(def, 8)));
    else if (slot == 3) level_text(r, def);
    else if (slot == 4) price_text(r, def);
    else if (slot == 8) answer_text(r.ev, amount_line(r, TEXT_CASH, col_cash, cash_of(r)));
    else if (slot == 0x80d4cc7bu) tier_line(r, def, 0);
    else if (slot == 0xadacdbf3u) tier_line(r, def, 1);
    else if (slot == 0xb684d68bu) tier_line(r, def, 2);
}

// ---- value query (6.6)
U3X_FN void value_query(Request &r) {
    uint8_t *def = u3x_booster_def(r.list, r.ev[1]);
    if (!def) return;
    const uint32_t value = static_cast<uint32_t>(r.ev[0x13]);
    if (value == 0x67a48eb9u) {
        if (native(r.s, 23) && is_unlocked(r, def))
            r.ev[0xe] = static_cast<int32_t>(static_cast<uint32_t>(own_level(r, def)) + 1);
    } else if (value == 0x18567c73u) {
        const N31 tier_open = reinterpret_cast<N31>(native(r.s, 31));
        if (tier_open) r.ev[0xe] = tier_open(r.base + MISSIONS + 0x1018 * static_cast<uintptr_t>(r.user), rd<uint32_t>(def, 4)) ? 1 : 0;
    }
}

// ---- refresh (6.7)
U3X_FN void refresh(Request &r) {
    fill_list(r);
    uint8_t *def = u3x_booster_def(r.list, selected_row(r));
    const N32 seen = reinterpret_cast<N32>(native(r.s, 32));
    if (def && seen) seen(r.base + UNLOCKS, r.user, rd<uint32_t>(def, 4), 0);
}

// ---- equip (6.8), after the click sound
U3X_FN void equip(Request &r, int32_t row) {
    uint8_t *def = u3x_booster_def(r.list, row);
    if (!def || !is_unlocked(r, def)) return;
    const uint32_t id = rd<uint32_t>(def, 4);
    const int32_t home = rd<int32_t>(def, 0xc);
    if (home == 3) {
        at<uint32_t>(r.base + SLOT_WORDS + 4 * 3) = 0;
        at<uint32_t>(r.base + PAID_WORDS + 4 * (r.user & 1)) = id;
    } else if (home >= 0 && home <= 2) {
        at<uint32_t>(r.base + SLOT_WORDS + 4 * static_cast<uintptr_t>(home)) = 0;
        const N28 wear = reinterpret_cast<N28>(native(r.s, 28));
        if (r.profile && wear) wear(r.profile, home + 4, id, r.loadout);
    }
    u3h_publish(r.base, r.s, r.profiles ? r.profiles + PROFILE_SIZE * r.user : nullptr);
}

// ---- list operations (6.4)
U3X_FN void list_operation(Request &r, uint32_t op) {
    int32_t *ev = r.ev;
    if (op == 0x17 || op == 9) {
        refresh(r);
    } else if (op == 0x16) {
        u3h_k49_booster(r.base, r.s, r.list, r.slot, r.user, r.loadout, r.profile, ev[0x17]);
        equip(r, ev[0x17]);
    } else if (op == 0x11) {
        ev[1] = 8;
    } else if (op == 12) {
        if (!(ext_ea()[0] & 0x20)) {
            ev[0x1f] = 0x43000000;
            ev[0x20] = 0x43000000;
        }
    } else if (op == 11) {
        value_query(r);
    } else if (op == 10) {
        if (u3x_booster_def(r.list, ev[1])) selected_row(r) = ev[1];
    } else if (op == 6) {
        ev[1] = static_cast<int32_t>(static_cast<uint32_t>(rd<int32_t>(r.list, 0x208)) - 1u);
    } else if (op == 5) {
        ev[1] = selected_row(r);
    } else if (op == 4) {
        u3h_k46_op4(r.base, r.s, ev, r.list, r.slot, r.user, r.loadout, r.profile);
    } else if (op == 2) {
        row_text(r);
    } else if (op == 1) {
        if (r.slot == 0) answer_text(ev, game_text(r, 0x77789975u));
        else if (r.slot == 1) answer_text(ev, game_text(r, 0x73b984c2u));
        else if (r.slot == 3) answer_text(ev, game_text(r, 0xf917b294u));
        else answer_text(ev, no_text);
    }
}

// ---- row pictures (7)
// the booster worn in `slot`: a forced slot word wins, else the paid word or the profile's loadout item
U3X_FN uint32_t worn_booster(uintptr_t base, void *s, uint32_t slot, uint32_t user, int32_t loadout, uint8_t *profile) {
    const uint32_t forced = at<uint32_t>(base + SLOT_WORDS + 4 * static_cast<uintptr_t>(slot & 3));
    if (forced) return forced;
    if (slot >= 4) return 0;
    if (slot == 3) return at<uint32_t>(base + PAID_WORDS + 4 * static_cast<uintptr_t>(user & 1));
    const N34 item = reinterpret_cast<N34>(native(s, 34));
    return (item && profile) ? item(profile, static_cast<int32_t>(slot) + 4, loadout) : 0;
}

U3X_FN void state_picture(uintptr_t base, void *s, int32_t *ev, uint32_t id, uint32_t worn, uint32_t user) {
    if (worn && worn == id) {
        u3h_set_icon(base, ev, u3h_crc_sid(icon_check));
        ext_ea()[21] += 1;
        return;
    }
    const N36 marked = reinterpret_cast<N36>(native(s, 36));
    if (marked && static_cast<uint8_t>(marked(base + UNLOCKS, user, id, 0))) {
        u3x_icon_answer(ev, 0x2f, 0, 0, 0, -1);
        ext_ea()[22] += 1;
        return;
    }
    const N24 entry_of = reinterpret_cast<N24>(native(s, 24));
    const N35 state_of = reinterpret_cast<N35>(native(s, 35));
    if (!entry_of || !state_of) return;
    const int32_t state = state_of(base + UNLOCKS, user, entry_of(base + UNLOCKS, static_cast<int32_t>(id), 0));
    const uint32_t icon = u3x_unlock_icon(state);
    if (!icon) return;
    u3h_set_icon(base, ev, icon);
    ext_ea()[23] += 1;
}

}  // namespace boostmenu
}  // namespace

extern "C" U3X_FN void u3x_booster_icons(uintptr_t base, void *s, int32_t *ev, uint8_t *list, uint32_t slot, uint32_t user,
                                         int32_t loadout, uint8_t *profile) {
    namespace bm = boostmenu;
    uint8_t *def = u3x_booster_def(list, ev[1]);
    if (!def) return;
    const uint32_t picture = static_cast<uint32_t>(ev[0x14]);
    if (picture == bm::OWN_ICON) {
        ext_ea()[20] += 1;
        const uint32_t own = rd<uint32_t>(def, 0x28);
        u3h_set_icon(base, ev, u3h_icon_index(base, own) >= 0 ? own : u3h_crc_sid(bm::icon_fallback));
    } else if (picture == 0) {
        bm::state_picture(base, s, ev, rd<uint32_t>(def, 4), bm::worn_booster(base, s, slot, user, loadout, profile), user);
    }
}

// the row picture, then (own icon answered) the level mark the level disc is drawn from
extern "C" U3X_FN int u3x_k46_op4(uintptr_t base, void *s, int32_t *ev, uint8_t *list, uint32_t slot, uint32_t user,
                                  int32_t loadout, uint8_t *profile, uint32_t *counters) {
    namespace bm = boostmenu;
    if (ext_ea()[0] & 0x20) return 0;
    u3x_booster_icons(base, s, ev, list, slot, user, loadout, profile);
    uint8_t *def = u3x_booster_def(list, ev[1]);
    if (!def || ev[2] != 3 || static_cast<uint32_t>(ev[0x14]) != bm::OWN_ICON || (ext_eb()[1] & 0x1000)) return 1;
    counters[1] += 1;
    const bool fallback = static_cast<uint32_t>(ev[7]) == u3h_crc_sid(bm::icon_fallback);
    ev[4] = static_cast<int32_t>(u3x_booster_level_mark(fallback ? 0 : bm::level_from_native(base, s, user, def)));
    return 1;
}

extern "C" U3X_FN int u3x_boosters_source(uintptr_t base, int32_t *ev, void *s) {
    namespace bm = boostmenu;
    if (!bm::has_tag(ev, bm::TAG_BOOSTERS)) return 0;
    if (u3h_gate_closed(base, ev)) return 1;
    const uint32_t op = static_cast<uint32_t>(ev[0]);
    const bool page = static_cast<uint32_t>(ev[0x24]) == bm::PAGE_MARK && !(ext_ea()[0] & 8);
    if (page && op == 1 && !(ext_eb()[1] & 0x400000)) {   // early title
        u3h_j05_inc(0);
        bm::answer_text(ev, bm::no_text);
        bm::keep_base(s, base);
        return 1;
    }
    if (!u3h_sym_ready(base, s, bm::BOOSTER_SYMBOL)) {
        bm::keep_base(s, base);
        if (op == 1) u3h_j05_inc(1);
        else if (op == 6) ev[1] = -1;
        return 1;
    }
    bm::Request r;
    bm::set_up(r, base, s, ev);
    if (page) {
        ext_ea()[15] += 1;
        bm::page_operation(r, op);
    } else {
        bm::list_operation(r, op);
    }
    return 1;
}

extern "C" U3X_FN int u3x_comp_weapon_source(uintptr_t base, int32_t *ev, void *s) {
    namespace bm = boostmenu;
    if (!bm::has_tag(ev, bm::TAG_WEAPONS)) return 0;
    if (u3h_gate_closed(base, ev)) return 1;
    if (ev[0] != 11) {
        game_call<void>(base + bm::WEAPON_GAME_SOURCE, ev);
        return 1;
    }
    bm::keep_base(s, base);
    const uint32_t symbol = at<uint8_t>(base + bm::WEAPON_SYMBOL_SWITCH) ? 0xe77d8fbau : 0xa94f33c0u;
    const uint8_t *table = u3x_sym_table(s, symbol);
    if (!table) return 1;
    const uint8_t *entries = rd<const uint8_t *>(table, 8);
    const uint32_t row = static_cast<uint32_t>(ev[1]);
    if (!entries || row >= at<uint32_t>(base + bm::WEAPON_ROWS)) return 1;
    const uint32_t weapon = rd<uint32_t>(entries, 0x28 * static_cast<uintptr_t>(at<uint8_t>(base + bm::WEAPON_ROW_MAP + row)));
    const int locked = u3x_booster_unlocked(s, u3x_menu_user(base) & 3, weapon) ? 0 : 1;
    if (u3x_comp_weapon_answer(static_cast<uint32_t>(ev[0x13]), weapon, locked, &ev[0xe])) ext_ea()[114] += 1;
    return 1;
}
