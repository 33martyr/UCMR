// rpcn_menu.cpp - the RPCN menu that "|R2| RPCN" opens (menu.cpp): the player sets the community DNS server, the RPCN
// server, the account, the password and the token while the game runs, and the layer signs in with them at once.
//
// Uncharted 3: R2 opens the RPCN page in the game's own menu (page.cpp); a press on one of its field rows opens the
// on-screen keyboard for that field here, and its Login row saves and signs in.
//
// Without that page (Uncharted 2, or a menu the maker does not find) the menu is built from the system's own dialogs,
// which both games import: a message dialog (cellMsgDialogOpen2) shows the
// settings and the sign-in status (Yes: change them, No: close), then the on-screen keyboard (cellOskDialog) asks for
// each field in turn, prefilled with its value (cancel keeps it). The result goes to np::cfg(), USRDIR/ucmr/rpcn.cfg
// (the password only in its derived form) and rpcn::restart(); a last dialog says what happens next.
//
// The keyboard reports through the system callbacks the game registers (cellSysutilRegisterCallback). Their
// registration is hooked: each game callback is registered through one of ours, which takes the keyboard's events
// while our keyboard is open and passes everything else on unchanged. Every step runs on the game's main thread (the
// frame function and the callbacks both run inside cellSysutilCheckCallback).
#include "menu.h"
#include "np_common.h"
#include "rpcn.h"

namespace {

enum : uint32_t {
    NID_cellMsgDialogOpen2 = 0x7603d3db,
    NID_cellOskDialogLoadAsync = 0x7fcfc915,
    NID_cellOskDialogUnloadAsync = 0x3d1e1931,
    NID_cellSysutilRegisterCallback = 0x9d98afa0,
    SC_memory_container_create = 341,
    SC_memory_container_destroy = 342,
};
// SDK values: message dialog type bits, its buttons, the keyboard's events and results
enum : uint32_t { MSG_YESNO = 0x11, MSG_OK = 0x21 };   // normal sound | YES/NO buttons, normal sound | OK button
enum : int32_t { BUTTON_YES = 1 };
enum : uint32_t { OSK_FINISHED = 0x0503, OSK_UNLOADED = 0x0504, OSK_FIRST = 0x0502, OSK_LAST = 0x0508 };
enum : int32_t { OSK_OK = 0, OSK_NO_TEXT = 3 };
const uint32_t OSK_MEMORY = 7u << 20;      // the keyboard's memory container
const uint32_t NO_CONTAINER = 0xffffffff;

enum Step : int { IDLE, MAIN_OPEN, MAIN_DONE, OSK_START, OSK_OPEN, OSK_DONE, INFO_OPEN, INFO_DONE };
enum Field : int { F_DNS, F_SERVER, F_ACCOUNT, F_PASSWORD, F_TOKEN, F_COUNT };

volatile int g_step = IDLE;
bool g_single;                          // the keyboard for one field of the RPCN page (page.cpp)
bool g_dirty;                           // the page changed a field that is not saved yet
volatile int32_t g_button;
int g_field;
np::Cfg *g_edit;                        // the settings being edited (heap; wiped afterwards)
uint32_t g_container = NO_CONTAINER;
char g_msg[512];
char g_status[80];

// keyboard structures, big-endian as the system reads them
alignas(8) uint8_t g_osk_param[20];     // CellOskDialogParam {u32 allowed panels, u32 first panel, f32 x, f32 y, s32 prohibit}
alignas(8) uint8_t g_osk_field[12];     // CellOskDialogInputFieldInfo {u32 title (UTF-16), u32 initial text, u32 limit}
alignas(8) uint8_t g_osk_ret[12];       // CellOskDialogCallbackReturnParam {s32 result, s32 length, u32 text}
alignas(8) uint8_t g_osk_title[2 * 96];
alignas(8) uint8_t g_osk_init[2 * 132];
alignas(8) uint8_t g_osk_out[2 * 132];
const uint32_t OSK_OUT_CHARS = 130;

// the game's system callbacks (slot 0..3) and ours
uint32_t g_game_cb[4];
bool g_cb_ours[4];
uint32_t g_cb_opd[4][2];
uint32_t g_dialog_opd[2];

void put_utf16(uint8_t *out, uint32_t cap_chars, const char *s) {
    uint32_t i = 0;
    for (; s[i] && i + 1 < cap_chars; i++) rt::put_be16(out + 2 * i, (uint8_t)s[i]);
    rt::put_be16(out + 2 * i, 0);
}
// the keyboard's text as ASCII (other characters are left out: none of the fields allows them)
void get_ascii(char *out, uint32_t cap, const uint8_t *in, uint32_t chars) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < chars && n + 1 < cap; i++) {
        const uint16_t c = rt::get_be16(in + 2 * i);
        if (!c) break;
        if (c > 0x20 && c < 0x7f) out[n++] = (char)c;
    }
    out[n] = 0;
}

