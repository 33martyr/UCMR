// g26-missions: the co-op missions list source and taking a mission.
// Written from spec/G26_missions.md only. Appended to u3x_fixes.cpp: the shared tools of CONVENTIONS.h
// (U3X_FN, U3X_RO, rd<T>, at<T>) are already in scope there.

extern "C" {
int u3h_gate_closed(uintptr_t base, int32_t *ev);
uint32_t u3h_active_page(uintptr_t base);
uint32_t u3h_current_tab(uintptr_t base, void *s);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
void u3h_text_num(uintptr_t base, void *s, char *buf, uint32_t size, uint32_t id, int32_t value);
void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);
void u3h_show_dialog(uintptr_t base, void *s, uint32_t body, uint32_t title, uint32_t action, int32_t buttons,
                     uint32_t extra, uint32_t close);
uint32_t u3h_crc_sid(const char *name);

uint8_t *u3x_mission_obj(uintptr_t base);
uint8_t *u3x_mission_profile(uintptr_t base);
uint8_t *u3x_mission_set(uintptr_t base, void *s, int32_t set);
int u3x_mission_finished(const uint8_t *pr, uint32_t id);
int32_t u3x_player_level(uintptr_t base, void *s, uint8_t *pr);
int32_t u3x_mission_seconds_left(const uint8_t *pr);
void u3x_mission_time_text(uintptr_t base, void *s, int32_t t, char *o);
void u3x_x79_num(char *o, int32_t v);
}

