// G27: the treasures lists (treasure sets of a tab with a preview, the treasures of the chosen set, the "found in"
// line). Written from spec\G27_treasures.md; uses the shared tools of CONVENTIONS.h.

extern "C" {
// C part and other groups
int u3h_gate_closed(uintptr_t base, int32_t *ev);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
int32_t u3h_icon_index(uintptr_t base, uint32_t id);
void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);
int u3h_show(uintptr_t base, void *s, uint32_t page, int silent);
uint8_t *u3h_player_profile(uintptr_t base);
uint32_t u3h_crc_sid(const char *name);
uint8_t *u3x_sym_table(void *s, uint32_t id);
uint8_t *u3x_treasure_entry(void *s, uint32_t index);

// this group
int u3x_treasures_source(uintptr_t base, int32_t *ev, void *s);
int u3x_treasure_items_source(uintptr_t base, int32_t *ev, void *s);
void u3x_treasure_build_sets(void *s, int32_t group);
void u3x_treasure_build_items(void *s, uint32_t set);
uint8_t *u3x_treasure_set_entry(void *s, int32_t row);
uint8_t *u3x_treasure_tab(uintptr_t base, void *s);
void u3x_x66_subst(char *o, char *end, const char *t, const char *a, const char *b, const char *c);
void u3x_x66_found(uintptr_t base, int32_t *ev, void *s);
}

namespace g27 {

// script symbols
constexpr uint32_t SYM_SETS = 0xf1f296cbu;
constexpr uint32_t SYM_TREASURES = 0xb114fe00u;
constexpr uint32_t SYM_TABS = 0xf1514340u;

// page id
constexpr uint32_t PAGE_SETS = 0xda577facu;

// entry sizes of the script tables
constexpr uintptr_t SET_SIZE = 0xc, TREASURE_SIZE = 0x68, TAB_ROW_SIZE = 0x20, TAB_SIZE = 0xc;

constexpr uint32_t MAX_ROWS = 256;

// the treasure list state at s + 0x3a00 (layout fixed)
struct ListState {
    uint8_t set_row[MAX_ROWS];         // set table index of each set row
    uint32_t set_count;
    uint16_t treasure_row[MAX_ROWS];   // treasure table index of each treasure row
    uint32_t treasure_count;
    int32_t selected;                  // highlighted set row
    uint32_t chosen_set;               // set id shown by the treasure list page
};
static_assert(sizeof(ListState) == 0x310);

[[gnu::always_inline]] inline ListState &state(void *s) {
    return *reinterpret_cast<ListState *>(static_cast<uint8_t *>(s) + 0x3a00);
}

// a u32 field of set entry `index`: its byte position in the set table is a 32-bit number (wraps at 4 GB)
[[gnu::always_inline]] inline uint32_t set_field(const uint8_t *entries, uint32_t index, uint32_t field) {
    return rd<uint32_t>(entries, static_cast<uint32_t>(static_cast<uint32_t>(SET_SIZE) * index + field));
}

}  // namespace g27

extern "C" {

// the set rows: every set of a group, in table order
U3X_FN void u3x_treasure_build_sets(void *s, int32_t group) {
    const uint8_t *table = u3x_sym_table(s, g27::SYM_SETS);
    g27::ListState &st = g27::state(s);
    st.set_count = 0;
    if (!table) return;
    const uint8_t *entries = rd<const uint8_t *>(table, 8);
    if (!entries) return;
    const uint32_t count = rd<uint32_t>(table, 0);
    uint32_t rows = 0;
    for (uint32_t i = 0; i < count && rows < g27::MAX_ROWS; ++i)
        if (static_cast<int32_t>(g27::set_field(entries, i, 8)) == group) st.set_row[rows++] = static_cast<uint8_t>(i);
    st.set_count = rows;
}

// the treasure rows: every treasure of a set, in table order
U3X_FN void u3x_treasure_build_items(void *s, uint32_t set) {
    const uint8_t *table = u3x_sym_table(s, g27::SYM_TREASURES);
    g27::ListState &st = g27::state(s);
    st.treasure_count = 0;
    if (!table) return;
    const uint8_t *entry = rd<const uint8_t *>(table, 8);
    if (!entry) return;
    const uint32_t count = rd<uint32_t>(table, 0);
    uint32_t rows = 0;
    for (uint32_t i = 0; i < count && rows < g27::MAX_ROWS; ++i, entry += g27::TREASURE_SIZE)
        if (rd<uint32_t>(entry, 0x2c) == set) st.treasure_row[rows++] = static_cast<uint16_t>(i);
    st.treasure_count = rows;
}

// the set entry a set row stands for, or null
U3X_FN uint8_t *u3x_treasure_set_entry(void *s, int32_t row) {
    uint8_t *table = u3x_sym_table(s, g27::SYM_SETS);
    const g27::ListState &st = g27::state(s);
    if (!table || row < 0 || static_cast<uint32_t>(row) >= st.set_count) return nullptr;
    const uint32_t index = st.set_row[row];
    if (index >= rd<uint32_t>(table, 0)) return nullptr;
    return rd<uint8_t *>(table, 8) + g27::SET_SIZE * index;
}

// the selected tab of the sets page (the row of the page for the current LAN value decides), or null
U3X_FN uint8_t *u3x_treasure_tab(uintptr_t base, void *s) {
    const uint8_t *table = u3x_sym_table(s, g27::SYM_TABS);
    if (!table) return nullptr;
    const uint8_t *row = rd<const uint8_t *>(table, 8);
    if (!row) return nullptr;
    const uint32_t lan = at<uint8_t>(base + 0x17d5c60);
    for (uint32_t left = rd<uint32_t>(table, 0); left; --left, row += g27::TAB_ROW_SIZE) {
        if (rd<uint32_t>(row, 0) != g27::PAGE_SETS || rd<uint32_t>(row, 4) != lan) continue;
        uint8_t *tabs = rd<uint8_t *>(row, 0x10);
        const int32_t selected = rd<int32_t>(row, 0x18);
        if (!tabs || selected < 0) return nullptr;
        return tabs + g27::TAB_SIZE * static_cast<uintptr_t>(selected);
    }
    return nullptr;
}
}  // extern "C"
