// page.cpp - the RPCN page (Uncharted 3): a page of its own in the game's menu, in the Options page's box, titled
// "RPCN", with one list whose rows look like the Profile page's Clan Tag row (label on the left, value on the right):
// Community DNS Server, RPCN Server, RPCN Username, RPCN Password, RPCN Token, Login and Server/Account Status.
//
// How the game's menu works: at start the menu builds one page object per page record of its menu data (a title
// object, the page, then one widget object per widget record) and keeps them in a list; "show page" opens a page by
// id. The RPCN page is built the same way, once, by the game's own functions (the maker finds them and the menu
// object in the player's executable: find_menu_page, rt::Config::page), from records of ours: a copy of the Options
// page's record (its box) with its own id, and a copy of the Profile list's widget record, wider. Its title is a
// title object of ours. The Options and Profile pages themselves are not changed.
//
// A list widget asks a "source" function for everything it draws (how many rows, each row's text per column, the
// selected row, what a press on a row does). Sources are found through a table in the game's data, {list id,
// function descriptor, flags} per list, read on every question. The game answers most lists itself while the console
// is not signed in; the maker picks the entry of a list it lets through. Our list uses that list's id, and that
// entry's descriptor is ours: it answers while the RPCN page is the open page and passes every question on to the
// game's own source otherwise.
//
// Questions (a 32-bit big-endian block): +0 the question, +4 a row or the answer, +52 the answer text (a pointer to
// our string), +68 the column (0 label, 1 value), +76 the row a press is about; for the colour question +72 is the
// column and +48 the answer.
// A press on a field row opens the system keyboard for that field (rpcn_menu.cpp); Login saves and signs in.
#include "menu.h"
#include "np_common.h"
#include "rpcn.h"

