// np_basic.cpp - sceNpBasic* replacements: friends and presence from RPCN, in-game messages over RPCN SendMessage /
// MessageReceived, the event queue and handler, players history; the system GUIs (message / invite / profile
// dialogs) are answered "cancelled" because the layer has no system UI.
//
// Wire formats from our own code: RPCN notifications as the helper reads them (u3_lan_profiles.c so_notify /
// so_on_message, u2_online.cpp), the message as the helper sends it (so_msg_build: MessageDetails {1 com id,
// 3 mainType GENERAL = 1, 4 subType 0, 8 data}). U3 1.19's party messages are {u32 type big-endian, data}: their
// bytes pass through unchanged. SDK behaviour: events are queued, the handler is told on the game's main thread, the
// game takes the event with sceNpBasicGetEvent.
#include "np_common.h"
#include "rpcn.h"

namespace {

// SCE_NP_BASIC_EVENT_*
enum : int32_t {
    EV_OFFLINE = 0, EV_PRESENCE = 1, EV_MESSAGE = 2, EV_ADD_FRIEND_RESULT = 3, EV_END_OF_INITIAL_PRESENCE = 6,
    EV_SEND_ATTACHMENT_RESULT = 7, EV_RECV_ATTACHMENT_RESULT = 8, EV_FRIEND_REMOVED = 10, EV_SEND_MESSAGE_RESULT = 12,
    EV_SEND_INVITATION_RESULT = 13, EV_RECV_INVITATION_RESULT = 14, EV_SEND_CUSTOM_DATA_RESULT = 19,
    EV_RECV_CUSTOM_DATA_RESULT = 20, EV_SEND_URL_ATTACHMENT_RESULT = 22,
};
// SCE_NP_BASIC_PRESENCE_STATE_*
enum : int32_t { PS_OFFLINE = 0, PS_OUT_OF_CONTEXT = 1, PS_IN_CONTEXT = 2 };
// SceNpBasicPresenceDetails (v1): title[128], status[64], comment[64], data[128], u32 size, s32 state = 392 bytes
enum : uint32_t { PD_TITLE = 0, PD_STATUS = 128, PD_COMMENT = 192, PD_DATA = 256, PD_SIZE = 384, PD_STATE = 388 };
// MAX_FRIENDS: what RPCN friends the layer keeps; the maker raises the game's own list (100 on PSN) to the same number
// (ps3elf.cpp, find_friend_capacity). HISTORY: the game's Players Met list holds 50.
enum : uint32_t { MAX_FRIENDS = 250, MAX_EVENTS = 32, HISTORY = 50, HISTORY_WAIT = 120 };

struct Friend {
    char name[17];
    uint8_t online;
    char com[13];
    char title[128];
    char status[64];
    char comment[64];
    uint8_t data[128];
    uint32_t dlen;
};
struct Event {
    int32_t event, ret;
    char from[17];
    bool told;
    uint32_t len;
    uint8_t data[np::MAX_MESSAGE];
};
struct State {
    Friend fr[MAX_FRIENDS];
    uint32_t nfr;
    Event ev[MAX_EVENTS];
    uint32_t eh, et;   // ring
    char history[HISTORY][17];   // players met, newest last; kept in USRDIR/ucmr/players.txt (one name a line)
    uint32_t nhist;
    uint32_t hist_due;           // frames until the list is written (0: nothing to write)
    char hist_text[HISTORY * 18 + 1];
    // our presence (SetPresenceDetails), re-sent after every login
    char title[128], status[64], comment[64];
    uint8_t data[128];
    uint32_t dlen;
    bool have_presence;
};

rt::Lock g_lock;
State *g_s;                 // heap (basic_init)
uint32_t g_handler, g_handler_arg;
char g_com[13];             // registered context, "NPWRxxxxx_yy"
bool g_need_initial;        // initial presence events due (after a login / a registration)
bool g_presence_due;        // our presence must be sent (after a login)

const char *default_com() {
    const uint32_t game = rt::config().game;
    return game == 2 ? "NPWR00462_00" : game == 4 ? "NPWR06418_00" : "NPWR01216_00";
}

Event *push(int32_t event, int32_t ret, const char *from, const uint8_t *d, uint32_t len) {   // g_lock held
    if (!g_s) return nullptr;
    if (g_s->eh - g_s->et >= MAX_EVENTS) g_s->et++;   // full: the oldest goes
    Event &e = g_s->ev[g_s->eh % MAX_EVENTS];
    g_s->eh++;
    e.event = event;
    e.ret = ret;
    rt::str_copy(e.from, sizeof e.from, from ? from : "");
    e.told = false;
    e.len = len > np::MAX_MESSAGE ? np::MAX_MESSAGE : len;
    if (e.len) rt::mem_copy(e.data, d, e.len);
    return &e;
}

int find_friend(const char *n) {   // g_lock held
    for (uint32_t i = 0; i < g_s->nfr; i++)
        if (!rt::str_cmp(g_s->fr[i].name, n)) return (int)i;
    return -1;
}

void clear_presence(Friend &f) {
    f.com[0] = f.title[0] = f.status[0] = f.comment[0] = 0;
    f.dlen = 0;
}

// Reads a C string at *p (bounded by e) into out (truncated to cap). false when unterminated.
bool rd_str(const uint8_t **p, const uint8_t *e, char *out, uint32_t cap) {
    const uint8_t *s = *p;
    while (*p < e && **p) (*p)++;
    if (*p >= e) return false;
    uint32_t k = (uint32_t)(*p - s);
    if (k >= cap) k = cap - 1;
    rt::mem_copy(out, s, k);
    out[k] = 0;
    (*p)++;
    return true;
}
// Presence as RPCN writes it: com id[12], title\0, status\0, comment\0, u32 LE size, data.
bool rd_presence(const uint8_t **p, const uint8_t *e, Friend &f) {
    if (e - *p < 12) return false;
    rt::mem_copy(f.com, *p, 12);
    f.com[12] = 0;
    *p += 12;
    if (!rd_str(p, e, f.title, sizeof f.title) || !rd_str(p, e, f.status, sizeof f.status) ||
        !rd_str(p, e, f.comment, sizeof f.comment) || e - *p < 4)
        return false;
    uint32_t dl = rt::get_le32(*p);
    *p += 4;
    if (dl > (uint32_t)(e - *p)) return false;
    f.dlen = dl > sizeof f.data ? (uint32_t)sizeof f.data : dl;
    rt::mem_copy(f.data, *p, f.dlen);
    *p += dl;
    return true;
}

int32_t presence_state(const Friend &f) {
    if (!f.online) return PS_OFFLINE;
    const char *mine = g_com[0] ? g_com : default_com();
    return f.com[0] && !rt::mem_cmp(f.com, mine, 9) ? PS_IN_CONTEXT : PS_OUT_OF_CONTEXT;
}

void write_presence(uint8_t *o, const Friend &f) {
    int32_t st = presence_state(f);
    np::str_put(o + PD_TITLE, 128, st != PS_OFFLINE ? f.title : "");
    np::str_put(o + PD_STATUS, 64, st != PS_OFFLINE ? f.status : "");
    np::str_put(o + PD_COMMENT, 64, st != PS_OFFLINE ? f.comment : "");
    rt::mem_set(o + PD_DATA, 0, 128);
    uint32_t dl = st == PS_IN_CONTEXT ? f.dlen : 0;   // a game's data only for the same game
    if (dl) rt::mem_copy(o + PD_DATA, f.data, dl);
    rt::put_be32(o + PD_SIZE, dl);
    rt::put_be32(o + PD_STATE, (uint32_t)st);
}

void send_presence_locked() {
    if (!g_s || !g_s->have_presence || rpcn::state() != rpcn::ONLINE) return;
    const char *com = g_com[0] ? g_com : default_com();
    if (rpcn::set_presence(com, g_s->title, g_s->status, g_s->comment, g_s->data, g_s->dlen)) g_presence_due = false;
}

// The players met list as a file: one name a line, oldest first.
void history_path(char *out, uint32_t cap) { rt::snprintf(out, cap, "%s/ucmr/players.txt", rt::usrdir()); }

void history_load() {   // at start, before the game asks
    State &s = *g_s;
    char path[192];
    history_path(path, sizeof path);
    const int32_t n = rt::file_read(path, s.hist_text, sizeof s.hist_text - 1);
    for (int32_t i = 0; i < n && s.nhist < HISTORY;) {
        char name[17];
        uint32_t k = 0;
        bool whole = true;
        for (; i < n && s.hist_text[i] != '\n' && s.hist_text[i] != '\r'; i++) {
            if (k < 16) name[k++] = s.hist_text[i];
            else whole = false;
        }
        while (i < n && (s.hist_text[i] == '\n' || s.hist_text[i] == '\r')) i++;
        name[k] = 0;
        if (whole && np::npid_name_ok(name)) rt::str_copy(s.history[s.nhist++], 17, name);
    }
    if (s.nhist) rt::log("np: %u players met read", s.nhist);
}

// Written on the main thread a moment after the last change, so a match that adds ten players writes once.
void history_save_due() {
    char path[192];
    uint32_t n = 0;
    {
        rt::Guard l(g_lock);
        if (!g_s || !g_s->hist_due || --g_s->hist_due) return;
        State &s = *g_s;
        for (uint32_t i = 0; i < s.nhist; i++) {
            const uint32_t k = (uint32_t)rt::str_len(s.history[i]);
            rt::mem_copy(s.hist_text + n, s.history[i], k);
            n += k;
            s.hist_text[n++] = '\n';
        }
    }
    // hist_text is written under the lock only here, on this thread
    history_path(path, sizeof path);
    if (!rt::file_write(path, g_s->hist_text, n)) rt::log("np: could not write players.txt");
}

void frame() {
    struct Tell { int32_t event, ret; };
    Tell t[MAX_EVENTS];
    uint32_t n = 0, opd, arg;
    history_save_due();
    {
        rt::Guard l(g_lock);
        if (!g_s) return;
        if (g_presence_due) send_presence_locked();
        opd = g_handler;
        arg = g_handler_arg;
        if (!opd) return;
        if (g_need_initial && rpcn::state() == rpcn::ONLINE) {
            g_need_initial = false;
            for (uint32_t i = 0; i < g_s->nfr; i++)
                if (g_s->fr[i].online) push(EV_PRESENCE, 0, g_s->fr[i].name, nullptr, 0);
            push(EV_END_OF_INITIAL_PRESENCE, 0, nullptr, nullptr, 0);
        }
        for (uint32_t i = g_s->et; i != g_s->eh; i++) {
            Event &e = g_s->ev[i % MAX_EVENTS];
            if (e.told) continue;
            e.told = true;
            t[n++] = Tell{e.event, e.ret};
        }
    }
    // SceNpBasicEventHandler(s32 event, s32 retCode, u32 reqId, void *arg)
    for (uint32_t i = 0; i < n; i++) rt::call(opd, np::sx(t[i].event), np::sx(t[i].ret), 0u, arg);
}

void gui_cancel(int32_t event) {
    rt::Guard l(g_lock);
    push(event, (int32_t)np::BASIC_ERROR_CANCEL, nullptr, nullptr, 0);
}

}  // namespace

