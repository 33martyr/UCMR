// menu.cpp - the in-game way into RPCN: a "|R2| RPCN" prompt in the main menu's prompt bar, next to the game's own
// "Options" / "Credits" prompts, and the R2 press that opens the RPCN menu (rpcn_menu.cpp).
//
// The prompt bar asks a source object, per prompt index, for: the last index (method +0x1c), the text (+0x20), the
// pad button that triggers it (+0x30) and the event it sends (+0x68). It draws every index whose event and text are
// set, and it acts on a press only when the event and the button are both set. The maker finds that method table in
// the player's executable (find_prompt_table) and writes its address into rt::Config; here four of its descriptors are
// swapped for ours, which answer for one extra index and pass every other one on as the game's index - 1. The bar
// draws from the last index down to index 0, left to right, so ours is index 0: the rightmost, last prompt.
//   last index  -> the game's answer + 1
//   text        -> "|R2| RPCN" (the sign-in status is in the RPCN menu)
//   button      -> 0 (the bar never acts on it; the R2 press is read from the pad below)
//   event       -> any non-zero value (so the bar draws it)
// Uncharted 2's main menu (with and without a save) has a different bar: its panel control, a class whose method
// table is in writable data, answers the bottom bar with one entry "|T| Credits" (none while a game check is false).
// The bar asks the panel for the last index (slot 6), each entry's text (slot 7: index, and a flag that asks
// for nothing), its menu action (slot 10) and its press callback (slot 20). The maker finds the table
// (find_help_bar) and writes its address into rt::Config; here those four slots are swapped for ours, which answer
// one more entry after the game's last one and pass every other question on unchanged:
//   last index        -> the game's answer + 1
//   text              -> "|R2| RPCN" for our index
//   action            -> none for our index (the R2 press is read from the pad below)
//   callback          -> our own id for our index (the bar leaves out an entry whose id is 0)
// The R2 press: cellPadGetData's result, a rising edge of R2, counts only while the bar has asked for our text in the
// last quarter second (the menu is on screen). Without a prompt table or help bar (a game whose bar is not known)
// R2 + SELECT opens the menu wherever the game is.
#include "menu.h"

#include "rt.h"

namespace menu {
namespace {

enum { M_LAST, M_TEXT, M_BUTTON, M_EVENT, M_COUNT };
const uint32_t SLOT_OFF[M_COUNT] = {0x1c, 0x20, 0x30, 0x68};
const uint32_t OUR_EVENT = 0x52504e31;   // "RPN1": any non-zero value; the bar never sends it (our button is 0)

uint32_t g_table;                // the method table, 0 = not swapped
uint32_t g_orig[M_COUNT];        // the game's descriptors
uint32_t g_ours[M_COUNT][2];     // our descriptors {entry, the game's TOC}
volatile uint64_t g_seen_us;     // the last time the bar asked for our prompt's text
volatile bool g_open;            // R2 was pressed: the frame function opens the menu
uint16_t g_last_pad[8];          // the previous digital2 word per pad port
char g_text[16];
OpenFn g_open_fn;
enum { H_LAST, H_TEXT, H_ACTION, H_CALLBACK, H_COUNT };
const uint32_t H_SLOT[H_COUNT] = {6, 7, 10, 20};   // U2 main menu panel: method table slots
uint32_t g_panel;                // U2: the main menu panel's method table, 0 = not swapped
uint32_t g_panel_orig[H_COUNT];  // the game's descriptors
uint32_t g_panel_ours[H_COUNT][2];
volatile int32_t g_panel_index = -2;   // our entry's index: the game's last index + 1 (-2 = not asked yet)
char g_empty[1];

int32_t game_last(uint32_t src) { return (int32_t)rt::call(g_orig[M_LAST], src); }

void frame() {
    if (!g_open) return;
    g_open = false;
    if (g_open_fn) g_open_fn();
}

}  // namespace

void set_handlers(OpenFn open) {
    g_open_fn = open;
}

bool prompt_on_screen() { return g_seen_us && rt::now_us() - g_seen_us < 250000; }

}  // namespace menu

// ------------------------------------------------------------------------------------------- the swapped methods
extern "C" int32_t ucmr_menu_last(uint32_t src) { return menu::game_last(src) + 1; }