const char *status_words() {
    const np::Cfg &c = np::cfg();
    if (!c.account) return "not signed in";
    switch (rpcn::state()) {
    case rpcn::ONLINE:
        rt::snprintf(g_status, sizeof g_status, "%s", c.user);
        return g_status;
    case rpcn::FAILED:
        switch (rpcn::login_error()) {
        case 7: return "account not found";
        case 8: return "wrong password";
        case 9: return "wrong token";
        default: return "sign-in refused";
        }
    default:
        return "signing in";
    }
}

bool open_dialog(uint32_t type, Step step) {
    g_step = step;
    const int32_t r = (int32_t)rt::import(NID_cellMsgDialogOpen2, type, rt::addr(g_msg), rt::addr(g_dialog_opd), 0, 0);
    if (r != 0) {
        rt::log("rpcn menu: the system dialog did not open (%x)", (uint32_t)r);
        g_step = IDLE;
        return false;
    }
    return true;
}

void show_main() {
    const np::Cfg &c = np::cfg();
    rt::snprintf(g_msg, sizeof g_msg,
                 "RPCN\n\nDNS: %s\nRPCN Server: %s:%u\nAccount: %s\nPassword: %s\nToken: %s\nStatus: %s\n\n"
                 "Change these settings and sign in?",
                 c.dns[0] ? c.dns : "the console's own", c.host, c.port, c.user[0] ? c.user : "none",
                 c.password[0] ? "********" : "none", c.token[0] ? "********" : "none", status_words());
    open_dialog(MSG_YESNO, MAIN_OPEN);
}

void release_keyboard() {
    rt::mem_set(g_osk_init, 0, sizeof g_osk_init);
    rt::mem_set(g_osk_out, 0, sizeof g_osk_out);
    if (g_container != NO_CONTAINER) {
        const uint64_t a[1] = {g_container};
        rt::syscall_v(SC_memory_container_destroy, a, 1);
        g_container = NO_CONTAINER;
    }
}

void release_edit() {
    if (g_edit) {
        rt::mem_set(g_edit, 0, sizeof *g_edit);
        rt::release(g_edit);
        g_edit = nullptr;
    }
    g_dirty = false;
    release_keyboard();
}

// the settings being edited: a copy of the saved ones, made on first use
bool start_edit() {
    if (!g_edit) {
        g_edit = (np::Cfg *)rt::alloc(sizeof(np::Cfg));
        if (!g_edit) return false;
        *g_edit = np::cfg();
    }
    return true;
}

void make_container() {
    uint8_t cid[4] = {};
    const uint64_t a[2] = {rt::addr(cid), OSK_MEMORY};
    if ((int32_t)rt::syscall_v(SC_memory_container_create, a, 2) == 0) g_container = rt::get_be32(cid);
    else rt::log("rpcn menu: no memory container for the keyboard: it opens without one");
}