namespace np {

void basic_init() {
    g_s = (State *)rt::alloc_zero(sizeof(State));
    if (!g_s) rt::log("np: no memory for the friend list (%u bytes)", (uint32_t)sizeof(State));
    else history_load();
    rt::on_frame(frame);
}

void com_id(char out[13]) {
    rt::Guard l(g_lock);
    rt::str_copy(out, 13, g_com[0] ? g_com : default_com());
}

// Friend list of the Login reply: u32 count, then per friend {name\0, u8 online, presence}; then the requests.
void basic_on_login(const uint8_t *p, uint32_t n) {
    rt::Guard l(g_lock);
    if (!g_s) return;
    const uint8_t *e = p + n;
    g_s->nfr = 0;
    if (n >= 4) {
        uint32_t count = rt::get_le32(p);
        p += 4;
        for (uint32_t i = 0; i < count; i++) {
            Friend f;
            rt::mem_set(&f, 0, sizeof f);
            if (!rd_str(&p, e, f.name, sizeof f.name) || p >= e) break;
            f.online = *p++ != 0;
            if (!rd_presence(&p, e, f)) break;
            if (g_s->nfr < MAX_FRIENDS) g_s->fr[g_s->nfr++] = f;
        }
    }
    g_need_initial = true;
    g_presence_due = true;
    rt::log("np: %u friends", g_s->nfr);
}

void basic_on_rpcn_lost() {
    rt::Guard l(g_lock);
    if (!g_s) return;
    for (uint32_t i = 0; i < g_s->nfr; i++) { g_s->fr[i].online = 0; clear_presence(g_s->fr[i]); }
}

void basic_on_notify(uint16_t type, const uint8_t *b, uint32_t n) {
    rt::Guard l(g_lock);
    if (!g_s) return;
    const uint8_t *p = b, *e = b + n;
    char name[17];
    switch (type) {
    case rpcn::N_FRIEND_QUERY:   // {name}: someone asks to be our friend (the console shows it in its own UI)
        if (rd_str(&p, e, name, sizeof name)) rt::log("np: friend request from %s", name);
        return;
    case rpcn::N_FRIEND_NEW: {   // {u8 online, name}
        if (p >= e) return;
        uint8_t on = *p++;
        if (!rd_str(&p, e, name, sizeof name)) return;
        int i = find_friend(name);
        if (i < 0 && g_s->nfr < MAX_FRIENDS) {
            i = (int)g_s->nfr++;
            rt::mem_set(&g_s->fr[i], 0, sizeof(Friend));
            rt::str_copy(g_s->fr[i].name, 17, name);
        }
        if (i < 0) return;
        g_s->fr[i].online = on != 0;
        push(on ? EV_PRESENCE : EV_OFFLINE, 0, name, nullptr, 0);
        return;
    }
    case rpcn::N_FRIEND_LOST: {   // {name}
        if (!rd_str(&p, e, name, sizeof name)) return;
        int i = find_friend(name);
        if (i < 0) return;
        for (uint32_t k = (uint32_t)i; k + 1 < g_s->nfr; k++) g_s->fr[k] = g_s->fr[k + 1];
        g_s->nfr--;
        push(EV_FRIEND_REMOVED, 0, name, nullptr, 0);
        return;
    }
    case rpcn::N_FRIEND_STATUS: {   // {u8 online, u64 timestamp, name}: presence is cleared on a status change
        if (e - p < 9) return;
        uint8_t on = *p;
        p += 9;
        if (!rd_str(&p, e, name, sizeof name)) return;
        int i = find_friend(name);
        if (i < 0) return;
        g_s->fr[i].online = on != 0;
        clear_presence(g_s->fr[i]);
        push(on ? EV_PRESENCE : EV_OFFLINE, 0, name, nullptr, 0);
        return;
    }
    case rpcn::N_FRIEND_PRESENCE: {   // {name, presence}
        if (!rd_str(&p, e, name, sizeof name)) return;
        int i = find_friend(name);
        if (i < 0) return;
        Friend f = g_s->fr[i];
        if (!rd_presence(&p, e, f)) return;
        f.online = 1;
        g_s->fr[i] = f;
        push(EV_PRESENCE, 0, name, nullptr, 0);
        return;
    }
    case rpcn::N_MESSAGE: {   // {sender\0, u32 LE size, MessageDetails}
        if (!rd_str(&p, e, name, sizeof name) || e - p < 4) return;
        uint32_t sz = rt::get_le32(p);
        p += 4;
        if (sz > (uint32_t)(e - p)) return;
        rpcn::PbIn in;
        in.init(p, sz);
        uint32_t f, sn, main_type = 0;
        uint64_t v;
        const uint8_t *sp, *com = nullptr, *data = nullptr;
        uint32_t cl = 0, dl = 0;
        while (in.next(&f, &v, &sp, &sn)) {
            if (f == 1 && sp) { com = sp; cl = sn; }
            else if (f == 3 && sp) main_type = rpcn::pb_wrapped(sp, sn);
            else if (f == 8 && sp) { data = sp; dl = sn; }
        }
        const char *mine = g_com[0] ? g_com : default_com();
        if (in.err || !com || cl < 9 || rt::mem_cmp(com, mine, 9)) { rt::log("np: message from %s for another title dropped", name); return; }
        // GENERAL (1); 0 = helpers v7.60..v7.65 (our helper's rule)
        if (main_type > rpcn::MSG_GENERAL || !data || !dl || dl > MAX_MESSAGE) {
            rt::log("np: message from %s dropped (type %u, %u bytes)", name, main_type, dl);
            return;
        }
        push(EV_MESSAGE, 0, name, data, dl);
        return;
    }
    default:
        return;
    }
}

void basic_on_add_friend(const char *npid, int error) {
    rt::Guard l(g_lock);
    // 28 AlreadyFriend counts as done
    push(EV_ADD_FRIEND_RESULT, error == 0 || error == 28 ? 0 : (int32_t)BASIC_ERROR_SEND_FAILED, npid, nullptr, 0);
}

}  // namespace np