namespace page {
namespace {

const char *const LABEL[R_COUNT] = {"Community DNS Server", "RPCN Server", "RPCN Username", "RPCN Password", "RPCN Token",
                                      "Login",                "Server/Account Status"};

enum Op : uint32_t { Q_TEXT = 2, Q_SELECTED = 5, Q_LAST = 6, Q_SELECT = 10, Q_COLOUR = 20, Q_EVENT = 21, Q_PRESS = 22 };
const uint32_t EVENT_BASE = 0x52500001;    // "RP" + row: a non-zero event per row, which the game never sends itself
const uint32_t PAGE_ID = 0x52504e01;       // "RPN\1": the RPCN page
const uint32_t OPTIONS_PAGE = 0xc7597732;  // the string ids of the Options page, the Profile page and its list
const uint32_t PROFILE_PAGE = 0xe0c0028b;
const uint32_t BORROWED_PAGE = 0x0da46ad0;   // the demo kiosk's page (PAGE_DEMOPROFILE): never shown in the retail game
const uint32_t PROFILE_LIST = 0xc073ebb7;
const uint32_t LIST_WIDTH = 928;            // the list's width in the menu's 1280-wide units (the Profile list: 340)
const uint32_t PAGE_RECORD = 0x4c, WIDGET_RECORD = 0x48, PAGE_OBJECT = 220, MAX_PAGES = 141;   // the menu's page list: 141 slots
// the menu object: its page list (count, pages), the open-page stack (depth, pages) and its menu data's page table
const uint32_t M_PAGES = 752, M_PAGE_COUNT = 1316, M_STACK = 1332, M_DEPTH = 1896, M_TABLE = 3360;

rt::MenuPage g;           // the game's menu, from the maker (rt::Config::page); entry 0 = no RPCN page
uint32_t g_opd[8][2];     // descriptors {code, toc} for the game functions above
enum { F_SHOW, F_ALLOC, F_PAGE_INIT, F_PAGE_RECORD, F_WIDGET, F_PAGE_ADD, F_MEM_PUSH, F_MEM_POP, F_COUNT };
alignas(8) uint8_t g_mem_context[8];   // the memory context's number, as the game reads it
const char g_mem_name[] = "";
uint32_t g_ours[2];       // our source descriptor
uint32_t g_game_source;   // the game's descriptor from the entry
bool g_built;
uint32_t g_page;          // our page object
alignas(16) uint8_t g_page_rec[PAGE_RECORD];
alignas(16) uint8_t g_group[16];
alignas(16) uint8_t g_widget_rec[WIDGET_RECORD];
// The page's title is a title object of ours: the game's plain title with one method of its table replaced, the one
// that returns the title's text (TITLE_TEXT), which answers "RPCN". The Options page keeps its own title and text.
const uint32_t TITLE_METHODS = 28, TITLE_TEXT = 5;
uint32_t g_title_vt[TITLE_METHODS];
uint32_t g_title_opd[2];  // our title text method's descriptor
int g_selected;
char g_value[R_COUNT][72];

uint32_t be(uint32_t a) { return rt::get_be32((const uint8_t *)rt::ptr(a)); }
uint32_t fn(int f) { return rt::addr(g_opd[f]); }

uint32_t top_page() {
    const uint32_t depth = be(g.menu + M_DEPTH);
    if (depth > 32) return 0;
    const uint32_t pg = be(g.menu + M_STACK + 4 * depth);
    return pg ? be(pg + 12) : 0;
}

const char *value(int row) {
    const np::Cfg &c = menu::page_values();
    char *v = g_value[row];
    switch (row) {
    case R_DNS: rt::str_copy(v, sizeof g_value[0], c.dns[0] ? c.dns : "The console's own"); break;
    case R_SERVER:
        if (c.port == 31313) rt::str_copy(v, sizeof g_value[0], c.host);
        else rt::snprintf(v, sizeof g_value[0], "%s:%u", c.host, c.port);
        break;
    case R_ACCOUNT: rt::str_copy(v, sizeof g_value[0], c.user[0] ? c.user : "None"); break;
    case R_PASSWORD: rt::str_copy(v, sizeof g_value[0], c.password[0] ? "********" : "None"); break;
    case R_TOKEN: rt::str_copy(v, sizeof g_value[0], c.token[0] ? "********" : "None"); break;
    case R_STATUS: rt::str_copy(v, sizeof g_value[0], menu::status_text()); break;
    default: v[0] = 0; break;
    }
    return v;
}

void answer(uint32_t q) {
    uint8_t *e = (uint8_t *)rt::ptr(q);
    const uint32_t op = rt::get_be32(e), col = rt::get_be32(e + 68);
    const int32_t row = (int32_t)rt::get_be32(e + 4), press_row = (int32_t)rt::get_be32(e + 76);
    switch (op) {
    case Q_TEXT:
        if (row >= 0 && row < R_COUNT) rt::put_be32(e + 52, rt::addr(row_text(row, (int)col)));
        break;
    case Q_SELECTED: rt::put_be32(e + 4, (uint32_t)g_selected); break;
    case Q_LAST: rt::put_be32(e + 4, R_COUNT - 1); break;
    case Q_SELECT:
        if (row >= 0 && row < R_COUNT) g_selected = row;
        break;
    case Q_COLOUR:   // +72 the column: the value column is drawn in white
        if (rt::get_be32(e + 72) == 1) rt::put_be32(e + 48, 0xffffffff);
        break;
    case Q_EVENT:
        if (press_row >= 0 && press_row < R_STATUS) rt::put_be32(e + 4, EVENT_BASE + (uint32_t)press_row);
        break;
    case Q_PRESS:
        row_press(press_row);
        break;
    default: break;
    }
}

// a record of the menu data: the page record with this id, or (widget != 0) that page's widget record with that id
uint32_t find_record(uint32_t page_id, uint32_t widget_id) {
    const uint32_t table = be(g.menu + M_TABLE);
    if (!table) return 0;
    const uint32_t n = be(table), arr = be(table + 4);
    for (uint32_t k = 0; k < n && k < 1024; k++) {
        const uint32_t rec = arr + k * PAGE_RECORD;
        if (be(rec + 4) != page_id) continue;
        if (!widget_id) return rec;
        const uint32_t grp = be(rec + 40);
        if (!grp) return 0;
        const uint32_t wn = be(grp), items = be(grp + 4);
        for (uint32_t j = 0; j < wn && j < 64; j++)
            if (be(items + j * WIDGET_RECORD + 4) == widget_id) return items + j * WIDGET_RECORD;
        return 0;
    }
    return 0;
}

// The menu's page list is full (every slot is used), so the RPCN page is not added to it: while "show page" runs,
// it borrows the slot of the demo kiosk's page (a page the retail game never shows), which gets its own page back at
// once. "Back" closes the RPCN page like any other.
uint32_t slot_of(uint32_t page_id) {
    const uint32_t n = be(g.menu + M_PAGE_COUNT);
    for (uint32_t i = 0; i < n && i < MAX_PAGES; i++) {
        const uint32_t pg = be(g.menu + M_PAGES + 4 * i);
        if (pg && be(pg + 12) == page_id) return g.menu + M_PAGES + 4 * i;
    }
    return 0;
}

// Builds the RPCN page the way the menu builds its own pages at start.
bool build() {
    const uint32_t options = find_record(OPTIONS_PAGE, 0), list = find_record(PROFILE_PAGE, PROFILE_LIST);
    if (!options || !list || !slot_of(BORROWED_PAGE)) {
        rt::log("page: the menu data is not as expected (%x %x %x): no RPCN page", options, list, slot_of(BORROWED_PAGE));
        return false;
    }
    rt::mem_copy(g_page_rec, rt::ptr(options), PAGE_RECORD);
    rt::mem_copy(g_widget_rec, rt::ptr(list), WIDGET_RECORD);
    rt::put_be32(g_widget_rec + 32, be(g.entry));   // the list id our source answers for
    rt::put_be32(g_widget_rec + 56, LIST_WIDTH);
    rt::put_be32(g_page_rec + 4, PAGE_ID);
    rt::put_be32(g_group, 1);
    rt::put_be32(g_group + 4, rt::addr(g_widget_rec));
    rt::put_be32(g_group + 8, be(be(options + 40) + 8));
    rt::put_be32(g_group + 12, be(be(options + 40) + 12));
    rt::put_be32(g_page_rec + 40, rt::addr(g_group));

    rt::put_be32(g_mem_context, g.mem_context);
    rt::call(fn(F_MEM_PUSH), rt::addr(g_mem_context), rt::addr(g_mem_name), 0, rt::addr(g_mem_name));
    const uint32_t title = (uint32_t)rt::call(fn(F_ALLOC), 12);
    const uint32_t pg = (uint32_t)rt::call(fn(F_ALLOC), PAGE_OBJECT);
    if (!title || !pg) {
        rt::call(fn(F_MEM_POP), 0);
        return false;
    }
    uint8_t *t = (uint8_t *)rt::ptr(title);
    rt::mem_copy(g_title_vt, rt::ptr(g.title_vt), sizeof g_title_vt);
    rt::put_be32((uint8_t *)&g_title_vt[TITLE_TEXT], rt::addr(g_title_opd));
    rt::put_be32(t, rt::addr(g_title_vt));
    rt::put_be32(t + 4, rt::get_be32(g_page_rec + 12));
    rt::put_be32(t + 8, rt::get_be32(g_page_rec + 28));
    rt::call(fn(F_PAGE_INIT), pg, PAGE_ID, title, rt::get_be32(g_page_rec + 36));
    rt::call(fn(F_PAGE_RECORD), pg, rt::addr(g_page_rec));
    const uint32_t w = (uint32_t)rt::call(fn(F_WIDGET), g.menu, rt::addr(g_widget_rec));
    if (w) rt::call(fn(F_PAGE_ADD), pg, w);
    rt::call(fn(F_MEM_POP), 0);
    g_page = pg;
    rt::log("page: RPCN page built (list %s)", w ? "made" : "missing");
    return w != 0;
}

bool g_open;
void frame() {
    if (!g_open) return;
    if (top_page() == PAGE_ID || menu::dialog_open()) return;
    g_open = false;
    menu::page_closed();
    rt::log("page: the RPCN page closed");
}

}  // namespace

const char *row_text(int row, int column) {
    if (row < 0 || row >= R_COUNT || column < 0 || column > 1) return "";
    return column == 0 ? LABEL[row] : value(row);
}

void row_press(int row) {
    if (row >= 0 && row < R_CONNECT) menu::page_edit(row);
    else if (row == R_CONNECT) menu::page_connect();
}

void pad(uint16_t pressed) {
    if (rt::config().game == 2) page_u2::pad(pressed);
}

bool open() {
    if (rt::config().game == 2) return page_u2::open();
    if (!g.entry) return false;
    if (!g_built) {
        g_built = true;
        const uint32_t code[F_COUNT] = {g.show_page, g.alloc, g.page_init, g.page_record, g.widget_make,
                                        g.page_add, g.mem_push, g.mem_pop};
        for (int i = 0; i < F_COUNT; i++) {
            g_opd[i][0] = code[i];
            g_opd[i][1] = g.toc;
        }
        uint8_t *slot = (uint8_t *)rt::ptr(g.entry + 4);
        g_game_source = rt::get_be32(slot);
        g_ours[1] = g_title_opd[1] = g.toc;
        if (!build()) {
            g.entry = 0;
            return false;
        }
        rt::put_be32(slot, rt::addr(g_ours));
    }
    g_selected = 0;
    const uint32_t slot = slot_of(BORROWED_PAGE);
    if (!slot) return false;
    uint8_t *s = (uint8_t *)rt::ptr(slot);
    const uint32_t theirs = rt::get_be32(s);
    rt::put_be32(s, g_page);
    rt::call(fn(F_SHOW), g.menu, PAGE_ID, 0, 0);
    rt::put_be32(s, theirs);
    g_open = top_page() == PAGE_ID;
    rt::log(g_open ? "page: RPCN page open" : "page: the RPCN page did not open");
    return g_open;
}

}  // namespace page