// The keyboard needs one of our system callbacks registered: normally the game's registrations went through ours;
// if the game registered none, slot 3 gets ours alone.
bool have_callback() {
    for (int i = 0; i < 4; i++)
        if (g_cb_ours[i]) return true;
    g_game_cb[3] = 0;
    g_cb_ours[3] = (int32_t)rt::import(NID_cellSysutilRegisterCallback, 3, rt::addr(g_cb_opd[3]), 0) == 0;
    return g_cb_ours[3];
}

bool open_keyboard() {
    const np::Cfg &c = *g_edit;
    const char *title = "";
    char init[132];
    uint32_t limit = 64;
    switch (g_field) {
    case F_DNS:
        title = "DNS server: the community server's address (a.b.c.d). Empty: the console's own DNS.";
        rt::str_copy(init, sizeof init, c.dns);
        limit = 15;
        break;
    case F_SERVER:
        title = "RPCN Server: host or host:port. Empty: " RELOADED_SERVER_IP;
        if (c.port == 31313) rt::str_copy(init, sizeof init, c.host);
        else rt::snprintf(init, sizeof init, "%s:%u", c.host, c.port);
        limit = 70;
        break;
    case F_ACCOUNT:
        title = "RPCN account name";
        rt::str_copy(init, sizeof init, c.user);
        limit = 16;
        break;
    case F_PASSWORD:
        title = "RPCN password. Empty: keep the saved one";
        init[0] = 0;
        limit = 128;
        break;
    default:
        title = "RPCN token (empty when the account has none)";
        rt::str_copy(init, sizeof init, c.token);
        limit = 64;
        break;
    }
    put_utf16(g_osk_title, sizeof g_osk_title / 2, title);
    put_utf16(g_osk_init, sizeof g_osk_init / 2, init);
    rt::mem_set(init, 0, sizeof init);
    rt::put_be32(g_osk_field, rt::addr(g_osk_title));
    rt::put_be32(g_osk_field + 4, rt::addr(g_osk_init));
    rt::put_be32(g_osk_field + 8, limit);
    rt::mem_set(g_osk_param, 0, sizeof g_osk_param);   // default panels, default position
    rt::put_be32(g_osk_param + 16, 2);                 // no line breaks
    g_step = OSK_OPEN;
    const int32_t r = (int32_t)rt::import(NID_cellOskDialogLoadAsync, g_container, rt::addr(g_osk_param), rt::addr(g_osk_field));
    if (r != 0) {
        rt::log("rpcn menu: the keyboard did not open (%x)", (uint32_t)r);
        g_step = IDLE;
        return false;
    }
    return true;
}

void take_field() {
    const int32_t result = (int32_t)rt::get_be32(g_osk_ret);
    if (result != OSK_OK && result != OSK_NO_TEXT) return;   // cancelled: the value stays
    char v[132];
    if (result == OSK_NO_TEXT) v[0] = 0;
    else get_ascii(v, sizeof v, g_osk_out, OSK_OUT_CHARS);
    np::Cfg &c = *g_edit;
    switch (g_field) {
    case F_DNS: {
        uint32_t ip;
        if (!v[0] || np::parse_ipv4(v, &ip)) rt::str_copy(c.dns, sizeof c.dns, v);
        break;
    }
    case F_SERVER: {
        char host[64];
        uint32_t port = 31313, i = 0;
        for (; v[i] && v[i] != ':' && i + 1 < sizeof host; i++) host[i] = v[i];
        host[i] = 0;
        if (v[i] == ':') {
            port = 0;
            for (uint32_t j = i + 1; v[j] >= '0' && v[j] <= '9' && port < 65536; j++) port = port * 10 + (uint32_t)(v[j] - '0');
        }
        if (!host[0]) rt::str_copy(host, sizeof host, RELOADED_SERVER_IP);
        if (port && port < 65536) {
            if (rt::str_cmp(host, c.host) != 0) c.ip = 0;   // an address kept for the old host does not apply
            rt::str_copy(c.host, sizeof c.host, host);
            c.port = (uint16_t)port;
        }
        break;
    }
    case F_ACCOUNT:
        rt::str_copy(c.user, sizeof c.user, v);
        break;
    case F_PASSWORD:
        if (v[0]) rt::str_copy(c.password, sizeof c.password, v);
        break;
    default:
        rt::str_copy(c.token, sizeof c.token, v);
        break;
    }
    rt::mem_set(v, 0, sizeof v);
}