extern "C" uint32_t ucmr_menu_text(uint32_t src, uint32_t index, uint32_t flag) {
    using namespace menu;
    if (index) return (uint32_t)rt::call(g_orig[M_TEXT], src, index - 1, flag);
    if (flag) return (uint32_t)rt::call(g_orig[M_TEXT], src, (uint32_t)(game_last(src) + 1), flag);   // as before: none
    if (!g_seen_us) rt::log("menu: the prompt bar shows the R2 RPCN prompt");
    g_seen_us = rt::now_us();
    rt::str_copy(g_text, sizeof g_text, "|R2| RPCN");
    return (uint32_t)(uintptr_t)g_text;
}

extern "C" uint32_t ucmr_menu_button(uint32_t src, uint32_t index) {
    using namespace menu;
    if (!index) return 0;
    return (uint32_t)rt::call(g_orig[M_BUTTON], src, index - 1);
}

extern "C" uint32_t ucmr_menu_event(uint32_t src, uint32_t index) {
    using namespace menu;
    if (!index) return OUR_EVENT;
    return (uint32_t)rt::call(g_orig[M_EVENT], src, index - 1);
}

// U2's main menu panel (see the top). The index arrives sign-extended in r4.
extern "C" int32_t ucmr_panel_last(uint32_t self) {
    using namespace menu;
    const int32_t last = (int32_t)rt::call(g_panel_orig[H_LAST], self) + 1;
    g_panel_index = last;
    return last;
}
extern "C" uint32_t ucmr_panel_text(uint32_t self, int64_t index, uint32_t nothing) {
    using namespace menu;
    if (index != g_panel_index) return (uint32_t)rt::call(g_panel_orig[H_TEXT], self, (uint64_t)index, nothing);
    if (nothing) return rt::addr(g_empty);
    if (!g_seen_us) rt::log("menu: the main menu shows the R2 RPCN prompt");
    g_seen_us = rt::now_us();
    rt::str_copy(g_text, sizeof g_text, "|R2| RPCN");
    return rt::addr(g_text);
}
extern "C" int32_t ucmr_panel_action(uint32_t self, int64_t index, uint32_t arg) {
    using namespace menu;
    if (index == g_panel_index) return -1;   // no menu action: no button of the game's matches it
    return (int32_t)rt::call(g_panel_orig[H_ACTION], self, (uint64_t)index, arg);
}
extern "C" uint32_t ucmr_panel_callback(uint32_t self, int64_t index) {
    using namespace menu;
    if (index == g_panel_index) return OUR_EVENT;   // the bar shows an entry only when this is not 0
    return (uint32_t)rt::call(g_panel_orig[H_CALLBACK], self, (uint64_t)index);
}

// Pseudo NIDs: no game imports these, so the maker binds no stub to them; the records give us entry code that sets
// up our TOC and frame exactly as for a hooked import.
UCMR_HOOK(0x55434d01, ucmr_menu_last)
UCMR_HOOK(0x55434d02, ucmr_menu_text)
UCMR_HOOK(0x55434d03, ucmr_menu_button)
UCMR_HOOK(0x55434d04, ucmr_menu_event)
UCMR_HOOK(0x55434d07, ucmr_panel_last)
UCMR_HOOK(0x55434d08, ucmr_panel_text)
UCMR_HOOK(0x55434d09, ucmr_panel_action)
UCMR_HOOK(0x55434d0a, ucmr_panel_callback)
#if defined(__powerpc64__)
extern "C" const rt::hook_detail::Rec ucmr_hookrec_ucmr_menu_last, ucmr_hookrec_ucmr_menu_text, ucmr_hookrec_ucmr_menu_button,
    ucmr_hookrec_ucmr_menu_event, ucmr_hookrec_ucmr_panel_last, ucmr_hookrec_ucmr_panel_text, ucmr_hookrec_ucmr_panel_action,
    ucmr_hookrec_ucmr_panel_callback;
#endif

