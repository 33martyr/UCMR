// g27-treasures: the multiplayer treasures lists and the "found in" line.
// Written from spec/G27_treasures.md only. Appended to u3x_fixes.cpp (CONVENTIONS.h tools in scope).

extern "C" int u3h_gate_closed(uintptr_t base, int32_t *ev);
extern "C" const char *u3h_text(uintptr_t base, void *s, uint32_t id);
extern "C" int32_t u3h_icon_index(uintptr_t base, uint32_t id);
extern "C" void u3h_set_icon(uintptr_t base, int32_t *ev, uint32_t id);
extern "C" int u3h_show(uintptr_t base, void *s, uint32_t page, int silent);
extern "C" uint8_t *u3h_player_profile(uintptr_t base);
extern "C" uint32_t u3h_crc_sid(const char *name);
extern "C" uint8_t *u3x_sym_table(void *s, uint32_t id);
extern "C" uint8_t *u3x_treasure_entry(void *s, uint32_t index);
extern "C" void u3x_treasure_build_sets(void *s, int32_t group);
extern "C" void u3x_treasure_build_items(void *s, uint32_t set);
extern "C" uint8_t *u3x_treasure_set_entry(void *s, int32_t row);
extern "C" uint8_t *u3x_treasure_tab(uintptr_t base, void *s);

extern "C" int u3x_treasures_source(uintptr_t base, int32_t *ev, void *s);
extern "C" int u3x_treasure_items_source(uintptr_t base, int32_t *ev, void *s);
extern "C" void u3x_x66_found(uintptr_t base, int32_t *ev, void *s);
extern "C" void u3x_x66_subst(char *o, char *end, const char *t, const char *a, const char *b, const char *c);

namespace g27_lists {

U3X_RO const char k_empty[] = {0};
U3X_RO const char k_slash[] = {'/', 0};

// script tables
constexpr uint32_t SYM_SETS = 0xf1f296cbu, SYM_TREASURES = 0xb114fe00u, SYM_MAPS = 0x0dec97a4u, SYM_RULES = 0xf985c7b6u;
constexpr uint32_t SET_SIZE = 0xc, TREASURE_SIZE = 0x68, MAP_SIZE = 0x98, RULE_SIZE = 0x58;
// source tags, page, list-state layout
constexpr uint32_t TAG_SETS = 0x4c414ed4u, TAG_ITEMS = 0x4c414ed5u, PAGE_ITEMS = 0xecfa738au;
constexpr uintptr_t LIST = 0x3a00, L_SETS_N = 0x100, L_ROWS = 0x104, L_N = 0x304, L_SEL = 0x308, L_CHOSEN = 0x30c;
constexpr uintptr_t S_SHOWFN = 648, S_BASE = 760, S_FOUND = 0x2b00, S_SHARED = 0x2c80;
constexpr uint32_t FOUND_ROOM = 230;
// ids
constexpr uint32_t TAB_GROUP2 = 0x49d4b22du, TAB_GROUP3 = 0x5baab3cdu;
constexpr uint32_t SLOT_NAME = 0, SLOT_OWNED = 1, SLOT_FOUND = 4, SLOT_PNAME = 0x0843d4adu, SLOT_PDESC = 0x0a56c0abu;
constexpr uint32_t IMG_TAB = 0xf5a294f3u, IMG_CHECK = 0x21981e34u, VAL_CELLS = 0xbcf5ea24u, ICON_CHECK = 0x08208d0au;
constexpr uint32_t T_FOUND_MAP = 0xdcdd1012u, T_FOUND = 0x2b3ffa5bu, T_ADVENTURE = 0x35561665u, T_HUNTER = 0xd5fc28f0u;
constexpr uint32_t T_ANY = 0x85a5bbbeu, T_NORMAL = 0x14956c33u, T_CRUSHING = 0x87d40e88u;
// game's treasure list
constexpr uintptr_t G_TABLE = 0x1b6aa38, G_ROWS = 0x1b6aa40, G_COUNT = 0x1b6ac40, G_SOURCE = 0x759ba0;

U3X_FN uint8_t *list_of(void *s) { return static_cast<uint8_t *>(s) + LIST; }
U3X_FN uint32_t &word_of(void *p, uintptr_t off) { return *reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(p) + off); }
U3X_FN void answer(int32_t *ev, const char *t) { *reinterpret_cast<const char **>(reinterpret_cast<uint8_t *>(ev) + 0x40) = t; }

// entries of a table header (null when the table or its entries pointer is missing)
U3X_FN uint8_t *entries_of(const uint8_t *table) { return table ? rd<uint8_t *>(table, 8) : nullptr; }

