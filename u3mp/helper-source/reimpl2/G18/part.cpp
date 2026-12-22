// G18: the friend list (set-up, fetch, add, refresh, tear-down), the own presence data, the quick-action menus of
// the friend and players-met rows, the wait popup. Written from spec/G18_friends_list.md.

// ---- functions and types of other groups, of the C part and of the shared tools

extern "C" {
uint8_t *u3h_fr_ent(uintptr_t base, uint32_t i);
int u3h_fr_strcmp(uintptr_t base, const void *a, const void *b);
void u3h_fr_sort(uint8_t *entries, int64_t n);
uint8_t *u3h_friend_storage(int which);
int32_t u3h_friend_count(uintptr_t base);
int32_t u3h_friend_get(uintptr_t base, uint32_t i, uint8_t *id, uint8_t *presence);
int32_t u3h_presence(uintptr_t base, const uint8_t *id, uint8_t *presence);
int32_t u3h_presence_set(uintptr_t base, const uint8_t *details, uint32_t options);
uint32_t u3h_fr_key(uintptr_t base);
uint8_t *u3h_fr_pdata(uintptr_t base, uint8_t *e);
void u3h_fr_qa_push(uintptr_t base, void *q);
int u3x_quick_action_add(QuickActions *q, uint32_t text, uint32_t action);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
uint8_t *u3h_lg_profile(uintptr_t base, uint32_t user);
uint8_t *u3h_lg_rec(uintptr_t base, void *s, uint8_t *profile);
uint8_t *u3x_sym_table(void *s, uint32_t id);

// ---- this group
int u3x_strcasecmp(const char *a, const char *b);
int u3x_friend_in_session(uintptr_t base, const uint8_t *e);
uint8_t *u3x_friend_find(uintptr_t base, const void *id);
void u3x_friend_add(uintptr_t base, const uint8_t *id, const uint8_t *presence);
void u3x_friend_refresh_one(uintptr_t base, uint8_t *e);
void u3x_friend_refresh(uintptr_t base);
void u3x_friend_list_thread(uintptr_t base);
void u3x_friend_init(uintptr_t base);
void u3x_presence_clear(uintptr_t base, void *s);
void u3x_friend_shutdown(uintptr_t base, void *s);
void u3x_presence_tick(uintptr_t base, void *s);
int32_t u3x_match_time_left(uintptr_t base, void *s);
int u3x_match_end_time(uintptr_t base, void *s, int64_t *out);
void u3x_friend_click(uintptr_t base, const int32_t *ev);
void u3x_met_click(uintptr_t base, const int32_t *ev, uint8_t *target);
void u3x_wait_popup(uintptr_t base, uint32_t text_id, uintptr_t callback);
}

namespace g18 {

// image offsets of the game objects
constexpr uintptr_t FRIENDS = 0x17caeb0;        // the friend object
constexpr uintptr_t NET = 0x17d5c58;            // the net state
constexpr uintptr_t SESSION = 0x17dc298;        // the party session
constexpr uintptr_t MENU = 0x17bd080;
constexpr uintptr_t SELECTED_ID = 0x17c3871;

// game functions
constexpr uintptr_t FN_SHOW_PAGE = 0x651940;

// sizes
constexpr uint32_t ID_SIZE = 0x24;
constexpr uint32_t ENTRY_SIZE = 0x240;
constexpr uint32_t MET_SIZE = 0x28;
constexpr uint32_t DETAILS_SIZE = 0x190;
constexpr uint32_t DATA_SIZE = 0x60;

// ids
constexpr uint32_t TEXT_TITLE = 0xfd2de693u;
constexpr uint32_t PAGE_POPUP = 0x471007a1u;
constexpr uint32_t PAGE_DEFAULT_ACTIONS = 0x99ab57c2u;

template <typename T> [[gnu::always_inline]] inline T &friends(uintptr_t base, uintptr_t offset) {
    return at<T>(base + FRIENDS + offset);
}
[[gnu::always_inline]] inline uint32_t &friend_count(uintptr_t base) { return friends<uint32_t>(base, 0); }
[[gnu::always_inline]] inline uint8_t *&friend_entries(uintptr_t base) { return friends<uint8_t *>(base, 8); }
[[gnu::always_inline]] inline bool busy(uintptr_t base) { return friends<uint64_t>(base, 0xc8) != 0; }
[[gnu::always_inline]] inline uint8_t *published(uintptr_t base) { return &friends<uint8_t>(base, 0x60); }
[[gnu::always_inline]] inline bool on_lan(uintptr_t base) { return at<uint8_t>(base + NET + 8) != 0; }
[[gnu::always_inline]] inline bool friends_off() { return (ext_ea()[1] & 0x20) != 0; }

U3X_FN static void zero(uint8_t *to, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) to[i] = 0;
}

U3X_FN static void copy(uint8_t *to, const uint8_t *from, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) to[i] = from[i];
}

