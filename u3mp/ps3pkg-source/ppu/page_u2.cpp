// page_u2.cpp - the RPCN page in Uncharted 2: a page of its own in the game's menu, in the Options page's box, titled
// "RPCN", with one two-column list (label on the left, value on the right) as on the Stats page: Community DNS Server,
// RPCN Server, RPCN Username, RPCN Password, RPCN Token, Login and Server/Account Status (page.cpp's rows).
//
// U2's menu works like U3's (page.cpp): at start it builds one page object per page record of its menu data, with a
// title object and one widget per widget record, and keeps them in a list; "show page" opens a page by id. The RPCN
// page is built the same way, once, by the game's own functions (rt::Config::page), from records of ours: a copy of
// the Options page's record with its own id and a copy of the Stats page's list record. The list has room for our
// page, so it is added at the end. Nothing of the Options or Stats pages is changed.
//
// A list asks a "source" object for what it draws through the source's method table: the last row's index (slot 6),
// a row's text per column (slot 7: row, column; 0 the label, 1 the value, others empty), a row's style (slot 8) and
// the selected row (slots 0 and 1, kept in the source). Our list's source is the one the game makes for the Stats list
// record, with a method table of ours: a copy of its own with slots 6 and 7 answering our rows and slot 8 the plain
// source's (every row a normal one; the Stats list dims its heading rows). The list shows exactly our rows. The title is a title object with a copy of the
// plain title's method table whose title text method (slot 4) answers "RPCN".
//
// Memory: the game's objects come from the memory pool on top of its pool stack; the menu's own pool is full once the
// menu is built, so while the page is built the top is a pool of ours (a fixed area of the layer, never freed: the
// page lives as long as the game). A pool is an object whose method table's slot 2 hands out memory (size, alignment).
//
// A press of X on a row (read from the pad, page::pad, handled on the next frame) opens that field's keyboard, Login saves and signs in
// (page::row_press). O closes the page like any other.
#include "menu.h"
#include "rt.h"

