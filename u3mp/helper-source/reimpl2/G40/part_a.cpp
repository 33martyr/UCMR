// G40 part A: the respawn helpers (spec G40_respawn.md), written from the description.

// ---- functions of the C part and of other groups
extern "C" int u3h_mp_code_is(uintptr_t base, uint32_t off, const char *hex12);
extern "C" uint8_t *u3x_sym_table(void *s, uint32_t id);

// ---- this part
extern "C" int64_t u3x_f_ticks(uint32_t f, int64_t half);
extern "C" void *u3x_dc_type_object(uintptr_t base, uint32_t key);
extern "C" int u3x_default_spawner_exists(uintptr_t base, void *s);
extern "C" int u3x_spawn_locator(uintptr_t base, void *s, uint8_t *p, void *loc, uint32_t spawner, uint32_t index);
extern "C" void u3x_spawn_fade(uintptr_t base, void *s, uint8_t *p, int on);
extern "C" void u3x_spawn_region_request(uintptr_t base, void *s, uint8_t *p, uint32_t spawner);
extern "C" int u3x_spawn_levels_ready(uintptr_t base, void *s, uint32_t spawner);
extern "C" uint8_t *u3x_netgame_cur(uintptr_t base, void *s);

namespace g40a {

// image offsets
constexpr uintptr_t MANAGER = 0x17cb060;
constexpr uintptr_t STREAMER = 0x1afcf10;
constexpr uintptr_t NET_PROCESS = 0x1b3ee38;
constexpr uintptr_t TYPE_TABLE = 0x1b3ee70;
constexpr uintptr_t ARG_FLOAT = 0x17006d0;
constexpr uintptr_t ARG_INTEGER = 0x1700670;
constexpr uint32_t FN_SEND_EVENT = 0x1197380;

// the helper's own guard value: the first 12 bytes of the game function called directly
U3X_RO const char code_send_event[] = {'5','5','4','8','8','9','e','5','4','1','5','7','4','1','5','6','4','1','5','5','4','1','5','4',0};

using cptr = const uint8_t *;

[[gnu::always_inline]] inline cptr ptr_at(const void *p, uintptr_t off) { return rd<cptr>(p, off); }

// native k of the state object
template <typename R, typename... A> [[gnu::always_inline]] inline R native(void *s, int k, A... args) {
    return game_call<R>(rd<uintptr_t>(s, 768 + 8 * static_cast<uintptr_t>(k)), args...);
}

[[gnu::always_inline]] inline uint32_t *words(void *s, uintptr_t off) {
    return reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(s) + off);
}
[[gnu::always_inline]] inline uint32_t *rs2(void *s) { return words(s, 0x3d78); }

// the object of a 16-byte handle, or null
[[gnu::always_inline]] inline void *handle_object(cptr handle) {
    const cptr slot = ptr_at(handle, 0);
    const uint32_t id = rd<uint32_t>(handle, 8);
    if (!slot || !id) return nullptr;
    const cptr obj = ptr_at(slot, 0);
    if (!obj || rd<uint32_t>(obj, 0x7c) != id) return nullptr;
    return const_cast<uint8_t *>(obj);
}

}  // namespace g40a

// a delay in seconds (float pattern) to ticks, minus half * 150; integer arithmetic only
extern "C" U3X_FN int64_t u3x_f_ticks(uint32_t f, int64_t half) {
    const int64_t t = half * 150;
    const uint32_t exponent = (f >> 23) & 0xff;
    const uint32_t mantissa = f & 0x7fffff;
    if (!exponent && !mantissa) return -t;   // +0.0 and -0.0

    // the magnitude in 1/65536 tick
    const int64_t a = static_cast<int64_t>(mantissa + 0x800000u) * 300;
    const int k = static_cast<int>(exponent) - 134;
    int64_t q;
    if (k > 30) q = int64_t{1} << 46;
    else if (k >= 0) q = a << k;
    else if (k > -33) q = a >> -k;
    else q = 0;

    const int64_t v = ((f >> 31) ? -q : q) - t * 65536;
    return v / 65536;   // cut toward zero
}