using namespace np;

// ============================================================================================ hooks
// sceNpBasicRegisterHandler(const SceNpCommunicationId *context, handler, arg)
// SceNpCommunicationId {char data[9]; char term; u8 num; char dummy} -> "NPWRxxxxx_yy"
extern "C" int32_t np_basic_register_handler(uint32_t context, uint32_t handler, uint32_t arg) {
    if (!active()) return rt::orig(0xbcc09fe7, context, handler, arg);
    if (!context || !handler) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    const uint8_t *c = (const uint8_t *)rt::ptr(context);
    rt::Guard l(g_lock);
    for (int i = 0; i < 9; i++) g_com[i] = (char)c[i];
    g_com[9] = '_';
    g_com[10] = (char)('0' + c[10] / 10 % 10);
    g_com[11] = (char)('0' + c[10] % 10);
    g_com[12] = 0;
    g_handler = handler;
    g_handler_arg = arg;
    g_need_initial = true;
    rt::log("np: basic handler registered for %s", g_com);
    return 0;
}
UCMR_HOOK(0xbcc09fe7, np_basic_register_handler)

extern "C" int32_t np_basic_unregister_handler() {
    if (!active()) return rt::orig(0xacb9ee8e);
    rt::Guard l(g_lock);
    g_handler = 0;
    g_handler_arg = 0;
    return 0;
}
UCMR_HOOK(0xacb9ee8e, np_basic_unregister_handler)