// name text of the last set-table entry with set id `set`, or null
U3X_FN const char *set_name(uintptr_t base, void *s, uint32_t set) {
    const uint8_t *table = u3x_sym_table(s, SYM_SETS);
    const uint8_t *e = entries_of(table);
    if (!e) return nullptr;
    const uint32_t count = rd<uint32_t>(table, 0);
    const uint8_t *found = nullptr;
    for (uint32_t i = 0; i < count; ++i)
        if (rd<uint32_t>(e, uintptr_t(i) * SET_SIZE) == set) found = e + uintptr_t(i) * SET_SIZE;
    return found ? u3h_text(base, s, rd<uint32_t>(found, 4)) : nullptr;
}

U3X_FN bool owned(const uint8_t *profile, uint32_t index) {
    return profile && index < 0x400 && profile[0xacc + index] != 0;
}

U3X_FN void show_icon(uintptr_t base, int32_t *ev, uint32_t id) {
    if (u3h_icon_index(base, id) >= 0) u3h_set_icon(base, ev, id);
}

// writes v in decimal at o, returns the end
U3X_FN char *put_dec(char *o, uint32_t v) {
    char t[12];
    int k = 0;
    do { t[k++] = static_cast<char>('0' + v % 10); v /= 10; } while (v);
    while (k) *o++ = t[--k];
    return o;
}

// first 63 characters of src into the 64-byte buffer dst, always NUL-ended (null src = empty text)
U3X_FN const char *cut63(char *dst, const char *src) {
    uint32_t n = 0;
    if (src)
        for (; n < 63 && src[n] != 0; ++n) dst[n] = src[n];
    dst[n] = 0;
    return dst;
}

// treasure row shown by preview request row r: <0 empty cell, >=n no cell
U3X_FN int64_t preview_row(int32_t r, uint32_t n) {
    return n < 4 ? int64_t(r) - int64_t(4 - n) : int64_t(r);
}

// "owned / total" of the set behind entry `set_entry`, composed in the shared buffer
U3X_FN const char *owned_total(uintptr_t base, void *s, const uint8_t *set_entry) {
    const uint32_t set = rd<uint32_t>(set_entry, 0);
    const uint8_t *table = u3x_sym_table(s, SYM_TREASURES);
    const uint8_t *e = entries_of(table);
    const uint8_t *profile = u3h_player_profile(base);
    uint32_t own = 0, total = 0;
    if (e) {
        const uint32_t count = rd<uint32_t>(table, 0);
        for (uint32_t i = 0; i < count; ++i) {
            if (rd<uint32_t>(e, uintptr_t(i) * TREASURE_SIZE + 0x2c) != set) continue;
            ++total;
            if (owned(profile, i)) ++own;
        }
    }
    char *const buf = static_cast<char *>(s) + S_SHARED;
    char *o = put_dec(buf, own);
    *o++ = k_slash[0];
    o = put_dec(o, total);
    *o = 0;
    return buf;
}

U3X_FN void row_text(uintptr_t base, int32_t *ev, void *s) {
    const int32_t r = ev[1];
    const uint32_t slot = static_cast<uint32_t>(ev[0x15]);
    if (slot == SLOT_NAME) {
        const uint8_t *se = u3x_treasure_set_entry(s, r);
        if (se) answer(ev, u3h_text(base, s, rd<uint32_t>(se, 4)));
    } else if (slot == SLOT_OWNED) {
        const uint8_t *se = u3x_treasure_set_entry(s, r);
        if (se) answer(ev, owned_total(base, s, se));
    } else if (slot == SLOT_FOUND) {
        u3x_x66_found(base, ev, s);
    } else if (slot == SLOT_PNAME || slot == SLOT_PDESC) {
        uint8_t *list = list_of(s);
        const uint32_t n = word_of(list, L_N);
        const int64_t p = preview_row(r, n);
        if (p < 0) { answer(ev, k_empty); return; }
        if (p >= int64_t(n)) return;
        const uint8_t *te = u3x_treasure_entry(s, rd<uint16_t>(list, L_ROWS + uintptr_t(p) * 2));
        if (te) answer(ev, u3h_text(base, s, rd<uint32_t>(te, slot == SLOT_PNAME ? 0 : 0x18)));
    }
}

