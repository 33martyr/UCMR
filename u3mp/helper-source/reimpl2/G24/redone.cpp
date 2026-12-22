// g24-kickbacks: the medal kickbacks list of the multiplayer menus (list source + row icons). Clean-room part,
// written from the group's behaviour specification only. Appended to u3x_fixes.cpp (CONVENTIONS.h tools in scope).

extern "C" {
int u3h_gate_closed(uintptr_t base, int32_t *ev);
void u3h_k49_kickback(uintptr_t base, void *s, uint32_t user, int coop, int32_t row);
void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);
void u3x_icon_answer(int32_t *ev, int32_t kind, int32_t a, int32_t b, int32_t c, int32_t index);
int u3h_sym_ready(uintptr_t base, void *s, uint32_t id);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
void u3h_text_num(uintptr_t base, void *s, char *buf, uint32_t size, uint32_t id, int32_t value);
const char *u3h_fmt(void *s, const char *format, int64_t a0, const char *s0, const char *s1, const char *s2);
int32_t u3h_icon_index(uintptr_t base, uint32_t id);
uint32_t u3h_crc_sid(const char *name);
int u3x_booster_unlocked(void *s, uint32_t user, uint32_t id);
void *u3x_unlock_entry(uintptr_t base, void *s, uint32_t id);
uint8_t *u3x_kickback_nth(void *s, int32_t n, int coop);
int32_t u3x_kickback_count(void *s, int coop);
uint8_t *u3x_kickback_by_id(void *s, uint32_t id);
uint32_t u3x_unlock_icon(int status);
void u3x_kickback_icons(uintptr_t base, void *s, int32_t *ev, int32_t row, int coop, uint32_t user, uint8_t *profile,
                        int32_t loadout);
}

