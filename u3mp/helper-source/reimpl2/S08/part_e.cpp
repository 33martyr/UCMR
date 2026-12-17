// S08 part E: weapon skin materials (spec S08_structure_walks.md, Part E).
// The game's skin apply queues two material swaps {old name, new name} on each draw instance of the weapon: the gun's own
// material, then a second one that is empty for every weapon. PS3 ignores the empty one; the PS4 renderer reads an empty
// name as "every slot" and "the table's first material", which undid the skin each frame. PS3 also compares the old name
// with the material the submesh was made with, PS4 with the one shown now, so a second skin never replaced a first.
// Here the queue is rewritten by the PS3 rule: a slot made with the old material gets the new one, and a swap is queued
// only while the slot still shows another. The game's renderer then carries it out. Only null tests, as the game
// structures are trusted here.

namespace s08_e {

constexpr uintptr_t QUEUE_SWAP = 0xe49320;   // void fn(void *instance, const char *old name, const char *new name)

template <typename T> inline T *ptr_at(const uint8_t *p, uintptr_t off) { return rd<T *>(p, off); }

// name text of a material: m + 0x10 -> +0 -> +0; null at any step = no name
U3X_FN const char *material_name(const uint8_t *m) {
    if (!m) return nullptr;
    const uint8_t *a = ptr_at<uint8_t>(m, 0x10);
    if (!a) return nullptr;
    const uint8_t *b = ptr_at<uint8_t>(a, 0);
    if (!b) return nullptr;
    return ptr_at<const char>(b, 0);
}

// does a material's full name ("path:skin,guid,shader") belong to `name`: that text, only "path:skin", or the PS3 form
// "path/skin" that some weapon tables still hold?
// A missing or empty name matches nothing.
U3X_FN bool names(const char *full, const char *name) {
    if (!full || !name || !*name) return false;
    while (*name && (*full == *name || (*full == ':' && *name == '/'))) { ++full; ++name; }
    return !*name && (!*full || *full == ',');
}

U3X_FN void apply_instance(uintptr_t base, uint8_t *inst) {
    uint32_t &count = *reinterpret_cast<uint32_t *>(inst + 0xd8);
    const uint8_t *swaps = ptr_at<uint8_t>(inst, 0x160);
    if (count < 2 || !swaps) return;
    // the two swaps the game's skin apply has just added; only the first one counts
    const uint8_t *swap = swaps + uintptr_t(count - 2) * 0x18;
    const char *old_name = ptr_at<const char>(swap, 0), *new_name = ptr_at<const char>(swap, 8);
    count = 0;

    const uint8_t *g = ptr_at<uint8_t>(inst, 0x1b0);
    const uint8_t *table = g ? ptr_at<uint8_t>(g, 0x10) : nullptr;
    const uint8_t *mats = table ? ptr_at<uint8_t>(table, 0x10) : nullptr;
    const uint8_t *slots = ptr_at<uint8_t>(inst, 0x328);
    if (!mats || !slots) return;

    const char *skin = nullptr;   // the new material's full name; a weapon without that material keeps its own
    for (uint32_t k = 0; k < rd<uint32_t>(table, 0) && !skin; ++k) {
        const char *n = material_name(mats + uintptr_t(k) * 0x70);
        if (names(n, new_name)) skin = n;
    }
    for (uint32_t k = 0; k < rd<uint32_t>(inst, 0x324); ++k) {
        const uint8_t *slot = slots + uintptr_t(k) * 0x3a0;
        const uint8_t *submesh = ptr_at<uint8_t>(slot, 0x320);
        const char *own = submesh ? ptr_at<const char>(submesh, 0x48) : nullptr;
        if (!names(own, old_name)) continue;
        const char *want = skin ? skin : own, *shown = material_name(ptr_at<uint8_t>(slot, 0x38));
        if (!shown || names(shown, want)) continue;
        // one swap covers every slot that shows the same material
        bool queued = false;
        const uint8_t *q = ptr_at<uint8_t>(inst, 0x160);
        for (uint32_t i = 0; i < count && !queued; ++i) queued = names(shown, ptr_at<const char>(q + uintptr_t(i) * 0x18, 0));
        if (!queued) game_call<void>(base + QUEUE_SWAP, static_cast<void *>(inst), shown, want);
    }
}

}  // namespace s08_e

extern "C" U3X_FN void u3x_skin_material_apply(uintptr_t base, uint8_t *o) {
    using namespace s08_e;
    const uint8_t *holder = ptr_at<uint8_t>(o, 0x130);
    if (!holder) return;
    const uint8_t *parts = ptr_at<uint8_t>(holder, 0x10);
    if (!parts) return;
    // both counts are read again at every step: the game calls may change them
    for (int32_t j = 0; j < rd<int32_t>(holder, 0x18); ++j) {
        const uint8_t *part = parts + uintptr_t(j) * 0x68;
        for (uint32_t k = 0; k < rd<uint8_t>(part, 0x60); ++k) {
            uint8_t *inst = ptr_at<uint8_t>(part, uintptr_t(k) * 0x18);
            if (inst) apply_instance(base, inst);
        }
    }
}