// cellPadGetData(port, CellPadData *): {s32 len; u16 button[64]}; button[3] is the second digital word (R2 = 0x02,
// SELECT is in button[2] = 0x01). len 0 = nothing new since the last call.
extern "C" int32_t ucmr_pad_get_data(uint32_t port, uint32_t data) {
    using namespace menu;
    const int32_t r = rt::orig(0x8b72cda1, port, data);
    if (r != 0 || !data) return r;
    uint8_t *d = (uint8_t *)rt::ptr(data);
    if ((int32_t)rt::get_be32(d) <= 3) return r;
    uint8_t *b = d + 4;                  // u16 button[]: [2] digital 1, [3] digital 2
    if (dialog_open()) {                 // the system dialog has the pad: the game sees no buttons
        rt::put_be16(b + 4, 0);
        rt::put_be16(b + 6, 0);
        return r;
    }
    const uint16_t now = rt::get_be16(b + 6), before = port < 8 ? g_last_pad[port] : now;
    if (port < 8) g_last_pad[port] = now;
    page::pad(now & ~before);
    const bool r2 = (now & 0x02) && !(before & 0x02);
    if (!r2) return r;
    if (g_table || g_panel ? prompt_on_screen() : (rt::get_be16(b + 4) & 0x01) != 0) g_open = true;
    return r;
}
UCMR_HOOK(0x8b72cda1, ucmr_pad_get_data)

namespace menu {
namespace {

// U2: swap the main menu panel's four methods (see the top). False when there is none or it looks different.
bool init_panel() {
    const uint32_t table = rt::config().help_bar;
    if (!table) return false;
#if defined(__powerpc64__)
    const uint32_t entry[H_COUNT] = {ucmr_hookrec_ucmr_panel_last.entry, ucmr_hookrec_ucmr_panel_text.entry,
                                     ucmr_hookrec_ucmr_panel_action.entry, ucmr_hookrec_ucmr_panel_callback.entry};
#else
    const uint32_t entry[H_COUNT] = {7, 8, 9, 10};
#endif
    uint32_t toc = 0;
    for (int i = 0; i < H_COUNT; ++i) {
        const uint32_t d = rt::get_be32((const uint8_t *)rt::ptr(table + 4 * H_SLOT[i]));
        const uint32_t d_toc = d ? rt::get_be32((const uint8_t *)rt::ptr(d + 4)) : 0;
        if (!d || (i && d_toc != toc)) {
            rt::log("menu: the main menu panel at %08x does not look as expected: no R2 prompt", table);
            return false;
        }
        toc = d_toc;
        g_panel_orig[i] = d;
    }
    for (int i = 0; i < H_COUNT; ++i) {
        g_panel_ours[i][0] = entry[i];
        g_panel_ours[i][1] = toc;
    }
    for (int i = 0; i < H_COUNT; ++i) rt::put_be32((uint8_t *)rt::ptr(table + 4 * H_SLOT[i]), rt::addr(g_panel_ours[i]));
    g_panel = table;
    rt::log("menu: R2 RPCN prompt added to the main menu panel at %08x", table);
    return true;
}

}  // namespace

void init() {
    menu_dialogs_init();
    rt::on_frame(frame);
    const uint32_t table = rt::config().prompt_table;
    if (!table) {
        if (!init_panel()) rt::log("menu: no prompt bar in this game: R2 + SELECT opens the RPCN menu");
        return;
    }
#if defined(__powerpc64__)
    const uint32_t entry[M_COUNT] = {ucmr_hookrec_ucmr_menu_last.entry, ucmr_hookrec_ucmr_menu_text.entry,
                                     ucmr_hookrec_ucmr_menu_button.entry, ucmr_hookrec_ucmr_menu_event.entry};
#else
    const uint32_t entry[M_COUNT] = {1, 2, 3, 4};
#endif
    uint8_t *slot[M_COUNT];
    uint32_t toc = 0;
    for (int i = 0; i < M_COUNT; ++i) {
        slot[i] = (uint8_t *)rt::ptr(table + SLOT_OFF[i]);
        const uint32_t d = rt::get_be32(slot[i]);
        const uint32_t d_toc = d ? rt::get_be32((const uint8_t *)rt::ptr(d + 4)) : 0;
        if (!d || (i && d_toc != toc)) {
            rt::log("menu: the prompt bar at %08x does not look as expected: no R2 prompt", table);
            return;
        }
        toc = d_toc;
    }
    for (int i = 0; i < M_COUNT; ++i) {
        g_orig[i] = rt::get_be32(slot[i]);
        g_ours[i][0] = entry[i];
        g_ours[i][1] = toc;
    }
    for (int i = 0; i < M_COUNT; ++i) rt::put_be32(slot[i], rt::addr(g_ours[i]));
    g_table = table;
    rt::log("menu: R2 RPCN prompt added to the prompt bar at %08x", table);
}

}  // namespace menu
