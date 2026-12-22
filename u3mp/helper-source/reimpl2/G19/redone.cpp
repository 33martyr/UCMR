// g19-friend-rows: Friends list rows, friend header, players history, players met, match players, friend events.
// Clean-room implementation from spec/G19_friends_rows.md. Placed in u3x_fixes.cpp after the shared tools
// (CONVENTIONS.h) and the project declarations of spec section 3; it includes and declares nothing itself.

namespace g19r {

// ---- literal texts (spec 4.7)
U3X_RO const char k_empty[] = "";
U3X_RO const char k_log_head[] = "Friends list: op ";
U3X_RO const char k_log_tail[] = " asked (first time)";
U3X_RO const char k_dash[] = "- ";
U3X_RO const char k_sep[] = " / ";
U3X_RO const char k_newline_dash[] = "\n- ";
U3X_RO const char k_markup[] = "|@C0xa0a0a0||FB||@R0xffffffff| ";

// ---- session state (spec 5.2): zero at load
U3X_BSS int32_t g_focus_row;
U3X_BSS uint32_t g_noted_ops;

// ---- fixed values
constexpr uintptr_t NF = 0x17caeb0;
constexpr uintptr_t NGM = 0x17cb060;
constexpr uintptr_t PICKED_ID = 0x17c3871;
constexpr uintptr_t OWN_NAME = 0x17d6010;
constexpr uintptr_t LAN_BYTE = 0x17d5c60;
constexpr uintptr_t MP_BYTE = 0x17d5c61;
constexpr uintptr_t PARTY_SESSION_LOCK = 0x17dd584;
constexpr uintptr_t PARTY_LOCK_SETTING = 0x17c3570;
constexpr uint32_t ID_SIZE = 0x24;
constexpr int32_t TEXT_MAX = 255;

constexpr uint32_t TAG_LIST = 0x4c414eae;
constexpr uint32_t TAG_HEADER = 0x4c414e13;
constexpr uint32_t TAB_FRIENDS = 0x6e83df53;
constexpr uint32_t TAB_INVITES = 0x885ef7e9;

constexpr uint32_t TX_ONLINE = 0x51663192;
constexpr uint32_t TX_OFFLINE = 0x6ea711d6;
constexpr uint32_t TX_CAMPAIGN = 0xf461ef26;
constexpr uint32_t TX_TITLE = 0xfd2de693;
constexpr uint32_t TX_OTHER_GAME = 0x953825d0;
constexpr uint32_t TX_PARTY_LOCKED = 0x40d3b7a2;
constexpr uint32_t TX_PARTY_OPEN = 0x052ac89a;
constexpr uint32_t TX_LOBBY = 0x84041d79;
constexpr uint32_t TX_MATCH_ENDED = 0xea3bb70e;
constexpr uint32_t TX_MATCH_ENDS_IN = 0x93ac6446;

// ---- the friend object NF
U3X_FN uint8_t *nf(uintptr_t base) { return reinterpret_cast<uint8_t *>(base + NF); }
U3X_FN bool list_busy(uintptr_t base) { return rd<uint64_t>(nf(base), 0xc8) != 0; }
U3X_FN uint32_t list_count(uintptr_t base) { return rd<uint32_t>(nf(base), 0x00); }
U3X_FN uint8_t *list_entries(uintptr_t base) { return rd<uint8_t *>(nf(base), 0x08); }
U3X_FN void put_u64(uint8_t *p, uintptr_t off, uint64_t v) { *reinterpret_cast<uint64_t *>(p + off) = v; }
U3X_FN void put_u32(uint8_t *p, uintptr_t off, uint32_t v) { *reinterpret_cast<uint32_t *>(p + off) = v; }

// "friend" for the history rules: list not busy and found in it
U3X_FN bool is_friend(uintptr_t base, const uint8_t *id) {
    return !list_busy(base) && u3h_fr_find(base, id) != nullptr;
}

U3X_FN void clear_id(uint8_t *id) {
    for (uint32_t k = 0; k < ID_SIZE; ++k) id[k] = 0;
}

// ---- the list request
U3X_FN bool req_is(const int32_t *ev, uint32_t tag) {
    const uint8_t *desc = rd<const uint8_t *>(ev, 0x98);
    return desc != nullptr && rd<uint32_t>(desc, 0x1c) == tag;
}
U3X_FN void set_text(int32_t *ev, const char *t) {
    *reinterpret_cast<const char **>(reinterpret_cast<uint8_t *>(ev) + 0x40) = t;
}
U3X_FN uint32_t req_slot(const int32_t *ev) { return static_cast<uint32_t>(ev[0x14]); }

U3X_FN void set_image(int32_t *ev, int32_t kind, int32_t value) {
    ev[2] = kind;
    ev[4] = 0;
    ev[5] = 0;
    ev[6] = value;
    ev[7] = 0;
    ev[8] = 0;
    ev[9] = -1;
    ev[10] = 0;
    ev[11] = -1;
    ev[12] = static_cast<int32_t>(F_ONE);
}

// appends text t to buf at position n, never beyond TEXT_MAX characters; keeps buf NUL-terminated
U3X_FN void append(char *buf, int32_t &n, const char *t) {
    while (*t && n < TEXT_MAX) buf[n++] = *t++;
    buf[n] = 0;
}

// ---- script tables (spec 4.3)

U3X_FN const uint8_t *net_game_record(void *s, const uint8_t *pdata) {
    if (!pdata) return nullptr;
    const uint8_t *tbl = u3x_sym_table(s, 0x3b9a067d);
    if (!tbl) return nullptr;
    const int32_t i = static_cast<int16_t>(rd<int32_t>(pdata, 0x14) & 0xffff);
    if (i < 0 || i >= rd<int32_t>(tbl, 0)) return nullptr;
    return rd<const uint8_t *>(tbl, 8) + static_cast<uint32_t>(i) * 0xd0u;
}

U3X_FN void rule_set_of(void *s, const uint8_t *rec, uint32_t &name, uint32_t &icon) {
    name = 0;
    icon = 0;
    const uint8_t *tbl = u3x_sym_table(s, 0xf985c7b6);
    if (!tbl) return;
    const int32_t t = rd<int32_t>(rec, 0xc);
    if (t < 0 || t >= rd<int32_t>(tbl, 0)) return;   // negative types are out of domain: treated as unknown
    const uint8_t *entry = rd<const uint8_t *>(tbl, 8) + static_cast<uint32_t>(t) * 0x58u;
    name = rd<uint32_t>(entry, 0);
    icon = rd<uint32_t>(entry, 8);
}

// the text id of the map name of a net game record; false when there is no map entry
U3X_FN bool map_name_of(void *s, const uint8_t *rec, uint32_t &name) {
    const uint8_t *tbl = u3x_sym_table(s, 0x0dec97a4);
    if (!tbl) return false;
    const int32_t n = rd<int32_t>(tbl, 0);
    const uint8_t *entries = rd<const uint8_t *>(tbl, 8);
    const uint32_t map_id = rd<uint32_t>(rec, 4);
    for (int32_t j = 0; j < n; ++j) {
        const uint8_t *entry = entries + static_cast<uint32_t>(j) * 0x98u;
        if (rd<uint32_t>(entry, 0) == map_id) {
            name = rd<uint32_t>(entry, 4);
            return true;
        }
    }
    return false;
}

// ---- built texts
// one rotating buffer holding the text of id `text` followed by the party suffix of `party`
U3X_FN const char *with_party(uintptr_t base, void *s, uint32_t text, uint8_t party) {
    char suffix[0x80];
    suffix[0] = 0;
    u3x_friend_party_suffix(base, s, suffix, party);
    return u3x_friend_join(u3h_text(base, s, text), suffix);
}

// "seconds still to go" of a match end time, limited to 0 .. 216000
U3X_FN int64_t seconds_left(int64_t end) {
    const uintptr_t fn = rd<uintptr_t>(ext_eb(), 16);
    const int64_t now = fn ? reinterpret_cast<int64_t (*)(void *)>(fn)(nullptr) : 0;
    const int64_t left = static_cast<int64_t>(static_cast<uint64_t>(end) - static_cast<uint64_t>(now));
    if (left < 0) return 0;
    if (left > 216000) return 216000;
    return left;
}

// the match line of the friend header (activity 2); null = nothing
U3X_FN const char *match_line(uintptr_t base, void *s, const uint8_t *pdata, const uint8_t *rec) {
    if (!rec) return nullptr;
    uint32_t map_name = 0;
    if (!map_name_of(s, rec, map_name)) return nullptr;
    uint32_t type_name, type_icon;
    rule_set_of(s, rec, type_name, type_icon);
    const uint32_t t = rd<uint32_t>(rec, 0xc);

    char *buf = u3h_fr_buffer();
    int32_t n = 0;
    buf[0] = 0;
    append(buf, n, k_dash);
    append(buf, n, u3h_text(base, s, map_name));
    append(buf, n, k_sep);
    append(buf, n, u3h_text(base, s, type_name));

    if (t == 4 || t == 11 || t == 16) {   // co-op: difficulty
        append(buf, n, k_sep);
        append(buf, n, game_call<const char *>(base + 0x741600, rd<int32_t>(pdata, 0x18)));
    } else if (t == 8 || t == 9 || t == 13 || t == 17 || t == 18) {
        // map and type only
    } else {                              // rules and time left
        append(buf, n, k_sep);
        append(buf, n, u3h_text(base, s, rd<uint32_t>(rec, 8)));
        append(buf, n, k_newline_dash);
        const int64_t end = rd<int64_t>(pdata, 0x20);
        if (end != 0) {
            char time[0x80];
            for (uint32_t k = 0; k < sizeof(time); ++k) time[k] = 0;
            game_call<void>(base + 0xf33010, reinterpret_cast<void *>(base + 0x17026b8), time, 0x80u, TX_MATCH_ENDS_IN,
                            seconds_left(end), static_cast<int64_t>(0));
            append(buf, n, time);
        }
    }
    return buf;
}

// ---- Friends list helpers
// entry of row r when the row is valid (spec 5.2), else null
U3X_FN uint8_t *valid_row(uintptr_t base, int32_t r) {
    if (list_busy(base) || r < 0 || static_cast<uint32_t>(r) >= list_count(base) || !list_entries(base)) return nullptr;
    return u3h_fr_ent(base, static_cast<uint32_t>(r));
}

U3X_FN const char *row_status(uintptr_t base, void *s, uint8_t *e) {
    const int32_t st = rd<int32_t>(e, 0x1b0);
    if (st == 1) {
        const uint8_t *d = u3h_fr_pdata(base, e);
        if (d && d[4] <= 3) return with_party(base, s, u3x_friend_activity(d[4]), d[5]);
    }
    if (u3h_fr_in_title(e)) return u3h_text(base, s, TX_CAMPAIGN);
    return u3h_text(base, s, st != 0 ? TX_ONLINE : TX_OFFLINE);
}

U3X_FN void row_text(uintptr_t base, int32_t *ev, void *s, uint8_t *e) {
    switch (ev[0x15]) {
    case 0:
        set_text(ev, reinterpret_cast<const char *>(e + 1));
        break;
    case 1:
        set_text(ev, row_status(base, s, e));
        break;
    case 2: {
        const char *second = reinterpret_cast<const char *>(e + 0x1c0);
        if (!second[0]) break;
        char *buf = u3h_fr_buffer();
        int32_t n = 0;
        buf[0] = 0;
        append(buf, n, k_markup);
        append(buf, n, second);
        set_text(ev, buf);
        break;
    }
    default:
        break;
    }
}

U3X_FN void friends_tab(uintptr_t base, int32_t *ev, void *s) {
    switch (ev[0]) {
    case 1:
        set_text(ev, k_empty);
        break;
    case 5:
        ev[1] = g_focus_row;
        break;
    case 6: {
        int32_t last = 0;
        if (!list_busy(base)) {
            last = static_cast<int32_t>(list_count(base) - 1u);
            if (last < 0) last = 0;
        }
        ev[1] = last;
        break;
    }
    case 8:
        ev[1] = 1;
        break;
    case 9:
        u3h_fr_refresh(base);
        break;
    case 10: {
        g_focus_row = ev[1];
        if (uint8_t *e = valid_row(base, ev[1])) u3x_ofetch_want(reinterpret_cast<const char *>(e + 1));
        break;
    }
    case 2:
        if (uint8_t *e = valid_row(base, ev[1])) row_text(base, ev, s, e);
        break;
    case 4:
        if (req_slot(ev) == 0xf5a294f3u) {
            if (uint8_t *e = valid_row(base, ev[1])) u3x_friend_icon(ev, u3x_friend_state_icon(base, e));
        }
        break;
    default:
        break;
    }
}

// ---- friend header helpers
U3X_FN void header_own(uintptr_t base, int32_t *ev, void *s) {
    if (ev[0] == 1) {
        set_text(ev, reinterpret_cast<const char *>(base + OWN_NAME));
    } else if (ev[0] == 2) {
        if (ev[1] == 0) {
            set_text(ev, u3h_text(base, s, TX_TITLE));
        } else if (ev[1] == 1) {
            const bool locked = at<uint8_t>(base + PARTY_SESSION_LOCK) != 0 || at<uint8_t>(base + PARTY_LOCK_SETTING) != 0;
            set_text(ev, u3h_text(base, s, locked ? TX_PARTY_LOCKED : TX_PARTY_OPEN));
        }
    }
}

U3X_FN void header_picture(uintptr_t base, int32_t *ev, void *s, uint8_t *e, const uint8_t *rec) {
    switch (req_slot(ev)) {
    case 0xb81e2263u:
        set_image(ev, 0, 0);
        break;
    case 0x0a071025u:
        if (rec) set_image(ev, 0x24, rd<int32_t>(rec, 4));
        break;
    case 0x57135906u:
        if (rec) {
            uint32_t name, icon;
            rule_set_of(s, rec, name, icon);
            u3h_set_icon_plain(base, ev, icon);
        }
        break;
    case 0x8e39ed40u:
        u3x_friend_icon(ev, u3x_friend_state_icon(base, e));
        break;
    default:
        break;
    }
}

U3X_FN void header_friend(uintptr_t base, int32_t *ev, void *s, uint8_t *e) {
    const int32_t op = ev[0];
    if (op != 1 && op != 2 && op != 4) return;
    if (op == 1) {
        set_text(ev, reinterpret_cast<const char *>(e + 1));
        return;
    }
    const int32_t st = rd<int32_t>(e, 0x1b0);
    const uint8_t *d = u3h_fr_pdata(base, e);
    if (op == 4) {
        header_picture(base, ev, s, e, net_game_record(s, d));
        return;
    }
    if (ev[1] == 0) {   // game line
        if ((d && st == 1) || u3h_fr_in_title(e)) set_text(ev, u3h_text(base, s, TX_TITLE));
        else if (st != 0) set_text(ev, u3h_text(base, s, TX_OTHER_GAME));
        return;
    }
    if (ev[1] != 1 || !d || st != 1) return;   // activity line
    const char *t = nullptr;
    switch (d[4]) {
    case 0:
    case 1:
        t = with_party(base, s, TX_LOBBY, d[5]);
        break;
    case 3:
        t = with_party(base, s, TX_MATCH_ENDED, d[5]);
        break;
    case 2:
        t = match_line(base, s, d, net_game_record(s, d));
        break;
    default:
        break;
    }
    if (t) set_text(ev, t);
}

// ---- the six entry points (bodies; the extern "C" names forward here)

U3X_FN int friend_list(uintptr_t base, int32_t *ev, void *s) {
    if (!req_is(ev, TAG_LIST)) return 0;
    if (u3h_gate_closed(base, ev)) return 1;
    ++ext_ea()[85];

    const uint32_t tab = u3x_page_tab_text(base, s);
    if (tab == TAB_INVITES) return u3x_invite_tab_rows(base, ev, s);
    if (tab != TAB_FRIENDS) {
        if (ev[0] == 6) ev[1] = -1;
        return 1;
    }
    const int32_t op = ev[0];
    if (op >= 0 && op <= 31 && !(g_noted_ops & (1u << op))) {
        g_noted_ops |= 1u << op;
        u3h_so_note(k_log_head, nullptr, op, k_log_tail);
    }
    friends_tab(base, ev, s);
    return 1;
}

U3X_FN int friend_header(uintptr_t base, int32_t *ev, void *s) {
    if (!req_is(ev, TAG_HEADER)) return 0;
    if (u3h_gate_closed(base, ev)) return 1;
    ++ext_ea()[86];

    uint8_t *e = u3h_fr_find(base, reinterpret_cast<const uint8_t *>(base + PICKED_ID));
    if (e) header_friend(base, ev, s, e);
    else header_own(base, ev, s);
    return 1;
}

U3X_FN void history_thread(uintptr_t base, void *s) {
    uint8_t *o = nf(base);
    const uint32_t n = rd<uint32_t>(o, 0xec);
    const uint8_t *ids = rd<const uint8_t *>(o, 0xf0);
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t *id = ids + i * ID_SIZE;
        if (!id[0] || is_friend(base, id)) continue;
        if (u3h_pm_add(base, id, u3h_text(base, s, TX_TITLE)) < 0) ++ext_ea()[73];
        else ++ext_ea()[72];
    }
    put_u64(o, 0xe0, 0);
    put_u32(o, 0xec, 0);
}

