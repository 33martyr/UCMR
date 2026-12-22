// ===== 1 of 4: custom side =====
// ---------------------------------------------------------------------------------------------------------------------
// 1. Custom game set-up: store the player's side and refresh the menu preview when that is useful.

using CustomRefresh = void (*)(int32_t *custom);

namespace {
namespace custom_side {
constexpr uintptr_t SIDE = 0x000;          // int32: stored side, 0 or 1
constexpr uintptr_t PREVIEW_SLOT = 0xf60;  // pointer: slot that holds the preview object pointer
constexpr uintptr_t PREVIEW_ID = 0xf68;    // u32: id the preview object must carry (0 = no preview)
constexpr uintptr_t CHANGED = 0x104c;      // u8: set-up changed
constexpr uintptr_t OBJ_ID = 0x7c;         // u32 in the preview object: its id

// The preview handle names a live object: id set, slot and the object pointer in it sane, and the object still
// carries that id (a reused object has another one). Nothing that fails ptr_ok is read through.
[[gnu::always_inline]] inline bool preview_alive(const void *slot, uint32_t id) {
    if (id == 0 || !ptr_ok(slot)) return false;
    const void *obj = rd<const void *>(slot, 0);
    return ptr_ok(obj) && rd<uint32_t>(obj, OBJ_ID) == id;
}
}  // namespace custom_side
}  // namespace

extern "C" U3X_FN void u3x_custom_side(int32_t *custom, int side, int inplace, const void *shown, uint32_t shown_id,
                                       CustomRefresh refresh) {
    using namespace custom_side;
    if (side != 0 && side != 1) return;
    uint8_t *const c = reinterpret_cast<uint8_t *>(custom);
    *reinterpret_cast<int32_t *>(c + SIDE) = side;  // stored first: the refresh reads it

    const void *slot = rd<const void *>(c, PREVIEW_SLOT);
    const uint32_t id = rd<uint32_t>(c, PREVIEW_ID);
    if (!preview_alive(slot, id)) return;
    // without the in-place switch, a preview the scene already shows is left alone
    if (!inplace && shown == slot && shown_id == id) return;

    refresh(custom);
    c[CHANGED] = 1;  // after the refresh, so it holds on return
}

// ===== 2 of 4: voice hearing =====
// Positions (x, y, z floats at +0, +4, +8) closer than 12 m: squared distance below 144. NaN or infinity on the way
// makes the compare false.
U3X_FN [[clang::minsize]] bool within_12m(const uint8_t *a, const uint8_t *b) {
    uint32_t sum = 0;  // +0.0
    for (uintptr_t off = 0; off < 12; off += 4) {
        const uint32_t d = f_sub(rd<uint32_t>(b, off), rd<uint32_t>(a, off));
        sum = f_add(sum, f_mul(d, d));
    }
    return f_less(sum, NEAR2);
}

U3X_FN [[clang::minsize]] uint32_t hearing(uintptr_t base, int32_t type, const uint8_t *entry, uint8_t *rule) {
    if (!in_match(base)) {
        *rule = RULE_LOBBY;
        return 1;
    }
    uint8_t *const me = at<uint8_t *>(base + NGM + LOCAL0);
    uint8_t *const them = ptr_ok(me) ? player_of(base, rd<int32_t>(entry, 0)) : nullptr;
    if (!them) {
        *rule = RULE_NOBODY;
        return 1;
    }

    const bool elimination = type == static_cast<int32_t>(ELIMINATION);
    if (elimination) {
        // players who are out of the round only hear each other, team or not
        const bool me_out = is_out(me), them_out = is_out(them);
        if (me_out || them_out) {
            *rule = RULE_OUT;
            return me_out && them_out;
        }
    }

    const int32_t their_team = rd<int32_t>(them, R_TEAM);
    if (their_team == -1 || their_team == rd<int32_t>(me, R_TEAM)) {
        *rule = RULE_TEAM;
        return 1;
    }
    if (!within_12m(me, them)) {
        *rule = RULE_FAR;
        return 0;
    }
    *rule = RULE_NEAR;
    // a close enemy is heard in Elimination; elsewhere only while his character exists
    return elimination || u3x_handle_obj_valid(them + R_HANDLE) != 0;
}

// ===== 3 of 4: gone step =====
constexpr uint32_t GONE_RELEASE = 1, GONE_RESET = 2, ST_MENUS_END = 0x19;
constexpr int32_t MODE_MATCH = 2;

// What to do with a record this frame: nothing outside the playing part of a match or for a player who is still there;
// otherwise remove the character, and also free the record when it is not the host's and the game is still in the
// menus / lobby.
FAM_FN uint32_t gone_step(int32_t match_mode, bool post_match, bool gone, bool host_player, uint32_t net_state) {
    if (match_mode != MODE_MATCH || post_match || !gone) return 0;
    if (host_player || net_state >= ST_MENUS_END) return GONE_RELEASE;
    return GONE_RELEASE | GONE_RESET;
}

// ===== 4 of 4: gone record =====
namespace {
namespace gone_log {
// "monitor: gone record <key><tail><v>", logged once per run of due frames (bit in said)
[[gnu::always_inline]] inline void once(uint32_t &said, uint32_t bit, const uint8_t *np, const char *tail, int32_t v) {
    if (said & bit) return;
    said |= bit;
    Line l;
    l.s(fam::t_gone);
    fam::key16(l, np + fam::R_KEY);
    l.s(tail);
    fam::say(l.z(), v);
}
}  // namespace gone_log
}  // namespace

extern "C" FAM_FN void u3x_fam_gone(uintptr_t base, uint8_t *np, uint32_t i, const uint8_t *main_player) {
    // a free slot may keep a stale gone byte; only a record in use is a gone player
    const bool gone = rd<uint8_t>(np, fam::R_IN_USE) != 0 && rd<uint8_t>(np, fam::R_GONE) != 0;
    const bool host = main_player != nullptr && u3x_net_player_id(main_player) == u3x_net_player_id(np);
    const uint32_t step = fam::gone_step(at<int32_t>(base + fam::MATCH_MODE), at<uint8_t>(base + fam::POST_MATCH) != 0,
                                         gone, host, at<uint32_t>(base + fam::NET_STATE));
    const uint32_t bit = 1u << (i & 31);

    if (step & fam::GONE_RELEASE) {
        uint8_t *const character = u3x_handle_obj(np + fam::R_CHAR);
        if (character) game_call<void>(base + fam::FN_KILL_PROCESS, character);
        gone_log::once(fam::st.gone_said, bit, np, fam::t_gone_rel, character ? 1 : 0);
    } else {
        fam::st.gone_said &= ~bit;
    }

    if (step & fam::GONE_RESET) {
        // kill first (above) and log before the reset: the reset drops the handles and clears the key
        gone_log::once(fam::st.reset_said, bit, np, fam::t_gone_res, static_cast<int32_t>(i));
        game_call<void>(base + fam::FN_RECORD_RESET, reinterpret_cast<void *>(base + fam::NGM), i);
    } else {
        fam::st.reset_said &= ~bit;
    }
}