namespace kbk24 {

// ---- fixed values
constexpr uint32_t kListTag = 0x4c414e44u;
constexpr uint32_t kTableSymbol = 0xd9f6ada2u;
constexpr uintptr_t kUnlockManager = 0x17f3068u;   // image offsets
constexpr uintptr_t kEditedLoadout = 0x17d9988u;
constexpr uintptr_t kSelectedRow = 0x17d998cu;
constexpr uintptr_t kMenuUserIsOne = 0x17bde75u;
constexpr uintptr_t kMenuUser = 0x17bf714u;
constexpr uintptr_t kProfiles = 0x17dd610u;
constexpr uint32_t kProfileSize = 0x7b00u;
constexpr uint32_t kTextCap = 250;                   // characters of a composed text (buffer is 251 bytes)

// ---- read-only helper data
U3X_RO const char kNoText[] = "";
U3X_RO const char kSpace[] = " ";
U3X_RO const char kLineBreak[] = "\\";
U3X_RO const char kGreen[] = "|@Cff00ff00|";
U3X_RO const char kIconEquipped[] = "general/net/menu-icons/icon-check";
U3X_RO const char kIconEmpty[] = "general/net/medal-streak/empty";
U3X_RO const char kIconFallback[] = "general/net/medal-streak/medal-streak";

// ---- the native game functions the helper found at start (state object, offset 768 + 8 k)
using TextFn = const char *(*)(uint32_t, uint32_t);                 // 26
using StoreFn = void (*)(uint8_t *, int32_t, uint32_t, int32_t);    // 28
using UnlockFn = void (*)(uintptr_t, uint32_t, uint32_t, uint32_t); // 32
using LevelFn = int32_t (*)(void *, uint32_t);                      // 33
using LoadFn = uint32_t (*)(uint8_t *, int32_t, int32_t);           // 34
using StatusFn = int32_t (*)(uintptr_t, uint32_t, void *);          // 35
using NewFn = uint32_t (*)(uintptr_t, uint32_t, uint32_t, uint32_t);// 36

U3X_FN uintptr_t native_at(void *s, int k) {   // 0 when the helper did not find it
    return rd<uintptr_t>(s, 768 + 8 * static_cast<uintptr_t>(k));
}

// ---- small helpers
U3X_FN void answer_text(int32_t *ev, const char *t) {
    *reinterpret_cast<const char **>(reinterpret_cast<uint8_t *>(ev) + 0x40) = t;
}

// entry of a list row: row 1 is the first kickback; rows 0 and below have none
U3X_FN uint8_t *row_entry(void *s, int32_t row, int coop) {
    if (row < 1) return nullptr;
    return u3x_kickback_nth(s, row - 1, coop);
}

// the tier level the user reached for a kickback (0 without native 33, negatives count as 0)
U3X_FN int32_t reached_level(void *s, uint32_t id, uint32_t user) {
    const LevelFn fn = reinterpret_cast<LevelFn>(native_at(s, 33));
    if (!fn) return 0;
    uint32_t block[8];
    for (int i = 0; i < 8; ++i) block[i] = 0;
    block[3] = user;
    const int32_t level = fn(block, id);
    return level < 0 ? 0 : level;
}

// unlock status of an item; false when native 35 is missing
U3X_FN bool unlock_status(uintptr_t base, void *s, uint32_t user, uint32_t id, int32_t *status) {
    const StatusFn fn = reinterpret_cast<StatusFn>(native_at(s, 35));
    if (!fn) return false;
    *status = fn(base + kUnlockManager, user, u3x_unlock_entry(base, s, id));
    return true;
}

// ---- composed texts, written into the state object's shared text buffer
struct Composer {
    char *out;
    uint32_t len;
};

U3X_FN void add(Composer *c, const char *t) {
    while (*t && c->len < kTextCap) c->out[c->len++] = *t++;
}

// decimal number (magnitude + sign), optionally with a comma between groups of three digits
U3X_FN void add_number(Composer *c, uint64_t magnitude, bool negative, bool grouped) {
    char rev[32];
    int k = 0, digits = 0;
    do {
        if (grouped && digits && digits % 3 == 0) rev[k++] = ',';
        rev[k++] = static_cast<char>('0' + magnitude % 10);
        magnitude /= 10;
        ++digits;
    } while (magnitude);
    if (negative) rev[k++] = '-';
    while (k && c->len < kTextCap) c->out[c->len++] = rev[--k];
}

// a float bit pattern cut to a signed 64-bit integer (towards zero); NaN, infinity and out-of-range give -2^63
U3X_FN void add_float_cut(Composer *c, uint32_t bits) {
    const uint32_t exponent = (bits >> 23) & 0xffu;
    const bool negative = (bits >> 31) != 0;
    if (exponent == 0xffu || exponent >= 127u + 63u) {
        add_number(c, 1ull << 63, true, false);
        return;
    }
    uint64_t magnitude = 0;
    if (exponent >= 127u) {
        const uint64_t mantissa = (bits & 0x7fffffu) | 0x800000u;
        const uint32_t shift = exponent - 127u;
        magnitude = shift >= 23u ? mantissa << (shift - 23u) : mantissa >> (23u - shift);
    }
    add_number(c, magnitude, negative && magnitude != 0, false);
}

U3X_FN void finish(Composer *c, int32_t *ev) {
    c->out[c->len] = 0;
    answer_text(ev, c->out);
}

// ---- the list source
constexpr uint32_t kTextTitle = 0x87b43182u;
constexpr uint32_t kTextNoneName = 0x9d3c6e80u;
constexpr uint32_t kTextNoneInfo = 0x034c8e1eu;
constexpr uint32_t kTextLevel = 0xadfc7da6u;
constexpr uint32_t kTextCostLine = 0x69443c24u;
constexpr uint32_t kTextOwned = 0xecf338f6u;
constexpr uint32_t kTextCash = 0xba6d58f7u;
constexpr uint32_t kTextDuration = 0x3badfdd5u;
constexpr uint32_t kTextUntilDeath = 0xa80e2d11u;
constexpr uint32_t kTextSeconds = 0xe7624faau;
constexpr uint32_t kTextCostFormat = 0x819103ccu;
constexpr uint32_t kSlotName = 0, kSlotLevel = 3, kSlotOwned = 4, kSlotCash = 8;
constexpr uint32_t kSlotInfo = 0x80d4cc7bu, kSlotDuration = 0xadacdbf3u, kSlotCost = 0xb684d68bu;
constexpr uint32_t kValueLocked = 0x67a48eb9u;
constexpr uint32_t kCellSize = 0x43000000u;   // 128.0
constexpr uint32_t kHalf = 0x3f000000u;       // 0.5
constexpr uint32_t kOffTextBuffer = 0x2c80u;
constexpr uint32_t kOffBase = 760;
constexpr int32_t kLoadoutKickback = 7;       // loadout item: the equipped kickback

// one request of the list, with the values every rule needs
struct Ask {
    uintptr_t base;
    void *s;
    int32_t *ev;
    uint32_t user;   // menu user AND 3
    int coop;        // 1 while the co-op loadout is edited
};

U3X_FN uint32_t menu_user(uintptr_t base) {
    return at<uint8_t>(base + kMenuUserIsOne) ? 1u : at<uint32_t>(base + kMenuUser);
}

// the menu user's profile object; null without profiles or for a user number of 4 or more
U3X_FN uint8_t *menu_profile(uintptr_t base) {
    uint8_t *const profiles = at<uint8_t *>(base + kProfiles);
    const uint32_t who = menu_user(base);
    if (!profiles || who >= 4) return nullptr;
    return profiles + static_cast<uintptr_t>(kProfileSize) * who;
}

U3X_FN int32_t edited_loadout(uintptr_t base) { return at<int32_t>(base + kEditedLoadout); }

U3X_FN char *text_buffer(void *s) { return static_cast<char *>(s) + kOffTextBuffer; }

U3X_FN const char *text(const Ask *a, uint32_t id) { return u3h_text(a->base, a->s, id); }

// M: the selected row's kickback no longer shows the "new" marker
U3X_FN void mark_seen(const Ask *a) {
    const UnlockFn seen = reinterpret_cast<UnlockFn>(native_at(a->s, 32));
    const uint8_t *e = row_entry(a->s, at<int32_t>(a->base + kSelectedRow), a->coop);
    if (e && seen) seen(a->base + kUnlockManager, a->user, rd<uint32_t>(e, 0), 0);
}

// "Level n\<tier description>\<cost line>"
U3X_FN void level_line(const Ask *a, const uint8_t *e) {
    Composer c{text_buffer(a->s), 0};
    const int32_t level = reached_level(a->s, rd<uint32_t>(e, 0), a->user);
    add(&c, text(a, kTextLevel));
    add(&c, kSpace);
    add_number(&c, static_cast<uint64_t>(static_cast<uint32_t>(level)) + 1u, false, false);
    add(&c, kLineBreak);
    const uint8_t *tiers = rd<const uint8_t *>(e, 0x18);
    if (tiers && level < rd<int32_t>(e, 0xc))
        add(&c, text(a, rd<uint32_t>(tiers, 0x18u * static_cast<uintptr_t>(level) + 4)));
    add(&c, kLineBreak);
    char cost[128];
    cost[0] = 0;
    u3h_text_num(a->base, a->s, cost, sizeof cost, kTextCostLine, rd<int32_t>(e, 8));
    cost[sizeof cost - 1] = 0;
    add(&c, cost);
    finish(&c, a->ev);
}

// "Cash:|@Cff00ff00|1,234"
U3X_FN void cash_line(const Ask *a) {
    const uint8_t *profile = menu_profile(a->base);
    const uint32_t cash = profile ? rd<uint32_t>(profile, 0x74c) : 0u;
    Composer c{text_buffer(a->s), 0};
    add(&c, text(a, kTextCash));
    add(&c, kGreen);
    add_number(&c, cash, false, true);
    finish(&c, a->ev);
}

// "Duration: <until death>" or "Duration: N seconds" (N = d + 0.5 in float, cut to a signed 64-bit integer)
U3X_FN void duration_line(const Ask *a, const uint8_t *tiers) {
    const uint32_t d = rd<uint32_t>(tiers, 8);
    Composer c{text_buffer(a->s), 0};
    add(&c, text(a, kTextDuration));
    add(&c, kSpace);
    if (f_less(d, 0) || (d & 0x7fffffffu) == 0) {   // d <= 0 (a NaN is not)
        add(&c, text(a, kTextUntilDeath));
    } else {
        add_float_cut(&c, f_add(d, kHalf));
        add(&c, kSpace);
        add(&c, text(a, kTextSeconds));
    }
    finish(&c, a->ev);
}

// operation 2: the text of one slot of a row
U3X_FN void row_text(const Ask *a) {
    const int32_t row = a->ev[1];
    const uint32_t slot = static_cast<uint32_t>(a->ev[0x15]);
    if (slot == kSlotCash) {
        cash_line(a);
        return;
    }
    const uint8_t *e = row_entry(a->s, row, a->coop);
    if (slot == kSlotName) {
        if (row == 0) answer_text(a->ev, text(a, kTextNoneName));
        else if (e) answer_text(a->ev, text(a, rd<uint32_t>(e, 4)));
        return;
    }
    if (slot == kSlotLevel) {
        if (row == 0) answer_text(a->ev, text(a, kTextNoneInfo));
        else if (e) level_line(a, e);
        return;
    }
    if (!e) return;
    const uint32_t id = rd<uint32_t>(e, 0);
    const uint8_t *tiers = rd<const uint8_t *>(e, 0x18);
    if (slot == kSlotOwned) {
        if (u3x_booster_unlocked(a->s, a->user, id)) {
            answer_text(a->ev, text(a, kTextOwned));
        } else {
            const TextFn unlock_text = reinterpret_cast<TextFn>(native_at(a->s, 26));
            answer_text(a->ev, unlock_text ? unlock_text(id, 0) : kNoText);
        }
    } else if (slot == kSlotInfo) {
        if (tiers) answer_text(a->ev, text(a, rd<uint32_t>(tiers, 4)));
    } else if (slot == kSlotDuration) {
        if (tiers) duration_line(a, tiers);
    } else if (slot == kSlotCost) {
        answer_text(a->ev, u3h_fmt(a->s, text(a, kTextCostFormat), static_cast<int64_t>(rd<int32_t>(e, 8)), nullptr,
                                   nullptr, nullptr));
    }
}

// operation 0x16, the equip part: "None" clears the kickback, an owned kickback (status exactly 0) is stored
U3X_FN void equip(const Ask *a) {
    const StoreFn store = reinterpret_cast<StoreFn>(native_at(a->s, 28));
    uint8_t *profile = menu_profile(a->base);
    if (!store || !profile) return;
    const int32_t clicked = a->ev[0x17];
    const int32_t loadout = edited_loadout(a->base);
    if (clicked <= 0) {
        store(profile, kLoadoutKickback, 0, loadout);
        return;
    }
    const uint8_t *e = row_entry(a->s, clicked, a->coop);
    if (!e) return;
    const uint32_t id = rd<uint32_t>(e, 0);
    int32_t status;
    if (unlock_status(a->base, a->s, a->user, id, &status) && status == 0)
        store(profile, kLoadoutKickback, id, loadout);
}

// one request of a loaded table (R2)
U3X_FN void answer(const Ask *a) {
    int32_t *ev = a->ev;
    switch (static_cast<uint32_t>(ev[0])) {
    case 1:
        mark_seen(a);
        answer_text(ev, text(a, kTextTitle));
        break;
    case 2:
        row_text(a);
        break;
    case 3: {   // locked flag; row 0 ("None") has no entry, so it is never locked
        const uint8_t *e = row_entry(a->s, ev[1], a->coop);
        if (e && !u3x_booster_unlocked(a->s, a->user, rd<uint32_t>(e, 0))) ev[0xe] = 2;
        break;
    }
    case 4:
        if (!(ext_ea()[0] & 0x10u))
            u3x_kickback_icons(a->base, a->s, ev, ev[1], a->coop, a->user, menu_profile(a->base),
                               edited_loadout(a->base));
        break;
    case 5:
        ev[1] = at<int32_t>(a->base + kSelectedRow);
        break;
    case 6:
        ev[1] = u3x_kickback_count(a->s, a->coop);
        break;
    case 9:
        mark_seen(a);
        break;
    case 10:
        at<int32_t>(a->base + kSelectedRow) = ev[1];
        break;
    case 11:
        if (static_cast<uint32_t>(ev[0x13]) == kValueLocked) ev[0xe] = 4;
        break;
    case 12:
        if (!(ext_ea()[0] & 0x20u)) {
            ev[0x1f] = static_cast<int32_t>(kCellSize);
            ev[0x20] = static_cast<int32_t>(kCellSize);
        }
        break;
    case 0x11:
        ev[1] = 8;
        break;
    case 0x16:
        equip(a);
        u3h_k49_kickback(a->base, a->s, a->user, a->coop, ev[0x17]);
        break;
    default:
        break;
    }
}

// R1: claim the request, pass the gate, then answer it
U3X_FN int list_request(uintptr_t base, int32_t *ev, void *s) {
    const uint8_t *source = rd<const uint8_t *>(ev, 0x98);
    if (!source || rd<uint32_t>(source, 0x1c) != kListTag) return 0;
    if (u3h_gate_closed(base, ev)) return 1;
    *reinterpret_cast<uintptr_t *>(static_cast<uint8_t *>(s) + kOffBase) = base;
    if (!u3h_sym_ready(base, s, kTableSymbol)) {
        if (ev[0] == 6) ev[1] = -1;
        return 1;
    }
    text_buffer(s)[0] = 0;
    Ask a{base, s, ev, menu_user(base) & 3u, edited_loadout(base) == 4 ? 1 : 0};
    answer(&a);
    return 1;
}
}  // namespace kbk24