void apply() {
    np::Cfg &c = *g_edit;
    c.account = np::npid_name_ok(c.user);
    c.active = true;
    np::cfg_set(c);
    np::cfg_save(c);   // a typed password is saved by the client once it has derived it
    rpcn::restart();
    rt::log("rpcn menu: settings saved (account %s, server %s:%u, DNS %s)", c.account ? c.user : "none", c.host, c.port,
            c.dns[0] ? "set" : "the console's");
    if (c.account)
        rt::snprintf(g_msg, sizeof g_msg, "Saved. Signing in to RPCN as %s on %s:%u.\n\nThe status shows next to |R2| RPCN in the main menu.",
                     c.user, c.host, c.port);
    else
        rt::snprintf(g_msg, sizeof g_msg, "Saved, but \"%s\" is not a valid RPCN account name (3 to 16 letters, digits, - or _): not signed in.",
                     c.user);
}

void frame() {
    switch (g_step) {
    case MAIN_DONE:
        if (g_button != BUTTON_YES) {
            g_step = IDLE;
            break;
        }
        if (!start_edit() || !have_callback()) {
            rt::log("rpcn menu: no memory or no system callback for the keyboard");
            release_edit();
            g_step = IDLE;
            break;
        }
        make_container();
        g_field = F_DNS;
        g_step = OSK_START;
        break;
    case OSK_START:
        if (!open_keyboard()) {
            if (g_single) {
                g_single = false;
                release_keyboard();
            } else {
                release_edit();
            }
        }
        break;
    case OSK_DONE:
        take_field();
        if (g_single) {   // one field of the RPCN page: the page shows it, Connect or closing the page saves it
            g_single = false;
            g_dirty = true;
            release_keyboard();
            g_step = IDLE;
            break;
        }
        if (++g_field < F_COUNT) {
            g_step = OSK_START;
            break;
        }
        apply();
        release_edit();
        open_dialog(MSG_OK, INFO_OPEN);
        break;
    case INFO_DONE:
        g_step = IDLE;
        break;
    default:
        break;
    }
}

void open_menu() {
    rt::log("rpcn menu: R2 pressed");
    if (g_step == IDLE && !page::open()) show_main();
}

// one system event for callback slot `slot`
void sysutil_event(int slot, uint32_t status, uint32_t param, uint32_t userdata) {
    if (status >= OSK_FIRST && status <= OSK_LAST && g_step == OSK_OPEN) {
        int first = 0;
        while (first < 4 && !g_cb_ours[first]) first++;
        if (slot != first) return;   // every registered slot gets the event: act once, the game sees none
        if (status == OSK_FINISHED) {
            rt::put_be32(g_osk_ret, 0);
            rt::put_be32(g_osk_ret + 4, OSK_OUT_CHARS);
            rt::put_be32(g_osk_ret + 8, rt::addr(g_osk_out));
            rt::import(NID_cellOskDialogUnloadAsync, rt::addr(g_osk_ret));
        } else if (status == OSK_UNLOADED) {
            g_step = OSK_DONE;
        }
        return;
    }
    if (g_game_cb[slot]) rt::call(g_game_cb[slot], status, param, userdata);
}

}  // namespace

