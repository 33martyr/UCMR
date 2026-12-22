// G42 part A: the fixed death camera (spec G42_death_cameras.md).

extern "C" uint32_t u3x_entity_sid(uintptr_t base, const uint8_t *e);
extern "C" uint32_t u3x_xz_dist2(const uint32_t *a, const uint32_t *b);
extern "C" int u3x_bf_handle_valid(uintptr_t base, const uint8_t *bf);
extern "C" int u3x_cam_fixed(uintptr_t base, void *s, uint8_t *p, int32_t idx);

namespace g42a {

// image offsets
constexpr uintptr_t MANAGER = 0x17cb060;        // net game manager
constexpr uintptr_t BODY_TABLE = 0x16e2f30;     // pointer to the rigid-body handle table
constexpr uintptr_t FN_MATCH_LEVEL = 0x72fb00;

}  // namespace g42a

// The name id under which the match's level lists entity e (0 = not listed).
extern "C" U3X_FN uint32_t u3x_entity_sid(uintptr_t base, const uint8_t *e) {
    using namespace g42a;
    const uint8_t *level = game_call<const uint8_t *, uintptr_t>(base + FN_MATCH_LEVEL, base + MANAGER);
    if (!level) return 0;
    const uint8_t *lists = rd<const uint8_t *>(level, 0x190);
    if (!lists) return 0;
    const uint8_t *entries = rd<const uint8_t *>(lists, 0x18);
    const int32_t count = rd<int32_t>(lists, 0x20);
    if (!entries) return 0;
    for (int32_t i = 0; i < count; i++) {
        const uint8_t *entry = entries + 16 * static_cast<intptr_t>(i);
        if (rd<const uint8_t *>(entry, 8) == e) return rd<uint32_t>(entry, 0);
    }
    return 0;
}

// Squared horizontal distance of two positions, as a float pattern with the sign bit cleared.
extern "C" U3X_FN uint32_t u3x_xz_dist2(const uint32_t *a, const uint32_t *b) {
    const uint32_t dx = f_sub(a[0], b[0]);
    const uint32_t dz = f_sub(a[2], b[2]);
    const uint32_t xx = f_mul(dx, dx);
    const uint32_t zz = f_mul(dz, dz);
    return f_add(xx, zz) & 0x7fffffffu;
}

// 1 when the body handle of bound frame bf still names its body.
extern "C" U3X_FN int u3x_bf_handle_valid(uintptr_t base, const uint8_t *bf) {
    using namespace g42a;
    const uintptr_t slot = rd<uintptr_t>(bf, 8);
    const uint32_t id = rd<uint32_t>(bf, 0x10);
    if (!slot || id == 0) return 0;
    const uint8_t *body = at<const uint8_t *>(slot);
    if (!body) return 0;
    const uint32_t body_id = rd<uint32_t>(body, 0x50);
    const bool same = body_id == id || (id <= 0xfffeu && (body_id & 0xffffu) == id);
    if (!same) return 0;
    const uint64_t number = (static_cast<uint64_t>(slot) - at<uint64_t>(base + BODY_TABLE)) / 8;
    return rd<uint16_t>(body, 0x54) == static_cast<uint16_t>(number) ? 1 : 0;
}