// sceNpBasicGetEvent(s32 *event, SceNpUserInfo *from, void *data, u32 *size)
extern "C" int32_t np_basic_get_event(uint32_t event, uint32_t from, uint32_t data, uint32_t size) {
    if (!active()) return rt::orig(0xe035f7d6, event, from, data, size);
    if (!event || !from) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    if (!g_s) return (int32_t)BASIC_ERROR_NO_EVENT;
    uint32_t i = g_s->et;
    while (i != g_s->eh && !g_s->ev[i % MAX_EVENTS].told) i++;
    if (i == g_s->eh) return (int32_t)BASIC_ERROR_NO_EVENT;
    const Event &e = g_s->ev[i % MAX_EVENTS];   // written out first, then removed (no copy on the game's stack)
    rt::put_be32((uint8_t *)rt::ptr(event), (uint32_t)e.event);
    uint8_t *u = (uint8_t *)rt::ptr(from);
    if (e.from[0]) user_info_write(u, e.from, nullptr);
    else rt::mem_set(u, 0, USER_INFO_SIZE);
    if (size) {
        uint8_t *sz = (uint8_t *)rt::ptr(size);
        uint32_t cap = rt::get_be32(sz), k = e.len;
        if (k > cap) k = cap;
        if (k && data) to_game(data, e.data, k);
        rt::put_be32(sz, data ? k : 0);
    }
    for (uint32_t k = i; k != g_s->et; k--) g_s->ev[k % MAX_EVENTS] = g_s->ev[(k - 1) % MAX_EVENTS];   // close the gap
    g_s->et++;
    return 0;
}
UCMR_HOOK(0xe035f7d6, np_basic_get_event)