// ------------------------------------------------------------------------------------------- hooks and callbacks
extern "C" void ucmr_rpcn_dialog_cb(int32_t button, uint32_t) {
    g_button = button;
    if (g_step == MAIN_OPEN) g_step = MAIN_DONE;
    else if (g_step == INFO_OPEN) g_step = INFO_DONE;
}
extern "C" void ucmr_sysutil_cb0(uint32_t s, uint32_t p, uint32_t u) { sysutil_event(0, s, p, u); }
extern "C" void ucmr_sysutil_cb1(uint32_t s, uint32_t p, uint32_t u) { sysutil_event(1, s, p, u); }
extern "C" void ucmr_sysutil_cb2(uint32_t s, uint32_t p, uint32_t u) { sysutil_event(2, s, p, u); }
extern "C" void ucmr_sysutil_cb3(uint32_t s, uint32_t p, uint32_t u) { sysutil_event(3, s, p, u); }
// pseudo NIDs (no game imports them): entry code for callbacks the system calls through our descriptors
UCMR_HOOK(0x55434d10, ucmr_rpcn_dialog_cb)
UCMR_HOOK(0x55434d11, ucmr_sysutil_cb0)
UCMR_HOOK(0x55434d12, ucmr_sysutil_cb1)
UCMR_HOOK(0x55434d13, ucmr_sysutil_cb2)
UCMR_HOOK(0x55434d14, ucmr_sysutil_cb3)
#if defined(__powerpc64__)
extern "C" const rt::hook_detail::Rec ucmr_hookrec_ucmr_rpcn_dialog_cb, ucmr_hookrec_ucmr_sysutil_cb0, ucmr_hookrec_ucmr_sysutil_cb1,
    ucmr_hookrec_ucmr_sysutil_cb2, ucmr_hookrec_ucmr_sysutil_cb3;
#endif

// cellSysutilRegisterCallback(slot, func, userdata): the game's callback is registered through ours
extern "C" int32_t ucmr_sysutil_register(uint32_t slot, uint32_t func, uint32_t userdata) {
    if (slot > 3 || !func) return rt::orig(NID_cellSysutilRegisterCallback, slot, func, userdata);
    g_game_cb[slot] = func;
    const int32_t r = rt::orig(NID_cellSysutilRegisterCallback, slot, rt::addr(g_cb_opd[slot]), userdata);
    g_cb_ours[slot] = r == 0;
    return r;
}
UCMR_HOOK(0x9d98afa0, ucmr_sysutil_register)

namespace menu {

bool dialog_open() { return g_step != IDLE; }

const np::Cfg &page_values() { return g_edit ? *g_edit : np::cfg(); }

// The page's Status row, "server/account": the RPCN server answered, and the account is signed in.
const char *status_text() {
    const bool server = rpcn::server_ok(), account = rpcn::state() == rpcn::ONLINE;
    return server ? (account ? "OK/OK" : "OK/ERROR") : (account ? "ERROR/OK" : "ERROR/ERROR");
}

void page_edit(int field) {
    if (g_step != IDLE || field < 0 || field >= F_COUNT) return;
    if (!start_edit() || !have_callback()) {
        rt::log("rpcn menu: no memory or no system callback for the keyboard");
        return;
    }
    make_container();
    g_field = field;
    g_single = true;
    g_step = OSK_START;
}

void page_connect() {
    if (g_step != IDLE || !start_edit()) return;
    apply();
    release_edit();
}

void page_closed() {
    if (g_dirty) page_connect();
    else if (g_step == IDLE) release_edit();
}

void menu_dialogs_init() {
#if defined(__powerpc64__)
    const uint32_t cb[4] = {ucmr_hookrec_ucmr_sysutil_cb0.entry, ucmr_hookrec_ucmr_sysutil_cb1.entry,
                            ucmr_hookrec_ucmr_sysutil_cb2.entry, ucmr_hookrec_ucmr_sysutil_cb3.entry};
    g_dialog_opd[0] = ucmr_hookrec_ucmr_rpcn_dialog_cb.entry;
#else
    const uint32_t cb[4] = {0x11, 0x12, 0x13, 0x14};
    g_dialog_opd[0] = 0x10;
#endif
    // the TOC word: our entry code sets its own, so any value does
    for (int i = 0; i < 4; i++) g_cb_opd[i][0] = cb[i];
    set_handlers(open_menu);
    rt::on_frame(frame);
    page::init();
}

}  // namespace menu