U3X_FN void players_met_fetch(uintptr_t base, void *s) {
    uint8_t *o = nf(base);
    if (ext_ea()[74] == 0) *(o + 0x20) = 1;   // first fetch of a run: a stored history may hold players of earlier runs
    if (rd<uint64_t>(o, 0xd0) != 0 || rd<uint8_t>(o, 0x20) == 0) return;

    put_u32(o, 0x10, 0);   // rebuilt from the history
    // the platform's players history; where there is none (the PC), the one the helper stores itself
    int32_t count = u3h_pm_count(base);
    const bool stored = count < 0;
    if (stored) count = u3x_history_count(s);
    uint32_t n = count < 0 ? 0u : static_cast<uint32_t>(count);
    const uint32_t cap = rd<uint32_t>(o, 0x14);
    if (n > cap) n = cap;
    uint8_t id[ID_SIZE];
    for (uint32_t i = 0; i < n; ++i) {
        clear_id(id);
        if (stored) u3x_history_entry(s, i, id);
        else u3h_pm_get(base, i, id);
        u3x_players_met_add(base, s, id, 1, 0);
    }
    *(o + 0x20) = 0;
    put_u64(o, 0xd0, 0);
    ++ext_ea()[74];
}

U3X_FN void match_players(uintptr_t base, void *s) {
    if ((ext_ea()[1] & 0x20) || !list_entries(base) || at<uint8_t>(base + LAN_BYTE)) return;
    if (list_busy(base)) u3x_friend_list_thread(base);

    if (at<uint8_t>(base + MP_BYTE)) {
        const uintptr_t ngm = base + NGM;
        const uintptr_t local0 = rd<uintptr_t>(reinterpret_cast<const void *>(ngm), 0x370);
        const uintptr_t local1 = rd<uintptr_t>(reinterpret_cast<const void *>(ngm), 0x378);
        uint8_t ids[10 * ID_SIZE];
        uint32_t n = 0;
        for (uint32_t i = 0; i < 10; ++i) {
            const uintptr_t rec = ngm + 0x390 + i * 0x9c0u;
            if (rec == local0 || rec == local1) continue;
            const uint8_t *src = reinterpret_cast<const uint8_t *>(rec + 0x5b8);
            uint8_t *dst = ids + n * ID_SIZE;
            for (uint32_t k = 0; k < ID_SIZE; ++k) dst[k] = src[k];
            ++n;
        }
        u3x_players_met_add(base, s, ids, n, 1);
    }
    ++ext_ea()[75];
}