extern "C" int32_t np_basic_get_friend_list_entry_count(uint32_t count) {
    if (!active()) return rt::orig(0xafef640d, count);
    if (!count) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    rt::put_be32((uint8_t *)rt::ptr(count), g_s ? g_s->nfr : 0);
    return 0;
}
UCMR_HOOK(0xafef640d, np_basic_get_friend_list_entry_count)

extern "C" int32_t np_basic_get_friend_list_entry(uint32_t index, uint32_t npid) {
    if (!active()) return rt::orig(0x04372385, index, npid);
    if (!npid) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    if (!g_s || index >= g_s->nfr) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    npid_write((uint8_t *)rt::ptr(npid), g_s->fr[index].name);
    return 0;
}
UCMR_HOOK(0x04372385, np_basic_get_friend_list_entry)

// sceNpBasicGetFriendPresenceByIndex(u32 index, SceNpUserInfo *user, SceNpBasicPresenceDetails *pres, u32 options)
extern "C" int32_t np_basic_get_friend_presence_by_index(uint32_t index, uint32_t user, uint32_t pres, uint32_t options) {
    if (!active()) return rt::orig(0x32c78a6a, index, user, pres, options);
    if (!user || !pres) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    if (!g_s || index >= g_s->nfr) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    user_info_write((uint8_t *)rt::ptr(user), g_s->fr[index].name, nullptr);
    write_presence((uint8_t *)rt::ptr(pres), g_s->fr[index]);
    return 0;
}
UCMR_HOOK(0x32c78a6a, np_basic_get_friend_presence_by_index)