// the game's type object of an id
extern "C" U3X_FN void *u3x_dc_type_object(uintptr_t base, uint32_t key) {
    using namespace g40a;
    const cptr table = reinterpret_cast<cptr>(base + TYPE_TABLE);
    const cptr buckets = ptr_at(table, 0);
    const int32_t n = rd<int32_t>(table, 0x3c);
    if (!ptr_ok(buckets) || n <= 0) return nullptr;   // every pointer followed passes ptr_ok, else null

    uint32_t h = 0x811c9dc5u;   // FNV-1a over the key's bytes, low byte first
    for (int i = 0; i < 4; i++) h = (h ^ ((key >> (8 * i)) & 0xff)) * 0x01000193u;

    for (cptr node = ptr_at(buckets, 8 * static_cast<uintptr_t>(h % static_cast<uint32_t>(n))); ptr_ok(node); node = ptr_at(node, 0)) {
        if (rd<uint32_t>(node, 0x10) != key) continue;
        if (node == ptr_at(buckets, 8 * static_cast<uintptr_t>(n))) return nullptr;   // the table's end node
        return rd<void *>(node, 0x18);
    }
    return nullptr;
}

// the locator of a spawn point; refused when neither the spawner nor a default one exists
extern "C" U3X_FN int u3x_spawn_locator(uintptr_t base, void *s, uint8_t *p, void *loc, uint32_t spawner, uint32_t index) {
    using namespace g40a;
    if (!rd<uint8_t>(p, 0x3b8)) {
        void *const streamer = reinterpret_cast<void *>(base + STREAMER);
        if (!native<void *>(s, 58, streamer, spawner) && !u3x_default_spawner_exists(base, s)) {
            rs2(s)[7] += 1;
            return 0;
        }
    }
    return native<uint8_t>(s, 54, p, loc, spawner, index) ? 1 : 0;
}

// send the fade level of the player's screen to the net game process
extern "C" U3X_FN void u3x_spawn_fade(uintptr_t base, void *s, uint8_t *p, int on) {
    using namespace g40a;
    if (rs2(s)[0] & 2) return;
    if (!u3h_mp_code_is(base, FN_SEND_EVENT, code_send_event)) return;

    const uint32_t level = (on || at<int32_t>(base + MANAGER + 0x320) > 0) ? F_ONE : 0;
    void *const process = handle_object(reinterpret_cast<cptr>(base + NET_PROCESS));
    const int32_t screen = rd<int32_t>(p, 0x1e8);

    uint64_t arg[4][3];   // four argument records, consecutive
    alignas(16) uint64_t result[8];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 3; j++) arg[i][j] = 0;
    for (int i = 0; i < 8; i++) result[i] = 0;
    arg[0][0] = level;
    arg[0][2] = base + ARG_FLOAT;
    arg[1][0] = static_cast<uint64_t>(static_cast<int64_t>(screen));
    arg[1][2] = base + ARG_INTEGER;

    game_call<void>(base + FN_SEND_EVENT, static_cast<void *>(result), static_cast<void *>(nullptr), uint32_t{0xa1a13050u}, process,
                    static_cast<void *>(arg[0]), static_cast<void *>(arg[1]), static_cast<void *>(arg[2]), static_cast<void *>(arg[3]));

    rs2(s)[3] += 1;
    rs2(s)[4] = (static_cast<uint32_t>(screen) << 31) | (level >> 1);
}

// the record of the net game the match uses
extern "C" U3X_FN uint8_t *u3x_netgame_cur(uintptr_t base, void *s) {
    using namespace g40a;
    uint8_t *const table = u3x_sym_table(s, 0x3b9a067du);
    const int32_t i = at<int16_t>(base + MANAGER + 0x661c);
    if (!table || i < 0 || i >= rd<int32_t>(table, 0)) return nullptr;
    uint8_t *const records = rd<uint8_t *>(table, 8);
    if (!records) return nullptr;
    return records + 0xd0 * static_cast<uintptr_t>(i);
}