U3X_FN void row_picture(uintptr_t base, int32_t *ev, void *s) {
    const uint32_t slot = static_cast<uint32_t>(ev[0x14]);
    if (slot == IMG_TAB) {
        const uint8_t *tab = u3x_treasure_tab(base, s);
        if (tab) show_icon(base, ev, rd<uint32_t>(tab, 4));
    } else if (slot == IMG_CHECK) {
        uint8_t *list = list_of(s);
        const uint32_t n = word_of(list, L_N);
        const int64_t p = preview_row(ev[1], n);
        if (p < 0 || p >= int64_t(n)) return;
        if (owned(u3h_player_profile(base), rd<uint16_t>(list, L_ROWS + uintptr_t(p) * 2))) show_icon(base, ev, ICON_CHECK);
    }
}

U3X_FN void refresh_sets(uintptr_t base, void *s) {
    const uint8_t *tab = u3x_treasure_tab(base, s);
    if (!tab) return;
    const uint32_t id = rd<uint32_t>(tab, 0);
    u3x_treasure_build_sets(s, id == TAB_GROUP2 ? 2 : id == TAB_GROUP3 ? 3 : 1);
    uint8_t *list = list_of(s);
    const uint8_t *se = u3x_treasure_set_entry(s, static_cast<int32_t>(word_of(list, L_SEL)));
    if (se) u3x_treasure_build_items(s, rd<uint32_t>(se, 0));
    else word_of(list, L_N) = 0;
}

U3X_FN void click_set(uintptr_t base, int32_t *ev, void *s) {
    const uint8_t *se = u3x_treasure_set_entry(s, ev[0x17]);
    if (!se) return;
    const uint32_t set = rd<uint32_t>(se, 0);
    word_of(list_of(s), L_CHOSEN) = set;
    u3x_treasure_build_items(s, set);
    if (rd<void *>(s, S_SHOWFN)) u3h_show(base, s, PAGE_ITEMS, 0);
}

// the source tag of a request, or 0 without a descriptor
U3X_FN uint32_t tag_of(const int32_t *ev) {
    const uint8_t *d = rd<const uint8_t *>(ev, 0x98);
    return d ? rd<uint32_t>(d, 0x1c) : 0;
}


U3X_FN void subst(char *o, char *end, const char *t, const char *a, const char *b, const char *c) {
    if (end <= o) { *o = 0; return; }
    const uintptr_t room = static_cast<uintptr_t>(end - o);
    uintptr_t n = 0;
    while (*t && n < room) {
        const char *piece = nullptr;
        if (t[0] == '[' && t[1] == 'T' && t[2] == 'E' && t[3] == 'X' && t[4] == 'T') {
            if (t[5] == ']') { piece = a; t += 6; }        // [TEXT]
            else if (t[5] == '2') { piece = b; t += 7; }   // [TEXT2 + one more character
            else { piece = c; t += 7; }                    // [TEXT + selector + one more character
        }
        if (!piece) { o[n++] = *t++; continue; }
        while (*piece && n < room) o[n++] = *piece++;
    }
    o[n] = 0;
}

U3X_FN void found_line(uintptr_t base, int32_t *ev, void *s) {
    uint8_t *list = list_of(s);
    if (word_of(list, L_N) == 0) return;
    const uint8_t *te = u3x_treasure_entry(s, rd<uint16_t>(list, L_ROWS));
    if (!te) return;
    const uint32_t map_id = rd<uint32_t>(te, 0x34);
    const int32_t type = rd<int32_t>(te, 0x38);
    const int32_t diff = rd<int32_t>(te, 0x3c);

    const uint8_t *map = nullptr;
    const uint8_t *maps = u3x_sym_table(s, SYM_MAPS);
    if (const uint8_t *e = entries_of(maps)) {
        const uint32_t count = rd<uint32_t>(maps, 0);
        for (uint32_t i = 0; i < count && !map; ++i)
            if (rd<uint32_t>(e, uintptr_t(i) * MAP_SIZE) == map_id) map = e + uintptr_t(i) * MAP_SIZE;
    }
    const uint8_t *rule = nullptr;
    const uint8_t *rules = u3x_sym_table(s, SYM_RULES);
    if (const uint8_t *e = entries_of(rules))
        if (type >= 0 && type < rd<int32_t>(rules, 0)) rule = e + uintptr_t(type) * RULE_SIZE;

    char *const buf = static_cast<char *>(s) + S_FOUND;
    if (map) {
        char pa[64], pb[64];
        cut63(pa, rule ? u3h_text(base, s, rd<uint32_t>(rule, 0)) : k_empty);
        cut63(pb, u3h_text(base, s, rd<uint32_t>(map, 4)));
        const char *pc = diff == 1 || diff == 2 ? u3h_text(base, s, T_NORMAL)
                       : diff == 3 || diff == 4 ? u3h_text(base, s, T_CRUSHING) : k_empty;
        u3x_x66_subst(buf, buf + FOUND_ROOM, u3h_text(base, s, T_FOUND_MAP), pa, pb, pc);
        answer(ev, buf);
        return;
    }
    if (type == 21) { answer(ev, u3h_text(base, s, T_ADVENTURE)); return; }
    const char *name = type == 20                          ? u3h_text(base, s, T_HUNTER)
                     : (type == 17 || type == 18) && rule ? u3h_text(base, s, rd<uint32_t>(rule, 0))
                                                          : u3h_text(base, s, T_ANY);
    u3x_x66_subst(buf, buf + FOUND_ROOM, u3h_text(base, s, T_FOUND), name, k_empty, k_empty);
    answer(ev, buf);
}