U3X_FN void friend_events(uintptr_t base) {
    uint8_t *o = nf(base);
    if (u3h_take_rebuild() && !list_busy(base)) {
        put_u32(o, 0x00, 0);
        put_u64(o, 0xc8, 1);
    }
    uint8_t id[ID_SIZE];
    for (int turn = 0; turn < 64; ++turn) {
        clear_id(id);
        const int32_t kind = u3h_fr_event(base, id);
        if (kind < 0) break;
        if (kind != 0 && kind != 1) continue;
        if (list_busy(base)) u3x_friend_list_thread(base);
        u3x_friend_add(base, id, nullptr);
        ++ext_ea()[76];
    }
}

}  // namespace g19r

// ---- entry points

extern "C" U3X_FN int u3x_friend_list(uintptr_t base, int32_t *ev, void *s) { return g19r::friend_list(base, ev, s); }
extern "C" U3X_FN int u3x_friend_header(uintptr_t base, int32_t *ev, void *s) { return g19r::friend_header(base, ev, s); }
extern "C" U3X_FN void u3x_history_thread(uintptr_t base, void *s) { g19r::history_thread(base, s); }
extern "C" U3X_FN void u3x_players_met_fetch(uintptr_t base, void *s) { g19r::players_met_fetch(base, s); }
extern "C" U3X_FN void u3x_match_players(uintptr_t base, void *s) { g19r::match_players(base, s); }
extern "C" U3X_FN void u3x_friend_events(uintptr_t base) { g19r::friend_events(base); }
