// G25, part A: the co-op weapon list (source 0xa6), the co-op weapon mods list (source 0xa7) and their accessors.
// Written from the behaviour description spec\G25_coop_lists.md.

extern "C" {
// other groups and the C part (u3h_ext comes with the shared tools)
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
uint8_t *u3x_sym_table(void *s, uint32_t id);
int u3x_unlock_status(uintptr_t base, void *s, uint32_t user, uint32_t id, uint32_t mod);
int u3x_mod_id(const uint8_t *mods, uint32_t count, int32_t row, uint32_t *id);
int u3x_click_sound(int unlock_status);
void u3h_k49_snd(uintptr_t base, int n);

// this part
int u3x_coop_weapon_source(uintptr_t base, int32_t *ev, void *s);
int u3x_coop_mods(uintptr_t base, int32_t *ev, void *s);
uint8_t *u3x_coop_weapon(void *s, uint32_t i);
int32_t u3x_coop_weapon_count(void *s);
uint8_t *u3x_weapon_def(void *s, uint32_t id);
uint32_t u3x_mod_icon(void *s, uint32_t bit);
void u3x_money_text(uintptr_t base, void *s, int32_t *ev);
void u3x_k49_coopmod(uintptr_t base, void *s, uint32_t user, uint32_t weapon, uint8_t *mods, uint32_t n, int32_t row);
}

namespace g25a {
namespace {

// script symbols
constexpr uint32_t SYM_COOP_WEAPONS = 0x556e3fb5u;   // the co-op weapon table
constexpr uint32_t SYM_WEAPON_DEFS = 0x61d589d9u;    // the weapon definitions (hash table)
constexpr uint32_t SYM_MOD_ICONS = 0x36a4c63bu;      // the icon of each mod bit

// image offsets
constexpr uintptr_t IMG_MENU_USER_FLAG = 0x17bde75;   // u8: non-zero = menu user 1
constexpr uintptr_t IMG_MENU_USER = 0x17bf714;        // u32: the menu user otherwise
constexpr uintptr_t IMG_PROFILES = 0x17dd610;         // pointer: profile objects, 0x7b00 bytes each

// profile object fields
constexpr uintptr_t PROFILE_CASH = 0x74c;

// state object fields
constexpr uintptr_t STATE_NATIVES = 768;
constexpr uintptr_t STATE_TEXT = 0x2c80;              // 251 characters

constexpr uint32_t TEXT_CASH_LABEL = 0xba6d58f7u;
constexpr int TEXT_LIMIT = 250;

U3X_RO const char cash_colour[] = "|@Cff00ff00|";

[[gnu::always_inline]] inline uint8_t *bytes(void *p) { return static_cast<uint8_t *>(p); }

// native k of the state object, as a function pointer of type F (may be null)
template <typename F> [[gnu::always_inline]] inline F native(void *s, int k) {
    return rd<F>(s, STATE_NATIVES + 8 * static_cast<uintptr_t>(k));
}

[[gnu::always_inline]] inline uint32_t menu_user(uintptr_t base) {
    return at<uint8_t>(base + IMG_MENU_USER_FLAG) ? 1u : at<uint32_t>(base + IMG_MENU_USER);
}

// the profile object of the menu user, or null
[[gnu::always_inline]] inline uint8_t *menu_profile(uintptr_t base) {
    uint8_t *profiles = at<uint8_t *>(base + IMG_PROFILES);
    const uint32_t user = menu_user(base);
    return (profiles && user < 4) ? profiles + 0x7b00u * user : nullptr;
}

[[gnu::always_inline]] inline void set_text(int32_t *ev, const char *text) {
    *reinterpret_cast<const char **>(reinterpret_cast<uint8_t *>(ev) + 0x40) = text;
}

// writes pieces one after the other into the state's text buffer, at most 250 characters
struct Composer {
    char *out;
    int n = 0;
    [[gnu::always_inline]] void put(char c) { if (n < TEXT_LIMIT) out[n++] = c; }
    [[gnu::always_inline]] void text(const char *t) { while (*t && n < TEXT_LIMIT) out[n++] = *t++; }
    // decimal, with a comma between groups of three digits counted from the right
    [[gnu::always_inline]] void grouped(uint32_t v) {
        char digit[10];
        int k = 0;
        do { digit[k++] = static_cast<char>('0' + v % 10); v /= 10; } while (v);
        while (k) {
            put(digit[--k]);
            if (k && k % 3 == 0) put(',');
        }
    }
    [[gnu::always_inline]] void end() { out[n] = 0; }
};

}  // namespace
}  // namespace g25a