// sceNpBasicGetFriendPresenceByNpId(const SceNpId *npid, SceNpBasicPresenceDetails *pres, u32 options)
extern "C" int32_t np_basic_get_friend_presence_by_npid(uint32_t npid, uint32_t pres, uint32_t options) {
    if (!active()) return rt::orig(0xfd39ae13, npid, pres, options);
    char name[17];
    if (!npid || !pres || !npid_read((const uint8_t *)rt::ptr(npid), name)) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    int i = g_s ? find_friend(name) : -1;
    if (i < 0) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    write_presence((uint8_t *)rt::ptr(pres), g_s->fr[i]);
    return 0;
}
UCMR_HOOK(0xfd39ae13, np_basic_get_friend_presence_by_npid)

// sceNpBasicSetPresenceDetails(const SceNpBasicPresenceDetails *pres, u32 options)
// options: SET_DATA 1, SET_STATUS 2 (status and comment)
extern "C" int32_t np_basic_set_presence_details(uint32_t pres, uint32_t options) {
    if (!active()) return rt::orig(0xbe81c71c, pres, options);
    if (!pres || !(options & 3)) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    const uint8_t *p = (const uint8_t *)rt::ptr(pres);
    uint32_t size = rt::get_be32(p + PD_SIZE);
    if ((options & 1) && size > 128) return (int32_t)BASIC_ERROR_EXCEEDS_MAX;
    rt::Guard l(g_lock);
    if (!g_s) return (int32_t)BASIC_ERROR_NOT_REGISTERED;
    State &s = *g_s;
    if (!s.have_presence) {   // the title: the game's own text, else the game's name
        const uint32_t game = rt::config().game;
        const char *def = game == 2 ? "Uncharted 2: Among Thieves" : game == 4 ? "The Last of Us" : "Uncharted 3: Drake's Deception";
        rt::str_copy(s.title, sizeof s.title, def);
    }
    if (p[PD_TITLE]) { for (uint32_t i = 0; i < 127; i++) s.title[i] = (char)p[PD_TITLE + i]; s.title[127] = 0; }
    if (options & 2) {
        for (uint32_t i = 0; i < 63; i++) s.status[i] = (char)p[PD_STATUS + i];
        s.status[63] = 0;
        for (uint32_t i = 0; i < 63; i++) s.comment[i] = (char)p[PD_COMMENT + i];
        s.comment[63] = 0;
    }
    if (options & 1) {
        rt::mem_copy(s.data, p + PD_DATA, size);
        s.dlen = size;
    }
    s.have_presence = true;
    g_presence_due = true;
    send_presence_locked();
    return 0;
}
UCMR_HOOK(0xbe81c71c, np_basic_set_presence_details)

