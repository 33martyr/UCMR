// menu.h - the "|R2| RPCN" prompt in the game's main menu and the R2 press that opens the RPCN menu (menu.cpp), the
// RPCN page that R2 opens (page.cpp) and the system dialogs and keyboard behind them (rpcn_menu.cpp).
#pragma once
#include <stdint.h>

namespace np {
struct Cfg;
}

namespace menu {
typedef void (*OpenFn)();            // R2 pressed: open the RPCN menu (on the game's main thread, once per press)
void init();                         // ps3net_start: swaps the prompt bar's methods (rt::Config::prompt_table)
void set_handlers(OpenFn open);
bool prompt_on_screen();
bool dialog_open();                  // a system dialog or keyboard of ours has the pad (rpcn_menu.cpp)
void menu_dialogs_init();            // rpcn_menu.cpp: its callbacks, the frame step, set_handlers (called by init)
// for the RPCN page (rpcn_menu.cpp)
const np::Cfg &page_values();        // the settings the page shows: the edited ones while the page is open
const char *status_text();           // "server/account", OK or ERROR for each
void page_edit(int field);           // the keyboard for one field (0 DNS, 1 RPCN Server, 2 Account, 3 Password, 4 Token)
void page_connect();                 // save the edited settings and sign in
void page_closed();                  // the page closed: edited settings not yet saved are saved and signed in with
}  // namespace menu

namespace page {
bool init();                         // the RPCN page, when the game has one (menu_dialogs_init)
bool open();                         // R2: opens it; false = no page (the system dialogs open instead)
void pad(uint16_t pressed);          // new presses of the pad's second digital word (U2: X on a row of the page)
// the page's rows, for both games' pages (page.cpp)
enum Row : int { R_DNS, R_SERVER, R_ACCOUNT, R_PASSWORD, R_TOKEN, R_CONNECT, R_STATUS, R_COUNT };
const char *row_text(int row, int column);   // column 0 the label, 1 the value, any other ""
void row_press(int row);             // a field row opens its keyboard, Login saves and signs in
}  // namespace page

// Uncharted 2's RPCN page (page_u2.cpp); page.cpp passes init, open and pad on to it in that game.
namespace page_u2 {
bool init();
bool open();
void pad(uint16_t pressed);
}  // namespace page_u2