// The co-op weapon of table index i, or null.
extern "C" U3X_FN uint8_t *u3x_coop_weapon(void *s, uint32_t i) {
    const uint8_t *table = u3x_sym_table(s, g25a::SYM_COOP_WEAPONS);
    if (!table || i >= rd<uint32_t>(table, 0)) return nullptr;
    return rd<uint8_t *>(table, 8) + 0x18 * static_cast<uintptr_t>(i);
}

// The number of co-op weapons (0 without the table).
extern "C" U3X_FN int32_t u3x_coop_weapon_count(void *s) {
    const uint8_t *table = u3x_sym_table(s, g25a::SYM_COOP_WEAPONS);
    return table ? rd<int32_t>(table, 0) : 0;
}

// The definition of weapon `id` from the game's hash table (open addressing, home slot id mod N), or null.
extern "C" U3X_FN uint8_t *u3x_weapon_def(void *s, uint32_t id) {
    const auto symbol_data = g25a::native<uint8_t *(*)(uint32_t)>(s, 13);
    if (!symbol_data) return nullptr;
    const uint8_t *table = symbol_data(g25a::SYM_WEAPON_DEFS);
    if (!table) return nullptr;
    const uint32_t slots = rd<uint32_t>(table, 0);
    if (!slots) return nullptr;
    const uint32_t *keys = rd<const uint32_t *>(table, 8);
    uint8_t *const *defs = rd<uint8_t *const *>(table, 0x10);
    uint32_t slot = id % slots;
    for (uint32_t probed = 0; probed < slots; ++probed) {
        const uint32_t key = keys[slot];
        if (key == id) return defs[slot];   // tested first: id 0 "finds" the first empty slot
        if (key == 0) return nullptr;
        if (++slot == slots) slot = 0;
    }
    return nullptr;
}

// The UI icon of a mod bit: the icon at position k for bit 1 << k, 0 for anything else.
extern "C" U3X_FN uint32_t u3x_mod_icon(void *s, uint32_t bit) {
    const uint8_t *table = u3x_sym_table(s, g25a::SYM_MOD_ICONS);
    if (!table) return 0;
    const uint32_t count = rd<uint32_t>(table, 0);
    for (uint32_t k = 0; k < 32 && k < count; ++k)
        if (bit == (1u << k)) return rd<uint32_t>(rd<const uint8_t *>(table, 8), 4 * static_cast<uintptr_t>(k));
    return 0;
}

// Text answer = cash label, colour, the menu user's cash with thousands separators.
extern "C" U3X_FN void u3x_money_text(uintptr_t base, void *s, int32_t *ev) {
    const uint8_t *profile = g25a::menu_profile(base);
    const uint32_t cash = profile ? rd<uint32_t>(profile, g25a::PROFILE_CASH) : 0u;
    g25a::Composer c{reinterpret_cast<char *>(g25a::bytes(s) + g25a::STATE_TEXT)};
    c.text(u3h_text(base, s, g25a::TEXT_CASH_LABEL));
    c.text(g25a::cash_colour);
    c.grouped(cash);
    c.end();
    g25a::set_text(ev, c.out);
}

// The pick sound of a mod row: "picked" for an owned or buyable mod, "refused" otherwise; silent without the row.
extern "C" U3X_FN void u3x_k49_coopmod(uintptr_t base, void *s, uint32_t user, uint32_t weapon, uint8_t *mods, uint32_t n,
                                       int32_t row) {
    uint32_t bit = 0;
    if (!u3x_mod_id(mods, n, row, &bit)) return;
    u3h_k49_snd(base, u3x_click_sound(u3x_unlock_status(base, s, user, weapon, bit)));
}
