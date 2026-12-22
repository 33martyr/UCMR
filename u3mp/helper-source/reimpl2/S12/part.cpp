// npc-spawn: guest-side handler for the NPC spawn events (types 0x30 and 0x66), written from the behaviour spec
namespace npc_spawn {

// ---- game image offsets and values (spec section 5)
constexpr uintptr_t IDS            = 0x1b37610;   // process/id table
constexpr uintptr_t FIND_ID        = 0x11a30a0;
constexpr uintptr_t ID_OUT         = 0x11a38a0;
constexpr uintptr_t ID_IN          = 0x11a3660;
constexpr uintptr_t SPAWNERS       = 0x1afcf10;   // level manager
constexpr uintptr_t FIND_SPAWNER   = 0x10ec0c0;
constexpr uintptr_t TYPES          = 0x1b3efd8;   // type registry
constexpr uintptr_t INFO_MAKE      = 0x3bfdf0;
constexpr uintptr_t INFO_SECOND    = 0x3c24b0;
constexpr uintptr_t PLACE          = 0x10e6f30;
constexpr uintptr_t SPAWN          = 0x10e76b0;
constexpr uintptr_t MANAGER_       = 0x17cb060;   // match (net game) manager
constexpr uintptr_t ADD_NPC        = 0x734040;
constexpr uintptr_t NET_GAME_TABLE = 0x11f2bf0;
constexpr uintptr_t STRING_ID      = 0x1702720;   // holds a pointer to the name hash function
constexpr uint32_t  NET_GAMES      = 0x3b9a067d;  // symbol id of the net-game table
constexpr uint32_t  MODE_TAG       = 0x38b89420;  // name id of "faction"

constexpr uint32_t  NAME_PIRATE    = 0xb02fb173;
constexpr uint32_t  NAME_VILLAIN   = 0x586d4a09;
constexpr uint32_t  NAME_PLAIN     = 0xcc38c549;
constexpr uint32_t  MODE_PIRATE    = 0xf;
constexpr uint32_t  MODE_VILLAIN   = 0xe;
constexpr uint32_t  MODE_PLAIN     = 0xd;

// net-game types whose spawns get no mode: 4, 8, 9, 11, 13, 16, 17, 18 (one bit per type)
constexpr uint32_t  SKIP_TYPES = (1u << 4) | (1u << 8) | (1u << 9) | (1u << 11) | (1u << 13) | (1u << 16) |
                                 (1u << 17) | (1u << 18);

struct State {
    uint32_t runs, spawned, there, no_spawner, failed, not_added, frame, lines, last;
};
U3X_BSS State st;

U3X_RO const char t_line[]  = "U3MP npc spawn: events ";
U3X_RO const char t_sp[]    = ", spawned ";
U3X_RO const char t_there[] = ", already there ";
U3X_RO const char t_nosp[]  = ", no spawner ";
U3X_RO const char t_fail[]  = ", spawn failed ";
U3X_RO const char t_nadd[]  = ", not added ";

// Clears n 8-byte words. The empty asm keeps the compiler from turning the loop into a memset call (no library here).
[[gnu::always_inline]] inline void clear_words(uint64_t *p, int n) {
    for (int i = 0; i < n; ++i) {
        p[i] = 0;
        __asm__ volatile("" : : "r"(p) : "memory");
    }
}

template <typename T> [[gnu::always_inline]] inline void put(void *p, uintptr_t off, T v) {
    *reinterpret_cast<T *>(static_cast<uint8_t *>(p) + off) = v;
}

// First type record with key `type` in the registry, or null (registry not ready / no such record).
[[gnu::always_inline]] inline const uint8_t *find_type(uintptr_t base, uint32_t type) {
    const uint8_t *reg = reinterpret_cast<const uint8_t *>(base + TYPES);
    if (rd<uint8_t>(reg, 0) == 0) return nullptr;
    const uint8_t *head = reg + 8 + static_cast<uintptr_t>(type % 257u) * 16;
    for (const uint8_t *node = rd<const uint8_t *>(head, 0); node && node != head; node = rd<const uint8_t *>(node, 0))
        if (rd<uint32_t>(node, 0x10) == type) return node;
    return nullptr;
}

U3X_FN uint32_t tag_mode(uintptr_t base, const uint8_t *spawner) {
    const uint8_t *table = rd<const uint8_t *>(spawner, 0x68);
    if (!table) return MODE_PLAIN;
    const uint8_t *entries = rd<const uint8_t *>(table, 0);
    const int32_t count = rd<int32_t>(table, 8);
    const uint8_t *value = nullptr;
    bool found = false;
    // first entry with the key; a plain scan, so the result does not depend on how the keys are ordered
    for (int32_t i = 0; entries && i < count; ++i) {
        const uint8_t *e = entries + static_cast<uintptr_t>(i) * 16;
        if (rd<uint32_t>(e, 0) == MODE_TAG) { value = rd<const uint8_t *>(e, 8); found = true; break; }
    }
    if (!found || !value) return MODE_PLAIN;

    const uint16_t kind = rd<uint16_t>(value, 0);
    if (kind != 0xd && kind != 5) return MODE_PLAIN;
    const uint8_t *p = rd<const uint8_t *>(value, 8);
    if (!p) return MODE_PLAIN;                                   // like "no tag"
    uint32_t name;
    if (kind == 0xd) {
        name = rd<uint32_t>(p, 0);
    } else {
        const char *text = rd<const char *>(p, 0);
        if (!text) return MODE_PLAIN;                            // same safe choice for a null string
        using Hash = uint32_t (*)(uint64_t, const char *, uint32_t);
        name = at<Hash>(base + STRING_ID)(0, text, 1);
    }
    if (name == NAME_PIRATE) return MODE_PIRATE;
    if (name == NAME_VILLAIN) return MODE_VILLAIN;
    if (name == NAME_PLAIN) return MODE_PLAIN;
    return 0;
}

U3X_FN bool mode_skipped(uintptr_t base) {
    uint8_t *const *ref = game_call<uint8_t *const *>(base + NET_GAME_TABLE, NET_GAMES);
    if (!ref) return false;
    const uint8_t *table = *ref;
    if (!table) return false;
    const int32_t index = rd<int16_t>(reinterpret_cast<const void *>(base + MANAGER_), 0x661c);
    if (index < 0 || index >= rd<int32_t>(table, 0)) return false;
    const uint8_t *games = rd<const uint8_t *>(table, 8);
    if (!games) return false;
    const uint32_t type = rd<uint32_t>(games + static_cast<uintptr_t>(index) * 0xd0, 0xc);
    return type < 32 && ((SKIP_TYPES >> type) & 1u);
}

}  // namespace npc_spawn

