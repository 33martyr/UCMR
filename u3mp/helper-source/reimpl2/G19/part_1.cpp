// G19 part 1: what the Friends page and the Friend Actions page show (list rows, friend header, small helpers).
// Written from spec/G19_friends_rows.md.

extern "C" {
// the C part and other groups
int u3h_gate_closed(uintptr_t base, int32_t *ev);
void u3h_so_note(const char *a, const char *name, int32_t v, const char *b);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
void u3h_text_num(uintptr_t base, void *s, char *buf, uint32_t size, uint32_t id, int32_t v);
char *u3h_fr_buffer(void);
uint8_t *u3h_fr_ent(uintptr_t base, uint32_t i);
uint8_t *u3h_fr_find(uintptr_t base, const uint8_t *name);
int u3h_fr_in_session(uintptr_t base, uint8_t *e);
int u3h_fr_in_title(uint8_t *e);
uint8_t *u3h_fr_pdata(uintptr_t base, uint8_t *e);
void u3h_fr_refresh(uintptr_t base);
void u3h_set_icon_plain(uintptr_t base, int32_t *ev, uint32_t id);
uint32_t u3x_menu_page(const uint8_t *m);
uint8_t *u3x_sym_table(void *s, uint32_t id);

// this part
void u3x_friend_party_suffix(uintptr_t base, void *s, char *buf, uint8_t size);
const char *u3x_friend_join(const char *a, const char *b);
uint32_t u3x_friend_activity(uint8_t a);
void u3x_friend_icon(int32_t *ev, int32_t v);
int32_t u3x_friend_state_icon(uintptr_t base, uint8_t *e);
uint32_t u3x_page_tab_text(uintptr_t base, void *s);
int u3x_friend_list(uintptr_t base, int32_t *ev, void *s);
int u3x_friend_header(uintptr_t base, int32_t *ev, void *s);
void u3x_ofetch_want(const char *name);   // v7.228
int u3x_invite_tab_rows(uintptr_t base, int32_t *ev, void *s);   // v7.234 #91 (G20)
}

namespace g19p1 {

// image offsets
constexpr uintptr_t MENU = 0x17bd080;
constexpr uintptr_t LAN_BYTE = 0x17d5c60;

// script symbols
constexpr uint32_t SYM_TABS = 0xf1514340;

// text ids
constexpr uint32_t TXT_PARTY_SIZE = 0xba8db526, TXT_LOBBY = 0x84041d79, TXT_MATCHMAKING = 0xbd1d2c53,
                   TXT_IN_MATCH = 0xcf292b57, TXT_MATCH_ENDED = 0xea3bb70e;

// ---- the list request
U3X_FN static void set_image(int32_t *ev, int32_t kind, int32_t value) {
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

// ---- bounded join: texts one after the other in a 0x100-byte buffer, at most 0xff characters and a NUL
struct Join {
    char *buf;
    uint32_t n;
};

U3X_FN static void join_add(Join &j, const char *text) {
    while (j.n < 0xff && *text) j.buf[j.n++] = *text++;
}

U3X_FN static char *join_end(Join &j) {
    j.buf[j.n] = 0;
    return j.buf;
}

}  // namespace g19p1

// " - [n] players in party" for a party of two or more, else an empty text; buf is 0x80 bytes
U3X_FN void u3x_friend_party_suffix(uintptr_t base, void *s, char *buf, uint8_t size) {
    for (int i = 0; i < 0x80; i++) buf[i] = 0;
    if (size < 2) return;
    buf[0] = ' ';
    buf[1] = '-';
    buf[2] = ' ';
    u3h_text_num(base, s, buf + 3, 0x7d, g19p1::TXT_PARTY_SIZE, size);
}

// a followed by b in the next rotating buffer
U3X_FN const char *u3x_friend_join(const char *a, const char *b) {
    g19p1::Join j{u3h_fr_buffer(), 0};
    g19p1::join_add(j, a);
    g19p1::join_add(j, b);
    return g19p1::join_end(j);
}

// the text id of an activity value, 0 for an unknown one
U3X_FN uint32_t u3x_friend_activity(uint8_t a) {
    if (a == 0) return g19p1::TXT_LOBBY;
    if (a == 1) return g19p1::TXT_MATCHMAKING;
    if (a == 2) return g19p1::TXT_IN_MATCH;
    if (a == 3) return g19p1::TXT_MATCH_ENDED;
    return 0;
}

// the state icon answer
U3X_FN void u3x_friend_icon(int32_t *ev, int32_t v) {
    g19p1::set_image(ev, 0x22, v);
}

// 2 = in the own party session, 1 = online, 0 = offline
U3X_FN int32_t u3x_friend_state_icon(uintptr_t base, uint8_t *e) {
    if (u3h_fr_in_session(base, e)) return 2;
    return rd<int32_t>(e, 0x1b0) ? 1 : 0;
}

// the text id of the selected tab of the page on top, 0 when the tab table has no row for it. The byte offsets
// of a row and of the selected tab are 32-bit products (they wrap at 2^32) added to the 64-bit pointers.
U3X_FN uint32_t u3x_page_tab_text(uintptr_t base, void *s) {
    const uint8_t *table = u3x_sym_table(s, g19p1::SYM_TABS);
    if (!table) return 0;
    const uint32_t page = u3x_menu_page(reinterpret_cast<const uint8_t *>(base + g19p1::MENU));
    const uint32_t lan = at<uint8_t>(base + g19p1::LAN_BYTE);
    const uint32_t rows = rd<uint32_t>(table, 0);
    for (uint32_t i = 0; i < rows; i++) {
        const uint8_t *row = rd<const uint8_t *>(table, 8) + i * 0x20u;
        if (rd<uint32_t>(row, 0) != page || rd<uint32_t>(row, 4) != lan) continue;
        const uint8_t *tabs = rd<const uint8_t *>(row, 0x10);
        return rd<uint32_t>(tabs, rd<uint32_t>(row, 0x18) * 0xcu);
    }
    return 0;
}
