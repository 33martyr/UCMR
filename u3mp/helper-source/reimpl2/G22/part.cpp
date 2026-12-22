// ---- G22: legacy rank and XP (levels, thresholds, profile box, Records legacy picture, challenge counters, rank
// badges). Written from spec/G22_rank_xp.md.

extern "C" {
// C part
uint8_t *u3h_lg_profile(uintptr_t base, uint32_t user);
uint8_t *u3h_l01_state(int which);
int32_t u3h_icon_index(uintptr_t base, uint32_t id);
const char *u3h_text(uintptr_t base, void *s, uint32_t id);
void u3h_set_text(int32_t *ev, const char *t);
int u3h_gate_closed(uintptr_t base, int32_t *ev);
// existing C++ functions and other groups
uint8_t *u3x_sym_table(void *s, uint32_t id);
int32_t u3x_xp_scale(int32_t xp, int32_t legacy);
int32_t u3x_level_threshold(const int32_t *table, int32_t count, int32_t level, int32_t legacy);
int32_t u3x_level_for_xp(const int32_t *table, int32_t count, int32_t xp, int32_t legacy);
int32_t u3x_xp_percent(int32_t low, int32_t high, int32_t xp);
uint32_t u3x_rank_word(int32_t level, uint32_t legacy, uint32_t badge_bits);
void u3x_legacy_back_name(char *out, char *end, int32_t legacy);
void u3x_image_answer(int32_t *ev, void *texture);
const uint8_t *u3x_challenge_entry(const uint8_t *table, int32_t number);
int u3x_n32_records(uintptr_t base);
int u3x_n32_call(uintptr_t base, int32_t *ev, void *s, void (*native)(int32_t *));
uint8_t *u3x_pm_ngentry(uintptr_t base, void *s);
int32_t u3x_pm_type(uintptr_t base, void *s);
int u3x_pm_coop(uintptr_t base, void *s);
// this group
uint8_t *u3x_lg_rec(uintptr_t base, void *s, uint8_t *p);
int u3x_lg_beta(uintptr_t base);
int32_t u3x_lg_thresh(void *s, int32_t level, int32_t legacy);
int32_t u3x_lg_from_xp(uintptr_t base, void *s, int32_t xp, int32_t legacy);
int32_t u3x_lg_cur_level(uintptr_t base, void *s, uint32_t user);
int u3x_legacy_kind(uintptr_t base, void *s, uint64_t *ev, int kind);
int u3x_lg_profile_box(uintptr_t base, void *s, int32_t *event);
int u3x_records_source(uintptr_t base, int32_t *event, void *s);
void u3x_pm_challenge(uintptr_t base, void *s, uint32_t u, uint32_t id, int32_t v, int bit);
void u3x_pm_365c5c(uintptr_t base, void *s, uint32_t u, int32_t mine, int32_t theirs);
void u3x_pm_365da8(uintptr_t base, void *s, uint32_t u, uint32_t map, int32_t a3);
uint32_t u3x_rank_bits(const uint8_t *rec, uint32_t star_old);
void u3x_rank_tag(uintptr_t base, void *s, int32_t *ev, uint32_t v);
void *u3x_rank_back(uintptr_t base, void *s, uint32_t level);
void u3x_texture_sharp(void *t);
int u3x_rank_draw(uintptr_t base, void *s, const uint64_t *r);
}