// The list source of the table entry we took: ours while the RPCN page is the open page, the game's own otherwise.
extern "C" int32_t ucmr_list_source(uint32_t q) {
    using namespace page;
    if (top_page() != PAGE_ID) return g_game_source ? (int32_t)rt::call(g_game_source, q) : 0;
    answer(q);
    return 0;
}
UCMR_HOOK(0x55434d05, ucmr_list_source)

// The RPCN page's title text (the title object's text method).
extern "C" uint32_t ucmr_page_title(uint32_t) { return rt::addr("RPCN"); }
UCMR_HOOK(0x55434d06, ucmr_page_title)
#if defined(__powerpc64__)
extern "C" const rt::hook_detail::Rec ucmr_hookrec_ucmr_list_source, ucmr_hookrec_ucmr_page_title;
#endif

namespace page {

bool init() {
    if (rt::config().game == 2) return page_u2::init();
#if defined(__powerpc64__)
    g_ours[0] = ucmr_hookrec_ucmr_list_source.entry;
    g_title_opd[0] = ucmr_hookrec_ucmr_page_title.entry;
#else
    g_ours[0] = 5;
    g_title_opd[0] = 6;
#endif
    g = rt::config().page;
    if (!g.entry) {
        rt::log("page: no RPCN page in this game: R2 opens the system dialogs");
        return false;
    }
    rt::on_frame(frame);
    return true;
}

}  // namespace page
