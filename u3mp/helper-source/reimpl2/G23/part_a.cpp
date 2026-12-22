// G23 part A: the boosters list source of PAGE_BOOSTERS and the three booster list accessors.
// Written from spec/G23_boosters.md; it follows CONVENTIONS.h in the same file.

extern "C" {
// this part
int u3x_boosters_source(uintptr_t base, int32_t *ev, void *s);
uint8_t *u3x_booster_list(uintptr_t base, void *s);
uint8_t *u3x_booster_def(uint8_t *list, int32_t index);
int u3x_booster_unlocked(void *s, uint32_t user, uint32_t id);
}

namespace g23a {
namespace {

// ---- image data
constexpr uintptr_t IMG_SLOT = 0x17d9990;
constexpr uintptr_t IMG_UNLOCKS = 0x17f3068;

// ---- state object
constexpr uintptr_t ST_BASE = 760, ST_NATIVES = 768, ST_LISTS = 0x3000;
constexpr uintptr_t LIST_SIZE = 0x210, LIST_COUNT = 0x208;

template <typename T> [[gnu::always_inline]] inline T &field(void *p, uintptr_t off) {
    return *reinterpret_cast<T *>(static_cast<uint8_t *>(p) + off);
}
template <typename T> [[gnu::always_inline]] inline T &image(uintptr_t base, uintptr_t off) {
    return *reinterpret_cast<T *>(base + off);
}
template <typename R, typename... A> [[gnu::always_inline]] inline R call(uintptr_t fn, A... args) {
    return reinterpret_cast<R (*)(A...)>(fn)(args...);
}
// "native k" of the state object: the address of a game function, or 0
[[gnu::always_inline]] inline uintptr_t native(const void *s, int k) {
    return rd<uintptr_t>(s, ST_NATIVES + 8 * static_cast<uintptr_t>(k));
}

}  // namespace
}  // namespace g23a

// The list of the booster slot being edited (a slot number above 3 counts as 0); its first byte names the slot.
extern "C" U3X_FN uint8_t *u3x_booster_list(uintptr_t base, void *s) {
    uint32_t slot = g23a::image<uint32_t>(base, g23a::IMG_SLOT);
    if (slot > 3) slot = 0;
    uint8_t *list = &g23a::field<uint8_t>(s, g23a::ST_LISTS + g23a::LIST_SIZE * slot);
    list[0] = static_cast<uint8_t>(slot);
    return list;
}

// The booster definition of a row, or null when the list has no such row.
extern "C" U3X_FN uint8_t *u3x_booster_def(uint8_t *list, int32_t index) {
    if (index < 0 || index >= rd<int32_t>(list, g23a::LIST_COUNT)) return nullptr;
    return rd<uint8_t *>(list, 8 + 8 * static_cast<uintptr_t>(index));
}

// 1 when the user has unlocked the item. The image base is the one a list source left in the state object.
extern "C" U3X_FN int u3x_booster_unlocked(void *s, uint32_t user, uint32_t id) {
    const uintptr_t n24 = g23a::native(s, 24), n25 = g23a::native(s, 25);
    if (!n24 || !n25) return 0;
    const uintptr_t unlocks = static_cast<uintptr_t>(rd<uint64_t>(s, g23a::ST_BASE)) + g23a::IMG_UNLOCKS;
    void *entry = g23a::call<void *>(n24, unlocks, static_cast<int32_t>(id), static_cast<int32_t>(0));
    return (g23a::call<uint32_t>(n25, unlocks, user, entry) & 0xff) ? 1 : 0;
}