namespace {
namespace mission_list {

// ---- own read-only texts ----
U3X_RO const char col_green[] = "|@Cff7cce96|";
U3X_RO const char col_red[] = "|@Cfffe7c66|";
U3X_RO const char dollar[] = "$";
U3X_RO const char tex_check[] = "general/net/menu-icons/icon-check";
U3X_RO const char tex_star[] = "general/net/message-star/default";
U3X_RO const char tex_locked[] = "general/net/menu-icons/icon-locked";

// ---- ids ----
constexpr uint32_t LIST_TAG = 0x4c414ed9u;
constexpr uint32_t PAGE_MISSIONS = 0xdfdb36fau;
constexpr uint32_t TAB_SET1 = 0x102fc82eu;
constexpr uint32_t TAB_SET2 = 0x35fa8d17u;

constexpr uint32_t SLOT_NAME = 0;
constexpr uint32_t SLOT_LEVEL = 0xbee56a68u;
constexpr uint32_t SLOT_COST = 0xed9203d6u;
constexpr uint32_t SLOT_REWARD = 0xa6ed5ba5u;
constexpr uint32_t SLOT_DURATION = 0x8dc65186u;
constexpr uint32_t SLOT_GOAL = 0x7046d624u;
constexpr uint32_t SLOT_GOAL_COUNT = 0x4bdd7c07u;
constexpr uint32_t SLOT_TIME_LEFT = 0xdda1fdb4u;

constexpr uint32_t VAL_IS_ACTIVE = 0xe0bf7062u;
constexpr uint32_t VAL_GOAL_COUNT = 0x4bdd7c07u;
constexpr uint32_t VAL_PROGRESS = 0x63f35e57u;
constexpr uint32_t VAL_COMPLETED = 0x464129abu;

constexpr uint32_t TXT_MINUTE = 0x9d59ec8au;
constexpr uint32_t TXT_MINUTES = 0x38e8ba93u;
constexpr uint32_t TXT_GOAL_COUNT = 0x4afc6214u;
constexpr uint32_t GOAL_KIND_TEXT = 0x5c494554u;

constexpr uint32_t DLG_TITLE = 0x0260a263u;
constexpr int32_t DLG_BUTTONS = 0x075bc82d;
constexpr uint32_t DLG_CANCEL_BODY = 0x84538677u;
constexpr uint32_t DLG_CANCEL_ACTION = 0xe6452a77u;
constexpr uint32_t DLG_CANCEL_EXTRA = 0x1bc6f0e5u;
constexpr uint32_t DLG_TAKE_BODY_FREE = 0x6748cb03u;
constexpr uint32_t DLG_TAKE_BODY_SWAP = 0x2aac16e8u;
constexpr uint32_t DLG_TAKE_ACTION = 0xea1f40c5u;
constexpr uint32_t DLG_TAKE_EXTRA = 0x1dd02cc2u;

// ---- layouts ----
constexpr uintptr_t EV_ROW = 4;            // word 1
constexpr uintptr_t EV_VALUE = 0xe * 4;    // word 0xe
constexpr uintptr_t EV_VALUE_ID = 0x13 * 4;
constexpr uintptr_t EV_IMAGE_SLOT = 0x14 * 4;
constexpr uintptr_t EV_TEXT_SLOT = 0x15 * 4;
constexpr uintptr_t EV_TEXT = 0x40;
constexpr uintptr_t EV_DESC = 0x98;
constexpr uintptr_t DESC_TAG = 0x1c;

constexpr uintptr_t OBJ_SHOWN = 0x100c;
constexpr uintptr_t OBJ_SELECTED = 0x1010;

constexpr uintptr_t S_BASE = 760;
constexpr uintptr_t S_NATIVES = 768;
constexpr uintptr_t S_TEXT = 0x2c80;
constexpr uintptr_t S_SHOWN = 0x3904;
constexpr int TEXT_MAX = 251;             // characters, NUL not counted

constexpr uintptr_t SET_COUNT = 8;
constexpr uintptr_t SET_MISSIONS = 0x18;
constexpr uintptr_t MISSION_SIZE = 0x4c;
constexpr uintptr_t M_ID = 0, M_NAME = 4, M_GOAL_TEXT = 8, M_GOAL_KIND = 0x10, M_GOAL_COUNT = 0x14,
                    M_DURATION = 0x18, M_LEVEL = 0x20, M_REWARD = 0x24, M_COST = 0x44;

constexpr uintptr_t P_CASH = 0x74c;
constexpr uintptr_t P_PROGRESS = 0xf4c;
constexpr uintptr_t P_ACTIVE = 0x1864;
constexpr uintptr_t P_START = 0x1868;

constexpr uintptr_t IMG_LAN = 0x17d5c60;
constexpr int32_t LAN_MIN_LEVEL = 74;

using RankFn = uint32_t (*)(uint8_t *profile);
using CanFn = uint8_t (*)(uint8_t *owner, uint8_t *mission, int flag);

template <typename T> [[gnu::always_inline]] inline void put(void *p, uintptr_t off, T v) {
    *reinterpret_cast<T *>(static_cast<uint8_t *>(p) + off) = v;
}

[[gnu::always_inline]] inline uintptr_t native(void *s, int k) {
    return rd<uintptr_t>(s, S_NATIVES + 8u * static_cast<uintptr_t>(k));
}

// Appends text to the shared buffer, never past TEXT_MAX characters, always NUL-terminated.
struct Out {
    char *b;
    int n;
    U3X_FN void ch(char c) {
        if (n < TEXT_MAX) b[n++] = c;
        b[n] = 0;
    }
    U3X_FN void str(const char *t) {
        while (*t) ch(*t++);
    }
    // magnitude with optional sign and optional thousands commas
    U3X_FN void num(uint32_t mag, bool negative, bool commas) {
        char t[10];
        int k = 0;
        do {
            t[k++] = static_cast<char>('0' + mag % 10u);
            mag /= 10u;
        } while (mag);
        if (negative) ch('-');
        while (k) {
            --k;
            ch(t[k]);
            if (commas && k && k % 3 == 0) ch(',');
        }
    }
};

U3X_FN void put_signed(Out &o, int32_t v, bool commas) {
    const uint32_t u = static_cast<uint32_t>(v);
    if (v < 0) o.num(0u - u, true, commas);
    else o.num(u, false, commas);
}

// The set the current page and tab ask for.
U3X_FN int32_t wanted_set(uint32_t tab) {
    if (tab == TAB_SET1) return 1;
    if (tab == TAB_SET2) return 2;
    return 0;
}

// Rule 6.6: the player's level.
U3X_FN int32_t player_level(uintptr_t base, void *s, uint8_t *pr) {
    int32_t level = u3x_player_level(base, s, pr);
    const uintptr_t rank_fn = native(s, 21);
    if (pr && rank_fn) {
        const int32_t rank = static_cast<int32_t>(reinterpret_cast<RankFn>(rank_fn)(pr));
        if (rank > level) level = rank;
    }
    if (at<uint8_t>(base + IMG_LAN) && level < LAN_MIN_LEVEL) level = LAN_MIN_LEVEL;
    return level;
}

// Rule 6.8: required level above level + 1 (wrapping).
U3X_FN bool too_low(const uint8_t *m, int32_t level) {
    const int32_t limit = static_cast<int32_t>(static_cast<uint32_t>(level) + 1u);
    return rd<int32_t>(m, M_LEVEL) > limit;
}

struct Player {
    uint8_t *profile;
    uint32_t active;
    uint32_t cash;
    int32_t level;
};

// Operation 2: the row's text for the asked slot.
U3X_FN void row_text(uintptr_t base, int32_t *ev, void *s, const uint8_t *m, const Player &p) {
    const uint32_t slot = rd<uint32_t>(ev, EV_TEXT_SLOT);
    char *buf = static_cast<char *>(s) + S_TEXT;
    Out o{buf, 0};
    const char *answer = buf;

    if (slot == SLOT_NAME) {
        answer = u3h_text(base, s, rd<uint32_t>(m, M_NAME));
    } else if (slot == SLOT_LEVEL) {
        o.str(too_low(m, p.level) ? col_red : col_green);
        put_signed(o, rd<int32_t>(m, M_LEVEL), false);
    } else if (slot == SLOT_COST) {
        const uint32_t cost = rd<uint32_t>(m, M_COST);
        o.str(p.cash < cost ? col_red : col_green);
        o.str(dollar);
        o.num(cost, false, true);
    } else if (slot == SLOT_REWARD) {
        o.str(col_green);
        o.str(dollar);
        put_signed(o, rd<int32_t>(m, M_REWARD), true);
    } else if (slot == SLOT_DURATION) {
        const int32_t n = rd<int32_t>(m, M_DURATION);
        u3h_text_num(base, s, buf, 0x40, n == 1 ? TXT_MINUTE : TXT_MINUTES, n);
        u3x_x79_num(buf, n);
    } else if (slot == SLOT_GOAL) {
        u3h_text_num(base, s, buf, 0x100, rd<uint32_t>(m, M_GOAL_TEXT), rd<int32_t>(m, M_GOAL_COUNT));
    } else if (slot == SLOT_GOAL_COUNT) {
        const int32_t count = rd<int32_t>(m, M_GOAL_COUNT);
        if (rd<uint32_t>(m, M_GOAL_KIND) == GOAL_KIND_TEXT) u3h_text_num(base, s, buf, 0x80, TXT_GOAL_COUNT, count);
        else put_signed(o, count, false);
    } else if (slot == SLOT_TIME_LEFT) {
        if (rd<uint32_t>(m, M_ID) != p.active) return;
        u3x_mission_time_text(base, s, u3x_mission_seconds_left(p.profile), buf);
    } else {
        return;
    }
    put<const char *>(ev, EV_TEXT, answer);
}

// Operation 4: the row's status icon (image slot 0 only).
U3X_FN void row_icon(uintptr_t base, int32_t *ev, const uint8_t *m, const Player &p) {
    if (rd<int32_t>(ev, EV_IMAGE_SLOT) != 0) return;
    const uint32_t id = rd<uint32_t>(m, M_ID);
    const char *tex = nullptr;
    if (u3x_mission_finished(p.profile, id)) tex = tex_check;
    else if (id == p.active) tex = tex_star;
    else if (too_low(m, p.level)) tex = tex_locked;
    if (tex) u3h_set_icon(base, ev, u3h_crc_sid(tex));
}

// Operation 11: a value of the row's mission.
U3X_FN void row_value(int32_t *ev, const uint8_t *m, const Player &p) {
    const uint32_t what = rd<uint32_t>(ev, EV_VALUE_ID);
    const uint32_t id = rd<uint32_t>(m, M_ID);
    const bool is_active = id == p.active;
    int32_t v;
    if (what == VAL_IS_ACTIVE) v = is_active ? 1 : 0;
    else if (what == VAL_GOAL_COUNT) v = rd<int32_t>(m, M_GOAL_COUNT);
    else if (what == VAL_PROGRESS) v = (is_active && p.active != 0) ? rd<int32_t>(p.profile, P_PROGRESS) : 0;
    else if (what == VAL_COMPLETED) v = u3x_mission_finished(p.profile, id);
    else return;
    put<int32_t>(ev, EV_VALUE, v);
}

// Operation 0x16: the click on the selected row opens the cancel or the take dialog.
U3X_FN void click(uintptr_t base, void *s, uint8_t *obj, const uint8_t *set, const Player &p) {
    uint8_t *missions = rd<uint8_t *>(set, SET_MISSIONS);
    const uint32_t sel = rd<uint32_t>(obj, OBJ_SELECTED);
    if (!missions || sel >= rd<uint32_t>(set, SET_COUNT)) return;
    uint8_t *m = missions + static_cast<uintptr_t>(sel) * MISSION_SIZE;
    if (rd<uint32_t>(m, M_ID) == p.active) {
        u3h_show_dialog(base, s, DLG_CANCEL_BODY, DLG_TITLE, DLG_CANCEL_ACTION, DLG_BUTTONS, DLG_CANCEL_EXTRA, 0);
        return;
    }
    const uintptr_t can = native(s, 39);
    if (!can || !reinterpret_cast<CanFn>(can)(obj, m, 0)) return;
    u3h_show_dialog(base, s, p.active ? DLG_TAKE_BODY_SWAP : DLG_TAKE_BODY_FREE, DLG_TITLE, DLG_TAKE_ACTION,
                    DLG_BUTTONS, DLG_TAKE_EXTRA, 0);
}

// The list source (section 6).
U3X_FN int source(uintptr_t base, int32_t *ev, void *s) {
    const uint8_t *desc = rd<const uint8_t *>(ev, EV_DESC);
    if (!desc || rd<uint32_t>(desc, DESC_TAG) != LIST_TAG) return 0;
    if (u3h_gate_closed(base, ev)) return 1;

    // 6.3: which set is shown
    put<uint64_t>(s, S_BASE, static_cast<uint64_t>(base));
    uint8_t *obj = u3x_mission_obj(base);
    int32_t shown = rd<int32_t>(s, S_SHOWN);
    if (u3h_active_page(base) == PAGE_MISSIONS) {
        const int32_t wanted = wanted_set(u3h_current_tab(base, s));
        if (wanted != shown) {
            put<int32_t>(obj, OBJ_SELECTED, 0);
            shown = wanted;
            put<int32_t>(s, S_SHOWN, shown);
        }
    }
    put<int32_t>(obj, OBJ_SHOWN, shown);

    const uint32_t op = rd<uint32_t>(ev, 0);
    const uint8_t *set = u3x_mission_set(base, s, shown);
    if (!set) {
        if (op == 6) put<int32_t>(ev, EV_ROW, -1);
        return 1;
    }

    // 6.5: the buffer is empty unless this request composes a text
    static_cast<char *>(s)[S_TEXT] = 0;

    const uint32_t count = rd<uint32_t>(set, SET_COUNT);
    if (op == 5) {
        put<int32_t>(ev, EV_ROW, rd<int32_t>(obj, OBJ_SELECTED));
        return 1;
    }
    if (op == 6) {
        put<int32_t>(ev, EV_ROW, static_cast<int32_t>(count - 1u));
        return 1;
    }
    if (op == 10) {
        put<int32_t>(obj, OBJ_SELECTED, rd<int32_t>(ev, EV_ROW));
        return 1;
    }
    if (op != 2 && op != 4 && op != 11 && op != 0x16) return 1;

    Player p;
    p.profile = u3x_mission_profile(base);
    p.active = p.profile ? rd<uint32_t>(p.profile, P_ACTIVE) : 0u;
    p.cash = p.profile ? rd<uint32_t>(p.profile, P_CASH) : 0u;
    p.level = player_level(base, s, p.profile);

    if (op == 0x16) {
        click(base, s, obj, set, p);
        return 1;
    }

    // 6.7: the row's mission
    uint8_t *missions = rd<uint8_t *>(set, SET_MISSIONS);
    const int32_t row = rd<int32_t>(ev, EV_ROW);
    if (!missions || row < 0 || static_cast<uint32_t>(row) >= count) return 1;
    const uint8_t *m = missions + static_cast<uintptr_t>(static_cast<uint32_t>(row)) * MISSION_SIZE;

    if (op == 2) row_text(base, ev, s, m, p);
    else if (op == 4) row_icon(base, ev, m, p);
    else row_value(ev, m, p);
    return 1;
}

// Taking a mission (section 7).
using DoneFn = int (*)(uint8_t *profile, uint32_t id);
using ClockFn = int64_t (*)(int64_t *out);

U3X_FN int take(uint8_t *owner, uint8_t *profile, const uint8_t *set, uint32_t row, CanFn can, DoneFn done,
                ClockFn clock) {
    if (!profile || !set || !can) return 0;
    uint8_t *missions = rd<uint8_t *>(set, SET_MISSIONS);
    if (!missions || row >= rd<uint32_t>(set, SET_COUNT)) return 0;
    uint8_t *m = missions + static_cast<uintptr_t>(row) * MISSION_SIZE;
    if (!can(owner, m, 0)) return 0;
    const uint32_t id = rd<uint32_t>(m, M_ID);
    if (done(profile, id) != 0) return 0;

    put<uint32_t>(profile, P_ACTIVE, id);
    put<int32_t>(profile, P_PROGRESS, 0);
    if (clock) put<uint32_t>(profile, P_START, static_cast<uint32_t>(clock(nullptr)));
    return 1;
}

}  // namespace mission_list
}  // namespace

extern "C" U3X_FN int u3x_missions_source(uintptr_t base, int32_t *ev, void *s) {
    return mission_list::source(base, ev, s);
}

extern "C" U3X_FN int u3x_take_mission(uint8_t *owner, uint8_t *profile, const uint8_t *set, uint32_t row,
                                      uint8_t (*can)(uint8_t *owner, uint8_t *mission, int flag),
                                      int (*done)(uint8_t *profile, uint32_t id), int64_t (*clock)(int64_t *out)) {
    return mission_list::take(owner, profile, set, row, can, done, clock);
}