namespace page_u2 {
namespace {

const uint32_t PAGE_ID = 0x52504e01;       // "RPN\1": the RPCN page
const uint32_t OPTIONS_PAGE = 0xc7597732;  // string ids of the Options page, the Stats page and its list
const uint32_t STATS_PAGE = 0x36af1006, STATS_LIST = 0xe5156164;
const uint32_t PAGE_RECORD = 0x44, WIDGET_RECORD = 0x48, PAGE_OBJECT = 0xe0, TITLE_OBJECT = 0x2c, MAX_PAGES = 90;
// the menu object: page list, page count, open-page stack and the index of its top, menu data's page table
const uint32_t M_PAGES = 0x2d0, M_PAGE_COUNT = 0x438, M_STACK = 0x448, M_TOP = 0x5b0, M_TABLE = 0x9d4;
// page record: +4 id, +0xc / +0x14 / +0x18 the title's text ids, +0x1c flags, +0x20 widgets {count, records}
// widget record: +4 id; the list the game makes from the Stats list's record (LIST_OBJECT bytes) keeps its source
// (SOURCE_OBJECT bytes, the selected row at SELECTED) at LIST_SOURCE
const uint32_t LIST_OBJECT = 0x26c, LIST_SOURCE = 0x10, SOURCE_OBJECT = 0x30;
const uint32_t METHODS = 22, TITLE_TEXT = 4, S_LAST = 6, S_TEXT = 7, S_STYLE = 8, SELECTED = 0x2c;
const uint32_t W_ROWS = 0x10;              // widget record: the rows the list shows (its height)
const uint32_t X = 0x40;                   // the pad's second digital word: cross

rt::MenuPage g;
enum { F_SHOW, F_ALLOC, F_PAGE_INIT, F_PAGE_RECORD, F_WIDGET, F_PAGE_ADD, F_MEM_PUSH, F_MEM_POP, F_COUNT };
uint32_t g_opd[F_COUNT][2];
const char g_mem_name[] = "";
alignas(16) uint8_t g_page_rec[PAGE_RECORD];
alignas(16) uint8_t g_group[8];
alignas(16) uint8_t g_widget_rec[WIDGET_RECORD];
uint32_t g_title_vt[METHODS], g_source_vt[METHODS];
uint32_t g_title_opd[2], g_last_opd[2], g_text_opd[2];
uint32_t g_page, g_source;
bool g_built, g_open;
alignas(128) uint8_t g_arena[32768];   // our pool's memory
uint32_t g_arena_used;
const uint32_t POOL_METHODS = 16, POOL_ALLOC = 2;
uint32_t g_pool[4], g_pool_vt[POOL_METHODS], g_alloc_opd[2], g_other_opd[2];
volatile int32_t g_press = -1;   // a row X was pressed on (pad), handled by the next frame

uint32_t be(uint32_t a) { return rt::get_be32((const uint8_t *)rt::ptr(a)); }
uint32_t fn(int f) { return rt::addr(g_opd[f]); }
// an object made while the page is built: in our pool
bool ours(uint32_t a, uint32_t size) { return a >= rt::addr(g_arena) && a + size <= rt::addr(g_arena) + g_arena_used; }

uint32_t top_page() {
    const int32_t top = (int32_t)be(g.menu + M_TOP);
    if (top < 0 || top > 32) return 0;
    const uint32_t pg = be(g.menu + M_STACK + 4 * (uint32_t)top);
    return pg ? be(pg + 12) : 0;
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
        const uint32_t grp = be(rec + 0x20);
        if (!grp) return 0;
        const uint32_t wn = be(grp), items = be(grp + 4);
        for (uint32_t j = 0; j < wn && j < 64; j++)
            if (be(items + j * WIDGET_RECORD + 4) == widget_id) return items + j * WIDGET_RECORD;
        return 0;
    }
    return 0;
}

// a method table of the game's: METHODS descriptors with the game's TOC
bool method_table(uint32_t vt) {
    if (!vt) return false;
    for (uint32_t i = 0; i < METHODS; i++) {
        const uint32_t d = be(vt + 4 * i);
        if (!d || be(d + 4) != g.toc) return false;
    }
    return true;
}

// Builds the RPCN page the way the menu builds its own pages at start, and adds it to the menu's page list.
bool build() {
    const uint32_t options = find_record(OPTIONS_PAGE, 0), list = find_record(STATS_PAGE, STATS_LIST);
    const uint32_t count = be(g.menu + M_PAGE_COUNT);
    if (!options || !list || count >= MAX_PAGES || !method_table(g.title_vt)) {
        rt::log("page: the menu data is not as expected (%x %x %u): no RPCN page", options, list, count);
        return false;
    }
    rt::mem_copy(g_page_rec, rt::ptr(options), PAGE_RECORD);
    rt::mem_copy(g_widget_rec, rt::ptr(list), WIDGET_RECORD);
    rt::put_be32(g_widget_rec + W_ROWS, page::R_COUNT);
    rt::put_be32(g_page_rec + 4, PAGE_ID);
    rt::put_be32(g_group, 1);
    rt::put_be32(g_group + 4, rt::addr(g_widget_rec));
    rt::put_be32(g_page_rec + 0x20, rt::addr(g_group));

    for (uint32_t i = 0; i < POOL_METHODS; i++)
        rt::put_be32((uint8_t *)&g_pool_vt[i], rt::addr(i == POOL_ALLOC ? g_alloc_opd : g_other_opd));
    rt::put_be32((uint8_t *)&g_pool[0], rt::addr(g_pool_vt));
    rt::call(fn(F_MEM_PUSH), rt::addr(g_pool), rt::addr(g_mem_name), 0, rt::addr(g_mem_name), 0);
    const uint32_t title = (uint32_t)rt::call(fn(F_ALLOC), TITLE_OBJECT);
    const uint32_t pg = (uint32_t)rt::call(fn(F_ALLOC), PAGE_OBJECT);
    if (!title || !pg) {
        rt::call(fn(F_MEM_POP));
        return false;
    }
    // the title: the plain title object of a page record without a panel, with our method table
    rt::mem_copy(g_title_vt, rt::ptr(g.title_vt), sizeof g_title_vt);
    rt::put_be32((uint8_t *)&g_title_vt[TITLE_TEXT], rt::addr(g_title_opd));
    uint8_t *t = (uint8_t *)rt::ptr(title);
    for (uint32_t i = 0; i < TITLE_OBJECT; i += 4) rt::put_be32(t + i, i == 0x20 || i == 0x28 ? 0xffffffff : 0);
    rt::put_be32(t, rt::addr(g_title_vt));
    rt::put_be32(t + 4, rt::get_be32(g_page_rec + 0xc));
    rt::put_be32(t + 8, rt::get_be32(g_page_rec + 0x14));
    rt::put_be32(t + 12, rt::get_be32(g_page_rec + 0x18));
    rt::call(fn(F_PAGE_INIT), pg, PAGE_ID, title, rt::get_be32(g_page_rec + 0x1c));
    rt::call(fn(F_PAGE_RECORD), pg, rt::addr(g_page_rec));
    const uint32_t w = (uint32_t)rt::call(fn(F_WIDGET), g.menu, rt::addr(g_widget_rec));
    if (w) rt::call(fn(F_PAGE_ADD), pg, w);
    rt::call(fn(F_MEM_POP));

    // the list's source gets our method table
    const uint32_t source = ours(w, LIST_OBJECT) ? be(w + LIST_SOURCE) : 0;
    if (!ours(source, SOURCE_OBJECT) || !method_table(be(source))) {
        rt::log("page: the RPCN list is not as expected (%x %x): no RPCN page", w, source);
        return false;
    }
    rt::mem_copy(g_source_vt, rt::ptr(be(source)), sizeof g_source_vt);
    rt::put_be32((uint8_t *)&g_source_vt[S_LAST], rt::addr(g_last_opd));
    rt::put_be32((uint8_t *)&g_source_vt[S_TEXT], rt::addr(g_text_opd));
    g_source_vt[S_STYLE] = g_title_vt[S_STYLE];   // the plain source's row style: every row a normal one
    rt::put_be32((uint8_t *)rt::ptr(source), rt::addr(g_source_vt));
    g_source = source;

    rt::put_be32((uint8_t *)rt::ptr(g.menu + M_PAGES + 4 * count), pg);
    rt::put_be32((uint8_t *)rt::ptr(g.menu + M_PAGE_COUNT), count + 1);
    g_page = pg;
    rt::log("page: RPCN page built (page %x, list %x, source %x, page %u of %u, %u bytes)", pg, w, source, count + 1,
            MAX_PAGES, g_arena_used);
    return true;
}

void frame() {
    if (!g_open) return;
    const int32_t row = g_press;
    if (row >= 0) {
        g_press = -1;
        rt::log("page: X on row %d", row);
        page::row_press(row);
    }
    if (top_page() == PAGE_ID || menu::dialog_open()) return;
    g_open = false;
    menu::page_closed();
    rt::log("page: the RPCN page closed");
}

}  // namespace

