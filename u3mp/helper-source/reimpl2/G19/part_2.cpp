// G19, part 2: list upkeep. Players met, the new players of a match and their history, the players-met fetch and
// the friend events. Written from the behaviour description spec/G19_friends_rows.md.

extern "C" {
// the C part and group G18 (declared, not implemented here)
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
uint8_t *u3h_fr_find(uintptr_t base, const uint8_t *name);
int u3h_fr_strcmp(uintptr_t base, const void *a, const void *b);
int32_t u3h_pm_add(uintptr_t base, const uint8_t *name, const char *title);
int32_t u3h_pm_count(uintptr_t base);
int32_t u3h_pm_get(uintptr_t base, uint32_t i, uint8_t *id);
int32_t u3h_fr_event(uintptr_t base, uint8_t *id);
int u3h_take_rebuild(void);
void u3x_friend_list_thread(uintptr_t base);
void u3x_friend_add(uintptr_t base, const uint8_t *id, const uint8_t *presence);

// this part
void u3x_history_thread(uintptr_t base, void *s);
void u3x_players_met_add(uintptr_t base, void *s, const uint8_t *names, uint32_t n, int flag);
void u3x_players_met_fetch(uintptr_t base, void *s);
void u3x_match_players(uintptr_t base, void *s);
void u3x_friend_events(uintptr_t base);

// the PC's stored players history (the "v7.254 recent" block): used when the platform has no players history
int32_t u3x_history_count(void *s);
int32_t u3x_history_entry(void *s, uint32_t i, uint8_t *id);
}

namespace g19p2 {

constexpr uint32_t ID_SIZE = 0x24;      // a player id
constexpr uint32_t MET_SIZE = 0x28;     // a players-met entry: the id, then a u32
// The byte offset of a players-met entry or of a new-player slot is a 32-bit product (index x size, wrapping at
// 2^32) that is added to the 64-bit list pointer.

// the friend object (image offsets of its fields)
constexpr uintptr_t NF = 0x17caeb0;
constexpr uintptr_t NF_MET_COUNT = NF + 0x10;     // u32 number of players met
constexpr uintptr_t NF_MET_ROOM = NF + 0x14;      // u32 capacity of the players-met list
constexpr uintptr_t NF_MET = NF + 0x18;           // pointer to the players-met entries
constexpr uintptr_t NF_CHANGED = NF + 0x20;       // u8 "history changed"
constexpr uintptr_t NF_LIST_BUSY = NF + 0xc8;     // u64 the list fetch still has to run
constexpr uintptr_t NF_UPLOAD_BUSY = NF + 0xe0;   // u64 the history upload runs
constexpr uintptr_t NF_NEW_ROOM = NF + 0xe8;      // u32 capacity of the new-players list
constexpr uintptr_t NF_NEW_COUNT = NF + 0xec;     // u32 number of new players
constexpr uintptr_t NF_NEW = NF + 0xf0;           // pointer to the new players' ids

U3X_FN void copy_id(uint8_t *to, const uint8_t *from) {
    for (uint32_t i = 0; i < ID_SIZE; i++) to[i] = from[i];
}

U3X_FN bool list_busy(uintptr_t base) { return at<uint64_t>(base + NF_LIST_BUSY) != 0; }

// is this id a friend (nobody is while the friend list is busy: the list is not asked then)
U3X_FN bool is_friend(uintptr_t base, const uint8_t *id) {
    return !list_busy(base) && u3h_fr_find(base, id) != nullptr;
}

// is this id in the players-met list
U3X_FN bool met_before(uintptr_t base, const uint8_t *id) {
    const uint32_t number = at<uint32_t>(base + NF_MET_COUNT);
    for (uint32_t i = 0; i < number; i++) {
        const uint8_t *entry = at<uint8_t *>(base + NF_MET) + i * MET_SIZE;
        if (u3h_fr_strcmp(base, entry, id) == 0) return true;
    }
    return false;
}

// the tests every id has to pass before it is listed, in the order that is to keep: not empty, not a friend, room
// in the list it goes to, not met before
U3X_FN bool is_new(uintptr_t base, const uint8_t *id, uintptr_t number_field, uintptr_t room_field) {
    if (id[0] == 0) return false;
    if (is_friend(base, id)) return false;
    if (at<uint32_t>(base + number_field) >= at<uint32_t>(base + room_field)) return false;
    return !met_before(base, id);
}

// ids go into the players-met list
U3X_FN void add_met(uintptr_t base, const uint8_t *names, uint32_t n) {
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *id = names + uintptr_t(i) * ID_SIZE;
        if (!is_new(base, id, NF_MET_COUNT, NF_MET_ROOM)) continue;
        uint32_t &number = at<uint32_t>(base + NF_MET_COUNT);
        uint8_t *entry = at<uint8_t *>(base + NF_MET) + number * MET_SIZE;
        copy_id(entry, id);
        *reinterpret_cast<uint32_t *>(entry + ID_SIZE) = 0;
        number++;
    }
}

// ids are the new players of a match: they are listed and sent to the history
U3X_FN void add_new(uintptr_t base, void *s, const uint8_t *names, uint32_t n) {
    if (at<uint64_t>(base + NF_UPLOAD_BUSY) != 0) return;
    uint32_t &number = at<uint32_t>(base + NF_NEW_COUNT);
    number = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *id = names + uintptr_t(i) * ID_SIZE;
        if (!is_new(base, id, NF_NEW_COUNT, NF_NEW_ROOM)) continue;
        copy_id(at<uint8_t *>(base + NF_NEW) + number * ID_SIZE, id);
        number++;
        at<uint8_t>(base + NF_CHANGED) = 1;
    }
    if (number == 0) return;
    at<uint64_t>(base + NF_UPLOAD_BUSY) = 1;
    u3x_history_thread(base, s);
}

}  // namespace g19p2

extern "C" {

// n ids go into the players-met list (flag 0) or are the new players of a match (any other flag)
U3X_FN void u3x_players_met_add(uintptr_t base, void *s, const uint8_t *names, uint32_t n, int flag) {
    using namespace g19p2;
    if (n == 0) return;
    if (flag == 0)
        add_met(base, names, n);
    else
        add_new(base, s, names, n);
}

}  // extern "C"