U3X_FN int sets_source(uintptr_t base, int32_t *ev, void *s) {
    if (tag_of(ev) != TAG_SETS) return 0;
    if (u3h_gate_closed(base, ev)) return 1;
    *reinterpret_cast<uint64_t *>(static_cast<uint8_t *>(s) + S_BASE) = base;
    const int32_t op = ev[0];
    if (!u3x_sym_table(s, SYM_SETS) || !u3x_sym_table(s, SYM_TREASURES)) {
        if (op == 6) ev[1] = -1;
        return 1;
    }
    uint8_t *list = list_of(s);
    if (ev[0x24] == 1 && !(ext_ea()[0] & 8)) {   // the page asks for its title
        if (op == 1)
            if (const char *name = set_name(base, s, word_of(list, L_CHOSEN))) answer(ev, name);
        return 1;
    }
    switch (op) {
    case 2: row_text(base, ev, s); break;
    case 4: row_picture(base, ev, s); break;
    case 5: ev[1] = static_cast<int32_t>(word_of(list, L_SEL)); break;
    case 6: ev[1] = static_cast<int32_t>(word_of(list, L_SETS_N) - 1); break;
    case 9: refresh_sets(base, s); break;
    case 10: word_of(list, L_SEL) = static_cast<uint32_t>(ev[1]); break;
    case 11:
        if (static_cast<uint32_t>(ev[0x13]) == VAL_CELLS) {
            const uint32_t n = word_of(list, L_N);
            ev[0xe] = static_cast<int32_t>(n >= 1 && n <= 3 ? 4 : n);
        }
        break;
    case 0x14: if (ev[0x16] == 1) ev[0xf] = -1; break;
    case 0x16: click_set(base, ev, s); break;
    default: break;
    }
    return 1;
}

U3X_FN int items_source(uintptr_t base, int32_t *ev, void *s) {
    if (tag_of(ev) != TAG_ITEMS) return 0;
    if (u3h_gate_closed(base, ev)) return 1;
    uint8_t *list = list_of(s);
    const int32_t op = ev[0];
    if (op == 1) {
        answer(ev, k_empty);
        if (ev[0x24] == 1)
            if (const char *name = set_name(base, s, word_of(list, L_CHOSEN))) answer(ev, name);
    } else if (op == 9) {
        uint8_t *table = u3x_sym_table(s, SYM_TREASURES);
        if (!table) return 1;
        u3x_treasure_build_items(s, word_of(list, L_CHOSEN));
        const uint32_t n = word_of(list, L_N);
        at<uint8_t *>(base + G_TABLE) = table;
        for (uint32_t i = 0; i < n && i < 256; ++i)
            at<uint16_t>(base + G_ROWS + uintptr_t(i) * 2) = rd<uint16_t>(list, L_ROWS + uintptr_t(i) * 2);
        at<uint32_t>(base + G_COUNT) = n;
    } else {
        game_call<void>(base + G_SOURCE, ev);
    }
    return 1;
}

}  // namespace g27_lists

extern "C" U3X_FN void u3x_x66_subst(char *o, char *end, const char *t, const char *a, const char *b, const char *c) {
    g27_lists::subst(o, end, t, a, b, c);
}
extern "C" U3X_FN void u3x_x66_found(uintptr_t base, int32_t *ev, void *s) { g27_lists::found_line(base, ev, s); }
extern "C" U3X_FN int u3x_treasures_source(uintptr_t base, int32_t *ev, void *s) { return g27_lists::sets_source(base, ev, s); }
extern "C" U3X_FN int u3x_treasure_items_source(uintptr_t base, int32_t *ev, void *s) {
    return g27_lists::items_source(base, ev, s);
}