namespace g22 {

// profile object and multiplayer record
constexpr uintptr_t P_RECORD = 0x248, P_LOAD_STATE = 0x7ae8;
constexpr uintptr_t R_RESET_VALUE = 0x504;
constexpr uintptr_t R_COOP_BITS = 0x1624, R_PAW = 0x1f1c;
// game data
constexpr uintptr_t G_MP_ACTIVE = 0x17d5c61;
constexpr uintptr_t G_NET_ERROR = 0x17d5c80, G_TEXTURES = 0x1b31128, G_EMPTY_TEXT = 0x13ac250;
// script symbols
constexpr uint32_t SYM_XP_TABLE = 0xc85e199du, SYM_RECORD_RESET = 0xc27df04cu;
// badge
constexpr uint32_t BADGE_MARKER = 0x4c303142u, STAR_IMAGE = 0x0242a063u, BADGE_OFF = 1u << 20;
constexpr uint32_t F_HALF = 0x3f000000u, F_64 = 0x42800000u;

U3X_RO const char back_prefix[] = "ranks/prestige-back-";
U3X_RO const char paw_name[] = "ranks/ndpaw-icon";

struct [[gnu::packed]] Raw32 { uint32_t v; };   // a 32-bit value at any address

using FindTexture = void *(*)(void *dictionary, const char *name);   // "native 20"

U3X_FN static void clear_bytes(uint8_t *to, uint32_t size) {
    for (uint32_t i = 0; i < size; i++) to[i] = 0;
}

U3X_FN static void copy_bytes(uint8_t *to, const uint8_t *from, uint32_t size) {
    for (uint32_t i = 0; i < size; i++) to[i] = from[i];
}

template <typename T> [[gnu::always_inline]] inline T &field(void *p, uintptr_t off) {
    return *reinterpret_cast<T *>(static_cast<uint8_t *>(p) + off);
}

U3X_FN static bool same_text(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

// "ranks/prestige-back-" + one digit (level 1 .. 5); out holds at least 24 characters
U3X_FN static void back_name(char *out, uint32_t level) {
    int n = 0;
    for (; back_prefix[n]; n++) out[n] = back_prefix[n];
    out[n++] = static_cast<char>('0' + level);
    out[n] = 0;
}

U3X_FN static void *find_texture(uintptr_t base, FindTexture find, const char *name) {
    return find(reinterpret_cast<void *>(base + G_TEXTURES), name);
}

// the game's textured UI quad with the item draw's context
U3X_FN static void quad(uintptr_t base, const uint64_t *r, uint64_t texture, uint64_t vertices) {
    game_call<void>(base + 0x63dc40, r[0], r[1], texture, vertices);
}

}  // namespace g22

// the multiplayer record of a profile; resets it first when it is loaded but the net is in error outside MP
U3X_FN uint8_t *u3x_lg_rec(uintptr_t base, void *s, uint8_t *p) {
    using namespace g22;
    uint8_t *rec = p + P_RECORD;
    if (rd<uint32_t>(p, P_LOAD_STATE) != 3 || at<uint8_t>(base + G_MP_ACTIVE) != 0 || at<uint8_t>(base + G_NET_ERROR) == 0)
        return rec;
    field<uint32_t>(rec, 0) = 0x56;
    clear_bytes(rec + 4, 0x2824);
    const uint8_t *reset = u3x_sym_table(s, SYM_RECORD_RESET);
    if (reset) field<uint32_t>(rec, R_RESET_VALUE) = rd<uint32_t>(reset, 0);
    // the eight default words, as the game's own reset stores them: offset from the profile, then the value
    const uint8_t *store = reinterpret_cast<const uint8_t *>(base + 0x662812);
    for (int k = 0; k < 8; k++, store += 12) {
        const int32_t offset = static_cast<int32_t>(rd<Raw32>(store, 4).v);
        field<Raw32>(p, static_cast<uintptr_t>(static_cast<intptr_t>(offset))).v = rd<Raw32>(store, 8).v;
    }
    field<uint32_t>(p, P_LOAD_STATE) = 2;
    return rec;
}

// is the running title one of the demo / beta titles
U3X_FN int u3x_lg_beta(uintptr_t base) {
    using namespace g22;
    const char *title = reinterpret_cast<const char *>(base + 0x17b9ca0);
    for (int k = 0; k < 3; k++)
        if (same_text(title, reinterpret_cast<const char *>(base + 0x145b9a4 + 10 * k))) return 1;
    const uint32_t content = at<uint32_t>(base + 0x17b9d10);
    return content == at<Raw32>(base + 0x66265a).v || content == at<Raw32>(base + 0x662661).v;
}

// XP threshold of a level at a legacy level
U3X_FN int32_t u3x_lg_thresh(void *s, int32_t level, int32_t legacy) {
    using namespace g22;
    const uint8_t *table = u3x_sym_table(s, SYM_XP_TABLE);
    if (!table) return 0;
    if (legacy == 4 || legacy == 5) ext_ea()[30] += 1;
    return u3x_level_threshold(rd<const int32_t *>(table, 0x70), rd<int32_t>(table, 0x68), level, legacy);
}

// level of an XP amount at a legacy level
U3X_FN int32_t u3x_lg_from_xp(uintptr_t base, void *s, int32_t xp, int32_t legacy) {
    using namespace g22;
    uint32_t *ea = ext_ea();
    ea[29] += 1;
    ea[31] = static_cast<uint32_t>(legacy);
    const uint8_t *table = u3x_sym_table(s, SYM_XP_TABLE);
    if (!table) return 0;
    const int32_t level = u3x_level_for_xp(rd<const int32_t *>(table, 0x70), rd<int32_t>(table, 0x68), xp, legacy);
    if (level > 49 && u3x_lg_beta(base)) return 50;
    return level;
}

// paw and co-op star bits of a record
U3X_FN uint32_t u3x_rank_bits(const uint8_t *rec, uint32_t star_old) {
    using namespace g22;
    uint32_t star = star_old & 1;
    if ((rd<uint32_t>(rec, R_COOP_BITS) & 0x1f) == 0x1f) star = 1;
    return (star << 31) | (rd<uint32_t>(rec, R_PAW) ? 1u << 30 : 0u);
}

// marks an image answer as a rank badge and asks for the layers' textures
U3X_FN void u3x_rank_tag(uintptr_t base, void *s, int32_t *ev, uint32_t v) {
    using namespace g22;
    if (ext_eb()[2] & BADGE_OFF) return;
    const uint32_t level = (v >> 16) & 0x3fff;
    const bool with_back = level >= 1 && level <= 5;
    const bool star = (v >> 31) != 0, paw = ((v >> 30) & 1) != 0;
    if (!with_back && !star && !paw) return;
    const FindTexture find = rd<FindTexture>(s, 928);
    if (!find) return;
    uint32_t *d = reinterpret_cast<uint32_t *>(u3h_l01_state(0));
    if (with_back) {
        char name[24];
        back_name(name, level);
        void *texture = find_texture(base, find, name);
        reinterpret_cast<void **>(u3h_l01_state(3))[level] = texture;
        if (!texture) d[11] += 1;
    }
    if (paw) {
        void *texture = find_texture(base, find, paw_name);
        *reinterpret_cast<void **>(u3h_l01_state(4)) = texture;
        if (!texture) d[11] += 1;
    }
    if (star) {
        const int32_t value = u3h_icon_index(base, STAR_IMAGE) + 1;
        *reinterpret_cast<int32_t *>(u3h_l01_state(5)) = value;
        d[10] = static_cast<uint32_t>(value);
    }
    ev[6] = static_cast<int32_t>(BADGE_MARKER);
    ev[7] = static_cast<int32_t>(v);
    d[5] += 1;
    d[12] = v;
}

// the loaded prestige-back texture of a legacy level, or null
U3X_FN void *u3x_rank_back(uintptr_t base, void *s, uint32_t level) {
    using namespace g22;
    if (level < 1 || level > 5) return nullptr;
    const FindTexture find = rd<FindTexture>(s, 928);
    if (!find) return nullptr;
    char name[24];
    back_name(name, level);
    void *texture = find_texture(base, find, name);
    uint32_t *ea = ext_ea();
    ea[212] += 1;
    if (!texture || !rd<uint8_t>(texture, 0x10)) return nullptr;   // missing or not loaded yet
    ea[213] += 1;
    reinterpret_cast<void **>(u3h_l01_state(3))[level] = texture;
    return texture;
}

// limits a texture's sampler field (bits 16..19) to 1
U3X_FN void u3x_texture_sharp(void *t) {
    using namespace g22;
    if (!ptr_ok(t) || !(rd<uint32_t>(t, 0) & 2)) return;
    uint8_t *m = rd<uint8_t *>(t, 8);
    if (!ptr_ok(m)) return;
    const uint32_t w = rd<uint32_t>(m, 0xc);
    if (((w >> 16) & 0xf) > 1) field<uint32_t>(m, 0xc) = (w & ~0xf0000u) | 0x10000u;
}

// the item draw's quad; a tagged rank badge gets its back, star and paw layers
U3X_FN int u3x_rank_draw(uintptr_t base, void *s, const uint64_t *r) {
    using namespace g22;
    const uint8_t *layout = reinterpret_cast<const uint8_t *>(r[4]);
    const uint8_t *vertices = reinterpret_cast<const uint8_t *>(r[3]);
    if ((ext_eb()[2] & BADGE_OFF) || !ptr_ok(layout) || rd<uint32_t>(layout, 0) != 2 ||
        rd<uint32_t>(layout, 0x10) != BADGE_MARKER || !ptr_ok(vertices)) {
        quad(base, r, r[2], r[3]);
        return 1;
    }

    uint32_t *d = reinterpret_cast<uint32_t *>(u3h_l01_state(0));
    d[6] += 1;
    const uint32_t v = rd<uint32_t>(layout, 0x14);
    const uint32_t level = (v >> 16) & 0x3fff;
    const uint32_t x0 = rd<uint32_t>(vertices, 0), y0 = rd<uint32_t>(vertices, 4);
    const uint32_t x1 = rd<uint32_t>(vertices, 0x80), y1 = rd<uint32_t>(vertices, 0x84);
    const uint32_t xm = f_mul(f_add(x0, x1), F_HALF), ym = f_mul(f_add(y0, y1), F_HALF);

    // diagnostics: the rectangle and the head of the texture object
    uint32_t *q = reinterpret_cast<uint32_t *>(u3h_l01_state(1));
    q[0] = x0; q[1] = y0; q[2] = x1; q[3] = y1;
    const uint32_t *art = reinterpret_cast<const uint32_t *>(r[2]);
    if (ptr_ok(art)) {
        uint32_t *t = reinterpret_cast<uint32_t *>(u3h_l01_state(2));
        for (int i = 0; i < 16; i++) t[i] = art[i];
    }

    // 1. prestige back
    if (level >= 1 && level <= 5) {
        void *back = u3x_rank_back(base, s, level);
        if (back) {
            quad(base, r, reinterpret_cast<uint64_t>(back), r[3]);
            d[7] += 1;
        } else {
            ext_ea()[214] += 1;
        }
    }

    // 2. the rank art itself
    quad(base, r, r[2], r[3]);

    // 3. co-op star: an image item laid out in the upper-right quarter's size, drawn at the centre
    const int32_t star = *reinterpret_cast<const int32_t *>(u3h_l01_state(5));
    if ((v >> 31) && star > 0) {
        alignas(16) uint32_t item[12];
        alignas(16) uint8_t box[0x80];
        alignas(16) uint32_t size[2], zeros[4], position[2];
        GameCall call;
        clear_bytes(reinterpret_cast<uint8_t *>(item), sizeof item);
        clear_bytes(box, sizeof box);
        clear_bytes(reinterpret_cast<uint8_t *>(zeros), sizeof zeros);
        item[0] = 3;
        item[5] = STAR_IMAGE;
        item[6] = 1;
        item[7] = static_cast<uint32_t>(star - 1);
        item[9] = 0xffffffffu;
        item[10] = F_ONE;
        size[0] = f_sub(x1, xm);
        size[1] = f_sub(y1, ym);
        position[0] = xm;
        position[1] = ym;

        clear_bytes(reinterpret_cast<uint8_t *>(&call), sizeof call);
        call.fn = base + 0x640ac0;
        call.i[0] = reinterpret_cast<uint64_t>(box);
        call.i[1] = reinterpret_cast<uint64_t>(item);
        call.i[2] = base + G_EMPTY_TEXT;
        call.i[3] = reinterpret_cast<uint64_t>(size);
        call.i[4] = reinterpret_cast<uint64_t>(zeros);
        call.i[5] = 0xffffffffu;
        call.x[0] = F_64;
        call.al = 1;
        u3x_k26_call(&call);

        if (rd<uint64_t>(box, 0x48) && rd<uint32_t>(box, 0x3c)) {
            const uint32_t flag = r[6] ? rd<uint32_t>(reinterpret_cast<const void *>(r[6] - 0x2080), 0) : 0;
            clear_bytes(reinterpret_cast<uint8_t *>(&call), sizeof call);
            call.fn = base + 0x641560;
            call.i[0] = reinterpret_cast<uint64_t>(box);
            call.i[1] = r[1];
            call.i[2] = r[0];
            call.i[3] = reinterpret_cast<uint64_t>(position);
            call.i[4] = static_cast<uint32_t>(r[5]);
            call.i[5] = flag;
            call.x[0] = 0;
            call.al = 1;
            u3x_k26_call(&call);
            d[8] += 1;
        } else {
            d[13] += 1;
        }
    }

    // 4. ND paw in the lower-left quarter, on a copy of the vertex block
    const uint8_t *paw = *reinterpret_cast<uint8_t **>(u3h_l01_state(4));
    if (((v >> 30) & 1) && paw && rd<uint8_t>(paw, 0x10)) {
        alignas(16) uint8_t quarter[0x110];
        copy_bytes(quarter, vertices, sizeof quarter);
        field<uint32_t>(quarter, 0x00) = x0; field<uint32_t>(quarter, 0x04) = ym;
        field<uint32_t>(quarter, 0x40) = xm; field<uint32_t>(quarter, 0x44) = ym;
        field<uint32_t>(quarter, 0x80) = xm; field<uint32_t>(quarter, 0x84) = y1;
        field<uint32_t>(quarter, 0xc0) = x0; field<uint32_t>(quarter, 0xc4) = y1;
        quad(base, r, reinterpret_cast<uint64_t>(paw), reinterpret_cast<uint64_t>(quarter));
        d[9] += 1;
    }
    return 1;
}
