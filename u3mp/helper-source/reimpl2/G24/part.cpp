// G24: the kickbacks list (medal kickbacks), its row icons, and the lock-status icon.
// Written from spec/G24_kickbacks.md (names and layouts shared with G23_boosters.md).

extern "C" {
// the C part, other groups, existing exports
int u3h_gate_closed(uintptr_t base, int32_t *ev);
int u3h_sym_ready(uintptr_t base, void *s, uint32_t id);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
void u3h_text_num(uintptr_t base, void *s, char *buf, uint32_t size, uint32_t id, int32_t value);
const char *u3h_fmt(void *s, const char *format, int64_t a0, const char *s0, const char *s1, const char *s2);
int32_t u3h_icon_index(uintptr_t base, uint32_t id);
void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);
void u3x_icon_answer(int32_t *ev, int32_t kind, int32_t a, int32_t b, int32_t c, int32_t index);
void u3h_k49_kickback(uintptr_t base, void *s, uint32_t user, int coop, int32_t row);
int u3x_booster_unlocked(void *s, uint32_t user, uint32_t id);
void *u3x_unlock_entry(uintptr_t base, void *s, uint32_t id);
uint32_t u3h_crc_sid(const char *name);

// this group
int u3x_kickback_source(uintptr_t base, int32_t *ev, void *s);
void u3x_kickback_icons(uintptr_t base, void *s, int32_t *ev, int32_t row, int coop, uint32_t user, uint8_t *profile,
                        int32_t loadout);
uint8_t *u3x_kickback_nth(void *s, int32_t n, int coop);
int32_t u3x_kickback_count(void *s, int coop);
uint8_t *u3x_kickback_by_id(void *s, uint32_t id);
uint32_t u3x_unlock_icon(int status);
}

namespace g24 {

// texture names of the icons; the icon id is the string id of the name
U3X_RO const char ICON_CAN_BUY[] = "general/net/menu-icons/money";
U3X_RO const char ICON_CANNOT_BUY[] = "general/net/menu-icons/money-slashed";
U3X_RO const char ICON_LOCKED[] = "general/net/menu-icons/icon-locked";

constexpr uint32_t KICKBACK_TABLE = 0xd9f6ada2;     // script symbol

using Symbol = uint8_t *(*)(uint32_t id);                                             // native 13

// native k of the state object (may be null)
template <typename F> [[gnu::always_inline]] inline F native(void *s, int k) {
    return rd<F>(s, 768 + 8 * static_cast<uintptr_t>(k));
}

// ---- the kickback table (game data, read on every call)

struct Table {
    uint8_t *entries;   // 0x28 bytes each
    uint32_t count;     // 0 when there is nothing to walk
};

[[gnu::always_inline]] inline uint8_t *entry_at(const Table &t, uint32_t i) { return t.entries + 0x28 * static_cast<uintptr_t>(i); }
[[gnu::always_inline]] inline uint32_t id_of(const uint8_t *entry) { return rd<uint32_t>(entry, 0); }
[[gnu::always_inline]] inline uint32_t kind_flag(int coop) { return coop ? 2u : 1u; }

U3X_FN static Table table(void *s) {
    Table t = {nullptr, 0};
    const Symbol symbol = native<Symbol>(s, 13);
    uint8_t *data = symbol ? symbol(KICKBACK_TABLE) : nullptr;
    if (data && rd<uint8_t *>(data, 8)) {
        t.entries = rd<uint8_t *>(data, 8);
        t.count = rd<uint32_t>(data, 0);
    }
    return t;
}

}  // namespace g24

extern "C" {

// which UI icon stands for unlock status 1, 2, 3 (0 for every other status)
U3X_FN uint32_t u3x_unlock_icon(int status) {
    if (status == 1) return u3h_crc_sid(g24::ICON_CAN_BUY);
    if (status == 2) return u3h_crc_sid(g24::ICON_CANNOT_BUY);
    if (status == 3) return u3h_crc_sid(g24::ICON_LOCKED);
    return 0;
}

// entry number n (from 0) of the co-op or the competitive list
U3X_FN uint8_t *u3x_kickback_nth(void *s, int32_t n, int coop) {
    const g24::Table t = g24::table(s);
    if (n < 0) return nullptr;
    const uint32_t flag = g24::kind_flag(coop);
    for (uint32_t i = 0; i < t.count; ++i) {
        uint8_t *entry = g24::entry_at(t, i);
        if (!(rd<uint32_t>(entry, 0x20) & flag)) continue;
        if (n == 0) return entry;
        --n;
    }
    return nullptr;
}

U3X_FN int32_t u3x_kickback_count(void *s, int coop) {
    const g24::Table t = g24::table(s);
    const uint32_t flag = g24::kind_flag(coop);
    int32_t found = 0;
    for (uint32_t i = 0; i < t.count; ++i)
        if (rd<uint32_t>(g24::entry_at(t, i), 0x20) & flag) ++found;
    return found;
}

// the first entry with this id, whatever list it is in
U3X_FN uint8_t *u3x_kickback_by_id(void *s, uint32_t id) {
    const g24::Table t = g24::table(s);
    for (uint32_t i = 0; i < t.count; ++i)
        if (g24::id_of(g24::entry_at(t, i)) == id) return g24::entry_at(t, i);
    return nullptr;
}

}  // extern "C"