bool open() {
    if (!g.menu) return false;
    if (!g_built) {
        g_built = true;
        const uint32_t code[F_COUNT] = {g.show_page, g.alloc, g.page_init, g.page_record, g.widget_make,
                                        g.page_add, g.mem_push, g.mem_pop};
        for (int i = 0; i < F_COUNT; i++) {
            g_opd[i][0] = code[i];
            g_opd[i][1] = g.toc;
        }
        g_title_opd[1] = g_last_opd[1] = g_text_opd[1] = g_alloc_opd[1] = g_other_opd[1] = g.toc;
        if (!build()) {
            g.menu = 0;
            return false;
        }
    }
    rt::put_be32((uint8_t *)rt::ptr(g_source + SELECTED), 0);
    rt::call(fn(F_SHOW), g.menu, PAGE_ID, 0);
    g_open = top_page() == PAGE_ID;
    rt::log(g_open ? "page: RPCN page open" : "page: the RPCN page did not open");
    return g_open;
}

void pad(uint16_t pressed) {
    if (!(pressed & X) || !g_open || top_page() != PAGE_ID || menu::dialog_open()) return;
    g_press = (int32_t)be(g_source + SELECTED);
}

}  // namespace page_u2

// The RPCN list's source methods (see the top) and the page's title text.
extern "C" int32_t ucmr_u2_list_last(uint32_t) { return page::R_COUNT - 1; }
extern "C" uint32_t ucmr_u2_list_text(uint32_t, int64_t row, int64_t column) {
    return rt::addr(page::row_text((int)row, (int)column));
}
extern "C" uint32_t ucmr_u2_page_title(uint32_t) { return rt::addr("RPCN"); }
// our pool (see the top): alloc(pool, size, alignment), the other methods answer 0
extern "C" uint32_t ucmr_u2_pool_alloc(uint32_t, uint32_t size, uint32_t align) {
    using namespace page_u2;
    if (align < 16 || align > 4096 || (align & (align - 1))) align = 16;
    const uint32_t at = (g_arena_used + align - 1) & ~(align - 1);
    if (at + size > sizeof g_arena || size > sizeof g_arena) {
        rt::log("page: our pool is full (%u + %u bytes)", at, size);
        return 0;
    }
    g_arena_used = at + size;
    rt::mem_set(g_arena + at, 0, size);
    return rt::addr(g_arena + at);
}
extern "C" uint32_t ucmr_u2_pool_other(uint32_t) {
    static bool said;
    if (!said) rt::log("page: the game asked our pool for something besides memory");
    said = true;
    return 0;
}
UCMR_HOOK(0x55434d0b, ucmr_u2_list_last)
UCMR_HOOK(0x55434d0c, ucmr_u2_list_text)
UCMR_HOOK(0x55434d0d, ucmr_u2_page_title)
UCMR_HOOK(0x55434d0e, ucmr_u2_pool_alloc)
UCMR_HOOK(0x55434d0f, ucmr_u2_pool_other)
#if defined(__powerpc64__)
extern "C" const rt::hook_detail::Rec ucmr_hookrec_ucmr_u2_list_last, ucmr_hookrec_ucmr_u2_list_text,
    ucmr_hookrec_ucmr_u2_page_title, ucmr_hookrec_ucmr_u2_pool_alloc, ucmr_hookrec_ucmr_u2_pool_other;
#endif

namespace page_u2 {

bool init() {
#if defined(__powerpc64__)
    g_last_opd[0] = ucmr_hookrec_ucmr_u2_list_last.entry;
    g_text_opd[0] = ucmr_hookrec_ucmr_u2_list_text.entry;
    g_title_opd[0] = ucmr_hookrec_ucmr_u2_page_title.entry;
    g_alloc_opd[0] = ucmr_hookrec_ucmr_u2_pool_alloc.entry;
    g_other_opd[0] = ucmr_hookrec_ucmr_u2_pool_other.entry;
#else
    g_last_opd[0] = 0x0b;
    g_text_opd[0] = 0x0c;
    g_title_opd[0] = 0x0d;
    g_alloc_opd[0] = 0x0e;
    g_other_opd[0] = 0x0f;
#endif
    g = rt::config().page;
    if (!g.menu) {
        rt::log("page: no RPCN page in this game: R2 opens the system dialogs");
        return false;
    }
    rt::on_frame(frame);
    return true;
}

}  // namespace page_u2