extern "C" U3X_FN int u3x_npc_spawn_event(uintptr_t base, const uint64_t *r) {
    using namespace npc_spawn;
    const uint8_t *ev = reinterpret_cast<const uint8_t *>(r[1]);
    if (!ev) return 0;
    ++st.runs;

    const bool to_all = r[0] == 8;                              // type 0x30 (9 = type 0x66)
    const uint32_t net_id = rd<uint32_t>(ev, 0x14);
    const uint32_t main_id = rd<uint32_t>(ev, 0x18);
    const uint32_t second_id = rd<uint32_t>(ev, 0x1c);
    const uint32_t info_word = rd<uint32_t>(ev, 0x20);
    const uintptr_t ids = base + IDS;

    if (game_call<void *>(base + FIND_ID, ids, net_id)) {
        if (to_all) ++st.there;
        return 0;
    }
    uint8_t *spawner = game_call<uint8_t *>(base + FIND_SPAWNER, base + SPAWNERS, main_id);
    if (!spawner) {
        ++st.no_spawner;
        return 0;
    }

    // process info A, built like the game's spawn native does
    alignas(16) uint64_t a[0x78 / 8];
    clear_words(a, 0x78 / 8);
    const uint32_t type = rd<uint32_t>(spawner, 0x40);
    const uint8_t *rec = find_type(base, type);
    put<uint32_t>(a, 0, type);
    put<uint64_t>(a, 0x10, rd<uint64_t>(reinterpret_cast<const void *>(ids), 0x1c8));
    put<uint8_t *>(a, 0x18, spawner);
    put<uint8_t *>(a, 0x40, spawner);
    put<uint64_t>(a, 0x60, rec ? (rd<uint64_t>(rec, 0x60) + 0x7f) & ~uint64_t(0x7f) : 0);
    put<const uint8_t *>(a, 0x70, rec);

    // spawn info B
    alignas(16) uint64_t b[0xb0 / 8];
    clear_words(b, 0xb0 / 8);
    game_call<void>(base + INFO_MAKE, static_cast<void *>(b), static_cast<void *>(a));
    put<uint32_t>(b, 0, second_id);

    alignas(16) uint64_t place[0x20 / 8];
    void *where = nullptr;
    if (second_id) {
        uint8_t *second = game_call<uint8_t *>(base + FIND_SPAWNER, base + SPAWNERS, second_id);
        if (second) {
            game_call<void>(base + INFO_SECOND, static_cast<void *>(b), second);
            game_call<void>(base + PLACE, static_cast<void *>(place), second);
            where = place;
        }
    }
    put<uint32_t>(b, 0, second_id);                            // still the given id when SPAWN runs
    put<uint32_t>(b, 0x44, info_word);                         // wins over INFO_MAKE / INFO_SECOND

    uint8_t *npc = game_call<uint8_t *>(base + SPAWN, spawner, static_cast<void *>(b), where, uint64_t(0));
    if (!npc) {
        ++st.failed;
        return 0;
    }
    ++st.spawned;

    // the NPC takes the host's net id; an NPC in the id table moves to the new id
    if (rd<uint32_t>(npc, 0x98) != net_id) {
        if (rd<uint8_t>(npc, 0x40) & 0x40) {
            game_call<void>(base + ID_OUT, ids, npc);
            put<uint32_t>(npc, 0x98, net_id);
            game_call<void>(base + ID_IN, ids, npc);
        } else {
            put<uint32_t>(npc, 0x98, net_id);
        }
    }

    const uint32_t added = game_call<uint32_t>(base + ADD_NPC, base + MANAGER_, npc, rd<uint32_t>(npc, 0x7d8));
    if ((added & 0xff) == 0) ++st.not_added;

    if (to_all && !mode_skipped(base)) {
        const uint32_t mode = tag_mode(base, spawner);
        if (mode) {
            using SetMode = void (*)(uint8_t *, uint32_t);
            const uint8_t *vtable = rd<const uint8_t *>(npc, 0);
            rd<SetMode>(vtable, 0x230)(npc, mode);
        }
    }
    return 0;
}

extern "C" U3X_FN void u3x_npc_spawn_report(uintptr_t base, Log log) {
    using namespace npc_spawn;
    ++st.frame;
    if (st.frame % 1800u != 0) return;
    if (!log || st.lines >= 40 || st.runs == st.last) return;
    st.last = st.runs;
    ++st.lines;
    Line l;
    l.s(t_line).d(st.runs).s(t_sp).d(st.spawned).s(t_there).d(st.there).s(t_nosp).d(st.no_spawner)
     .s(t_fail).d(st.failed).s(t_nadd).d(st.not_added);
    log(base, l.z());
}