// sceNpBasicSendMessage(const SceNpId *to, const void *data, size_t size)
extern "C" int32_t np_basic_send_message(uint32_t to, uint32_t data, uint32_t size) {
    if (!active()) return rt::orig(0xec0a1fbf, to, data, size);
    if (!to || !data || !size) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    if (size > MAX_MESSAGE) return (int32_t)BASIC_ERROR_EXCEEDS_MAX;
    char name[17];
    if (!npid_read((const uint8_t *)rt::ptr(to), name) || !npid_name_ok(name)) return (int32_t)BASIC_ERROR_BAD_ID;
    if (rpcn::state() != rpcn::ONLINE) return (int32_t)BASIC_ERROR_NOT_CONNECTED;
    char com[13];
    com_id(com);
    // the data goes straight from game memory into the request (no big buffer on the game's stack)
    if (!rpcn::send_message(name, com, rpcn::MSG_GENERAL, 0, (const uint8_t *)rt::ptr(data), size))
        return (int32_t)BASIC_ERROR_BUSY;
    return 0;
}
UCMR_HOOK(0xec0a1fbf, np_basic_send_message)

// sceNpBasicAddFriend(const SceNpId *contact, const char *body, sys_memory_container_t): an RPCN friend request;
// the result arrives as ADD_FRIEND_RESULT.
extern "C" int32_t np_basic_add_friend(uint32_t contact, uint32_t body, uint32_t container) {
    if (!active()) return rt::orig(0x27c69eba, contact, body, container);
    char name[17];
    if (!contact || !npid_read((const uint8_t *)rt::ptr(contact), name) || !npid_name_ok(name))
        return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    if (!rpcn::add_friend(name)) return (int32_t)BASIC_ERROR_NOT_CONNECTED;
    return 0;
}
UCMR_HOOK(0x27c69eba, np_basic_add_friend)

// The system message dialogs: no system UI here, so they end at once as if the player backed out.
// sceNpBasicSendMessageGui(const SceNpBasicMessageDetails *msg, sys_memory_container_t): msg +8 = u16 mainType
extern "C" int32_t np_basic_send_message_gui(uint32_t msg, uint32_t container) {
    if (!active()) return rt::orig(0x01fbbc9b, msg, container);
    if (!msg) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    uint16_t main_type = rt::get_be16((const uint8_t *)rt::ptr(msg) + 8);
    int32_t ev = main_type == rpcn::MSG_DATA_ATTACHMENT ? EV_SEND_ATTACHMENT_RESULT
               : main_type == rpcn::MSG_INVITE          ? EV_SEND_INVITATION_RESULT
               : main_type == rpcn::MSG_CUSTOM_DATA     ? EV_SEND_CUSTOM_DATA_RESULT
               : main_type == 5                         ? EV_SEND_URL_ATTACHMENT_RESULT
                                                        : EV_SEND_MESSAGE_RESULT;
    gui_cancel(ev);
    return 0;
}
UCMR_HOOK(0x01fbbc9b, np_basic_send_message_gui)

// sceNpBasicRecvMessageCustom(u16 mainType, u32 recvOptions, sys_memory_container_t)
extern "C" int32_t np_basic_recv_message_custom(uint32_t main_type, uint32_t options, uint32_t container) {
    if (!active()) return rt::orig(0x806960ab, main_type, options, container);
    int32_t ev = (main_type & 0xffff) == rpcn::MSG_INVITE        ? EV_RECV_INVITATION_RESULT
               : (main_type & 0xffff) == rpcn::MSG_CUSTOM_DATA   ? EV_RECV_CUSTOM_DATA_RESULT
                                                                 : EV_RECV_ATTACHMENT_RESULT;
    gui_cancel(ev);
    return 0;
}
UCMR_HOOK(0x806960ab, np_basic_recv_message_custom)

extern "C" int32_t np_basic_abort_gui() {
    if (!active()) return rt::orig(0x481ce0e8);
    return 0;
}
UCMR_HOOK(0x481ce0e8, np_basic_abort_gui)