// a presence details block that holds nothing but the game's title; false (block all zero) when there is no text
U3X_FN static bool title_details(uintptr_t base, void *s, uint8_t *details) {
    zero(details, DETAILS_SIZE);
    const char *title = u3h_text(base, s, TEXT_TITLE);
    if (!title) return false;
    for (uint32_t i = 0; i < 0x7f && title[i]; i++) details[i] = static_cast<uint8_t>(title[i]);
    return true;
}

}  // namespace g18

extern "C" {

// -1, 0 or 1; the letters A..Z count as a..z
U3X_FN int u3x_strcasecmp(const char *a, const char *b) {
    for (;; a++, b++) {
        uint8_t x = static_cast<uint8_t>(*a), y = static_cast<uint8_t>(*b);
        if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
        if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
}

// 1 when the friend is a member of the own party session
U3X_FN int u3x_friend_in_session(uintptr_t base, const uint8_t *e) {
    for (uint32_t i = 0; i < 10; i++) {
        const uint8_t *member = &at<uint8_t>(base + g18::SESSION + 0x680 + i * 0x120);
        if (member[0x25] && u3h_fr_strcmp(base, member, e + 1) == 0) return 1;
    }
    return 0;
}

// the entry of the friend with this id, or null
U3X_FN uint8_t *u3x_friend_find(uintptr_t base, const void *id) {
    if (g18::busy(base)) return nullptr;
    const uint32_t n = g18::friend_count(base);
    for (uint32_t i = 0; i < n; i++) {
        uint8_t *e = g18::friend_entries(base) + static_cast<uintptr_t>(i) * g18::ENTRY_SIZE;
        if (u3h_fr_strcmp(base, e + 1, id) == 0) return e;
    }
    return nullptr;
}

// a known friend is flagged for a refresh; a new one is appended while there is room
U3X_FN void u3x_friend_add(uintptr_t base, const uint8_t *id, const uint8_t *presence) {
    const uint32_t n = g18::friend_count(base);
    for (uint32_t i = 0; i < n; i++) {
        uint8_t *e = g18::friend_entries(base) + static_cast<uintptr_t>(i) * g18::ENTRY_SIZE;
        if (u3h_fr_strcmp(base, id, e + 1) == 0) {
            e[0] = 1;
            return;
        }
    }
    if (n >= g18::friends<uint32_t>(base, 4)) return;
    g18::friend_count(base) = n + 1;
    uint8_t *e = g18::friend_entries(base) + static_cast<uintptr_t>(n) * g18::ENTRY_SIZE;
    g18::copy(e + 1, id, g18::ID_SIZE);
    if (presence) g18::copy(e + 0x28, presence, g18::DETAILS_SIZE);
    e[0] = presence ? 0 : 1;                               // without presence: read it at the next refresh
    ext_ea()[65]++;
}

// reads the presence of one friend again
U3X_FN void u3x_friend_refresh_one(uintptr_t base, uint8_t *e) {
    g18::zero(e + 0x28, g18::DETAILS_SIZE);
    if (u3h_presence(base, e + 1, e + 0x28) < 0) ext_ea()[66]++;
    e[0] = 0;
}

// re-reads every flagged friend, then sorts the list
U3X_FN void u3x_friend_refresh(uintptr_t base) {
    if (g18::busy(base)) return;
    const uint32_t n = g18::friend_count(base);
    uint8_t *entries = g18::friend_entries(base);
    for (uint32_t i = 0; i < n; i++) {
        uint8_t *e = entries + static_cast<uintptr_t>(i) * g18::ENTRY_SIZE;
        if (e[0]) u3x_friend_refresh_one(base, e);
    }
    u3h_fr_sort(entries, n);
    ext_ea()[67]++;
}

// net start: hooks the C part's storage into the friend object and asks for the fetch
U3X_FN void u3x_friend_init(uintptr_t base) {
    if (g18::friends_off()) return;
    uint8_t *entries = u3h_friend_storage(0);
    uint8_t *met = u3h_friend_storage(1);
    uint8_t *new_players = u3h_friend_storage(2);
    uint8_t *block0 = u3h_friend_storage(3);
    uint8_t *block1 = u3h_friend_storage(4);

    g18::friends<uint32_t>(base, 0x00) = 0;                // friends
    g18::friends<uint32_t>(base, 0x04) = 100;
    g18::friends<uint8_t *>(base, 0x08) = entries;
    g18::friends<uint32_t>(base, 0x10) = 0;                // players met
    g18::friends<uint32_t>(base, 0x14) = 50;
    g18::friends<uint8_t *>(base, 0x18) = met;
    g18::friends<uint8_t>(base, 0x20) = 1;                 // history changed
    g18::friends<uint8_t *>(base, 0x48) = block0;
    g18::friends<uint8_t *>(base, 0x50) = block1;
    g18::friends<uint32_t>(base, 0x58) = 0;
    g18::friends<uint32_t>(base, 0x5c) = 0;
    g18::zero(g18::published(base), g18::DATA_SIZE);
    g18::friends<uint32_t>(base, 0xc0) = 0;
    g18::friends<uint64_t>(base, 0xc8) = 1;                // the fetch runs at the next tick
    g18::friends<uint64_t>(base, 0xe0) = 0;
    g18::friends<uint32_t>(base, 0xe8) = 0x10;             // new players
    g18::friends<uint32_t>(base, 0xec) = 0;
    g18::friends<uint8_t *>(base, 0xf0) = new_players;
    g18::friends<uint64_t>(base, 0xf8) = 0;

    for (uint32_t i = 0; i < 100; i++) {
        uint8_t *e = entries + i * g18::ENTRY_SIZE;
        *reinterpret_cast<uint64_t *>(e + 0x1b8) = 0;
        e[0x1c0] = 0;
    }
    for (uint32_t i = 0; i < 50; i++) *reinterpret_cast<uint32_t *>(met + i * g18::MET_SIZE + 0x24) = 0;
    *reinterpret_cast<uint32_t *>(block0 + 0x1b0) = 0;
    *reinterpret_cast<uint32_t *>(block1 + 0x1b0) = 0;
    ext_ea()[64]++;
}

// forgets the published presence data and publishes the title alone
U3X_FN void u3x_presence_clear(uintptr_t base, void *s) {
    g18::zero(g18::published(base), g18::DATA_SIZE);
    alignas(8) uint8_t details[g18::DETAILS_SIZE];
    if (g18::title_details(base, s, details)) u3h_presence_set(base, details, 3);
}

// net shutdown: gives the lists back
U3X_FN void u3x_friend_shutdown(uintptr_t base, void *s) {
    if (g18::friends_off() || !g18::friend_entries(base)) return;
    if (g18::busy(base)) u3x_friend_list_thread(base);     // a pending fetch runs first
    u3x_presence_clear(base, s);
    g18::friends<uint64_t>(base, 0x08) = 0;
    g18::friends<uint32_t>(base, 0x04) = 0;
    g18::friends<uint32_t>(base, 0x00) = 0;
    g18::friends<uint64_t>(base, 0x18) = 0;
    g18::friends<uint32_t>(base, 0x14) = 0;
    g18::friends<uint32_t>(base, 0x10) = 0;
    g18::friends<uint64_t>(base, 0x48) = 0;
    g18::friends<uint64_t>(base, 0x50) = 0;
    g18::zero(&g18::friends<uint8_t>(base, 0x21), g18::ID_SIZE);
    g18::friends<uint32_t>(base, 0x5c) = 0;
    ext_ea()[69]++;
}

// a players-met row was clicked: remembers the player and shows the actions for it
U3X_FN void u3x_met_click(uintptr_t base, const int32_t *ev, uint8_t *target) {
    using namespace g18;
    const int32_t row = ev[1];
    const uint8_t *met = friends<const uint8_t *>(base, 0x18);
    if (busy(base) || row < 0 || static_cast<uint32_t>(row) >= friends<uint32_t>(base, 0x10) || !met) return;
    const uint8_t *id = met + static_cast<uintptr_t>(row) * MET_SIZE;
    copy(target, id, ID_SIZE);
    copy(&at<uint8_t>(base + SELECTED_ID), id, ID_SIZE);
    ext_ea()[79]++;

    QuickActions q;
    q.argument = 0;
    q.page = PAGE_DEFAULT_ACTIONS;
    q.count = 0;
    u3x_quick_action_add(&q, 0x910fb4f9u, 0x20d51153u);                              // Add Friend
    u3x_quick_action_add(&q, 0x4040b706u, 0xe1810202u);                              // View Profile
    u3x_quick_action_add(&q, 0x2962edc6u, 0x089143eau);                              // Statistics
    if (!on_lan(base)) u3x_quick_action_add(&q, 0xc5790997u, 0x0ecbd5bdu);           // Report Player
    u3h_fr_qa_push(base, &q);
}

// shows the wait popup with this text; the popup page's events go to the callback
U3X_FN void u3x_wait_popup(uintptr_t base, uint32_t text_id, uintptr_t callback) {
    using namespace g18;
    const uintptr_t menu = base + MENU;
    at<uint32_t>(at<uintptr_t>(menu + 0x1498) + 8) = text_id;

    // the page's handler: the last one registered for it, else a new one at the end (the table holds 0x37)
    const int32_t n = at<int32_t>(menu + 0x2160);
    int64_t slot = n;
    bool found = false;
    for (int32_t i = 0; i < n; i++) {
        if (at<uint32_t>(menu + 0x2168 + static_cast<uintptr_t>(i) * 0x18) == PAGE_POPUP) {
            slot = i;
            found = true;
        }
    }
    if (!found) {
        if (n > 0x36) return;
        at<int32_t>(menu + 0x2160) = n + 1;
    }
    const uintptr_t handler = menu + 0x2168 + static_cast<uintptr_t>(slot * 0x18);
    at<uint32_t>(handler) = PAGE_POPUP;
    at<uintptr_t>(handler + 8) = callback;
    at<uint32_t>(handler + 0x10) = 0;
    at<uint32_t>(handler + 0x14) = 0;

    game_call<int>(base + FN_SHOW_PAGE, menu, PAGE_POPUP, 0, 0);
}

}  // extern "C"