// Picture requests of one row: the kickback's picture (slot 0xf5a294f3) or its status icon (slot 0).
namespace kbk24 {

U3X_FN void row_icons(uintptr_t base, void *s, int32_t *ev, int32_t row, int coop, uint32_t user, uint8_t *profile,
                      int32_t loadout) {
    const uint32_t slot = static_cast<uint32_t>(ev[0x14]);
    const uint8_t *e = row_entry(s, row, coop);

    if (slot == 0xf5a294f3u) {
        ext_ea()[16] += 1;
        if (!e) {
            u3h_set_icon(base, ev, u3h_crc_sid(kIconEmpty));
            return;
        }
        const int32_t level = reached_level(s, rd<uint32_t>(e, 0), user);
        const uint8_t *tiers = rd<const uint8_t *>(e, 0x18);
        const uint32_t icon = tiers ? rd<uint32_t>(tiers, 0x18u * static_cast<uintptr_t>(level)) : 0u;
        if (icon && u3h_icon_index(base, icon) >= 0) u3h_set_icon(base, ev, icon);
        else u3h_set_icon(base, ev, u3h_crc_sid(kIconFallback));
        return;
    }
    if (slot != 0) return;

    const uint8_t *equipped = nullptr;
    const LoadFn load = reinterpret_cast<LoadFn>(native_at(s, 34));
    if (profile && load) equipped = u3x_kickback_by_id(s, load(profile, 7, loadout));

    if (e == equipped) {
        u3h_set_icon(base, ev, u3h_crc_sid(kIconEquipped));
        ext_ea()[17] += 1;
        return;
    }
    if (!e) return;
    const uint32_t id = rd<uint32_t>(e, 0);
    const NewFn is_new = reinterpret_cast<NewFn>(native_at(s, 36));
    if (is_new && (is_new(base + kUnlockManager, user, id, 0) & 0xffu)) {
        u3x_icon_answer(ev, 0x2f, 0, 0, 0, -1);
        ext_ea()[18] += 1;
        return;
    }
    int32_t status;
    if (!unlock_status(base, s, user, id, &status)) return;
    const uint32_t icon = u3x_unlock_icon(status);
    if (!icon) return;
    u3h_set_icon(base, ev, icon);
    ext_ea()[19] += 1;
}

}  // namespace kbk24

extern "C" U3X_FN void u3x_kickback_icons(uintptr_t base, void *s, int32_t *ev, int32_t row, int coop, uint32_t user,
                                          uint8_t *profile, int32_t loadout) {
    kbk24::row_icons(base, s, ev, row, coop, user, profile, loadout);
}

// The list source of the medal kickbacks page: 1 when the request is this list's (answered), 0 otherwise.
extern "C" U3X_FN int u3x_kickback_source(uintptr_t base, int32_t *ev, void *s) {
    return kbk24::list_request(base, ev, s);
}