// sceNpBasicRecvMessageAttachmentLoad(SceNpBasicAttachmentDataId id, container): no attachments exist here
extern "C" int32_t np_basic_recv_message_attachment_load(uint32_t id, uint32_t container) {
    if (!active()) return rt::orig(0x64a704cc, id, container);
    return (int32_t)BASIC_ERROR_INVALID_DATA_ID;
}
UCMR_HOOK(0x64a704cc, np_basic_recv_message_attachment_load)

// sceNpBasicMarkMessageAsUsed(SceNpBasicMessageId id): system inbox messages only; there are none here
extern "C" int32_t np_basic_mark_message_as_used(uint32_t id) {
    if (!active()) return rt::orig(0xe1c9f675, id);
    return 0;
}
UCMR_HOOK(0xe1c9f675, np_basic_mark_message_as_used)

// sceNpBasicGetMessageEntryCount(u32 type, u32 *count): the system inbox is empty
extern "C" int32_t np_basic_get_message_entry_count(uint32_t type, uint32_t count) {
    if (!active()) return rt::orig(0xecd503de, type, count);
    if (!count) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    rt::put_be32((uint8_t *)rt::ptr(count), 0);
    return 0;
}
UCMR_HOOK(0xecd503de, np_basic_get_message_entry_count)

// sceNpBasicGetCustomInvitationEntryCount(u32 *count) (U2): the system's custom-invitation box is empty too
extern "C" int32_t np_basic_get_custom_invitation_entry_count(uint32_t count) {
    if (!active()) return rt::orig(0xa8afa7d4, count);
    if (!count) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    rt::put_be32((uint8_t *)rt::ptr(count), 0);
    return 0;
}
UCMR_HOOK(0xa8afa7d4, np_basic_get_custom_invitation_entry_count)

// Players history: a local list (newest last), kept in a file across starts (history_load / history_save_due). The
// game's Players Met tab reads it, and sends a friend request for a player chosen there with sceNpBasicAddFriend.
// sceNpBasicAddPlayersHistory(const SceNpId *npid, const char *description)
extern "C" int32_t np_basic_add_players_history(uint32_t npid, uint32_t description) {
    if (!active()) return rt::orig(0x168a3117, npid, description);
    char name[17];
    if (!npid || !npid_read((const uint8_t *)rt::ptr(npid), name)) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    if (!g_s) return 0;
    State &s = *g_s;
    for (uint32_t i = 0; i < s.nhist; i++)
        if (!rt::str_cmp(s.history[i], name)) {
            for (uint32_t k = i; k + 1 < s.nhist; k++) rt::str_copy(s.history[k], 17, s.history[k + 1]);
            s.nhist--;
            break;
        }
    if (s.nhist == HISTORY) {
        for (uint32_t k = 0; k + 1 < HISTORY; k++) rt::str_copy(s.history[k], 17, s.history[k + 1]);
        s.nhist--;
    }
    rt::str_copy(s.history[s.nhist++], 17, name);
    s.hist_due = HISTORY_WAIT;
    return 0;
}
UCMR_HOOK(0x168a3117, np_basic_add_players_history)

// sceNpBasicGetPlayersHistoryEntryCount(u32 options, u32 *count)
extern "C" int32_t np_basic_get_players_history_entry_count(uint32_t options, uint32_t count) {
    if (!active()) return rt::orig(0xa15f35fe, options, count);
    if (!count) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    rt::put_be32((uint8_t *)rt::ptr(count), g_s ? g_s->nhist : 0);
    return 0;
}
UCMR_HOOK(0xa15f35fe, np_basic_get_players_history_entry_count)

// sceNpBasicGetPlayersHistoryEntry(u32 options, u32 index, SceNpId *npid)
extern "C" int32_t np_basic_get_players_history_entry(uint32_t options, uint32_t index, uint32_t npid) {
    if (!active()) return rt::orig(0xbab91fc9, options, index, npid);
    if (!npid) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    rt::Guard l(g_lock);
    if (!g_s || index >= g_s->nhist) return (int32_t)BASIC_ERROR_INVALID_ARGUMENT;
    npid_write((uint8_t *)rt::ptr(npid), g_s->history[index]);
    return 0;
}
UCMR_HOOK(0xbab91fc9, np_basic_get_players_history_entry)
