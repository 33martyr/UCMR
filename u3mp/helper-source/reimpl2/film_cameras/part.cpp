// film_cameras: the Fixed camera, the camera of the current mode and the mode 1 / 2 cameras (spec: film_cameras.md).
// The Follow camera set-up, the death look, the scope HUD and the camera target are in the next block
// (film-cameras/part.cpp). Every float step is single precision on 32-bit patterns.

extern "C" {
// the existing C++ part
uint8_t *u3x_rp_h(const uint8_t *handle);
uint8_t *u3x_rp_trk(uintptr_t base, uint32_t index);
int u3x_rp_dead(const uint8_t *tracker);
uint8_t *u3x_rp_trk_by_id(uintptr_t base, uint32_t net_id);
int u3x_rp_isa(uintptr_t base, uint8_t *obj, uint32_t hash);
void u3x_rp_send(uintptr_t base, uint32_t message, uint8_t *target);
void u3x_frame_identity(uint8_t *frame);
void u3x_frame_make(uint8_t *bf, const uint8_t *local);
void u3x_frame_parent(uintptr_t base, uint8_t *frame);
uint64_t u3x_camera_type(uintptr_t base, int fixed);
void u3x_camera_spawn(uintptr_t base, uint8_t *own, uint64_t type, uint32_t fov, const void *locator, const uint8_t *target);
void u3x_camera_cinema_set(uint8_t *cam, const void *location);
void u3x_camera_rerecord(uintptr_t base, uint8_t *own);
void u3x_rp_hud_flag(uintptr_t base, uint32_t flag);
void u3x_rp_hud_fade(uintptr_t base, uint32_t a, uint32_t b, uint32_t c, uint32_t i, uint8_t by);
void u3x_rp_hud_weapon(uintptr_t base, const uint8_t *w);

// the film maths group (film_maths.md)
void u3x_rp_axis_x(const float *q, float *out);
void u3x_rp_axis_z(const float *q, float *out);
void u3x_rp_unit_or(const float *v, const float *fallback, float *out);
void u3x_rp_look_at(const float *dir, const float *up, float *out);
void u3x_rp_slerp(const float *q0, const float *q1, uint32_t t_bits, float *out);
void u3x_rp_frame_world(uintptr_t base, uint8_t *frame, float *out);
void u3x_rp_frame_local_pos(uint8_t *frame, const float *p);
void u3x_rp_frame_local_rot(uint8_t *frame, const float *q);

// this group
void u3x_rp_cam_target(uintptr_t base, uint8_t *own);
void u3x_rp_cam_mode12(uintptr_t base, uint8_t *st, uint8_t *own);
void u3x_rp_follow_cam(uintptr_t base, uint8_t *own, uint8_t *target, uint8_t *frame, uint32_t fov_bits, int ok);
void u3x_rp_follow_set(uintptr_t base, uint8_t *cam, const uint8_t *target);
void u3x_rp_fixed_set(uintptr_t base, uint8_t *cam, uint32_t fov_bits, const uint8_t *target, const void *location);
void u3x_rp_death_look(uintptr_t base, uint8_t *frame, const uint8_t *tracker);
void u3x_rp_scope_hud(uintptr_t base, uint8_t *player, uint32_t fov_bits);
}

namespace film_cameras_kept {

// float patterns
constexpr uint32_t F_ZERO = 0x00000000u;        // 0.0
constexpr uint32_t F_75 = 0x42960000u;          // default field of view

// game data (image offsets)
constexpr uintptr_t G_CAMERA_MODE = 0x17c5a10;      // int32: 0 = player's view, 1 = free, other = orbit
constexpr uintptr_t G_LOCATOR = 0x16ea550;          // location of the screen-0 camera
constexpr uintptr_t G_FILM_CLOCK = 0x17c3580;       // pointer; int32 at +0xc = time
constexpr uintptr_t G_CINEMA_TYPE = 0x17b30e8;      // the cinema camera type object

// game functions (image offsets)
constexpr uintptr_t FN_FRAME_UNBIND = 0x1196230;
constexpr uintptr_t FN_FREE_CAMERA = 0x7a3e30;

// ids
constexpr uint32_t CLASS_FOLLOW = 0x54aee225u, CLASS_FIXED = 0xb8ffda36u, CLASS_CINEMA = 0xb1f56f8cu;
constexpr uint32_t CLASS_PLAYER = 0xf2c86c22u;

template <typename T> [[gnu::always_inline]] inline void wr(uint8_t *p, uintptr_t off, T v) {
    *reinterpret_cast<T *>(p + off) = v;
}
template <typename T> [[gnu::always_inline]] inline T &global(uintptr_t base, uintptr_t off) {
    return *reinterpret_cast<T *>(base + off);
}
// the camera's target handle = the object's own handle, or nothing
[[gnu::always_inline]] inline void set_target(uint8_t *cam, const uint8_t *target) {
    wr<uint64_t>(cam, 0xb0, target ? rd<uint64_t>(target, 0x70) : 0);
    wr<uint32_t>(cam, 0xb8, target ? rd<uint32_t>(target, 0x7c) : 0);
}

}  // namespace film_cameras_kept

// a Fixed camera takes a world location, unless it looks through a dead player
extern "C" U3X_FN void u3x_rp_fixed_set(uintptr_t base, uint8_t *cam, uint32_t fov_bits, const uint8_t *target,
                                        const void *location) {
    using namespace film_cameras_kept;
    wr<uint32_t>(cam, 0x210, fov_bits);
    set_target(cam, target);
    const uint8_t *object = u3x_rp_h(cam + 0xb0);
    if (object && rd<uint32_t>(object, 0x30) == CLASS_PLAYER) {
        const uint8_t *tracker = u3x_rp_trk_by_id(base, rd<uint32_t>(object, 0x3f8));
        if (tracker && u3x_rp_dead(tracker)) return;
    }
    uint8_t *frame = cam + 0x1b0;
    const float *where = static_cast<const float *>(location);
    u3x_frame_parent(base, frame);
    u3x_rp_frame_local_pos(frame, where);
    u3x_rp_frame_local_rot(frame, where + 4);
    game_call<void>(base + FN_FRAME_UNBIND, frame, 0);
}

// keep the camera of the current mode on the target: orbit (Follow) or the player's own view (Fixed)
extern "C" U3X_FN void u3x_rp_follow_cam(uintptr_t base, uint8_t *own, uint8_t *target, uint8_t *frame,
                                         uint32_t fov_bits, int ok) {
    using namespace film_cameras_kept;
    float world[8];
    if (global<int32_t>(base, G_CAMERA_MODE) != 0) {
        uint8_t *cam = u3x_rp_h(own + 0x1a0);
        if (!cam)
            u3x_camera_spawn(base, own, u3x_camera_type(base, 0), F_ZERO, nullptr, target);
        else if (u3x_rp_isa(base, cam, CLASS_FOLLOW))
            u3x_rp_follow_set(base, cam, target);
        return;
    }
    if (ok && !u3x_rp_h(own + 0x1a0)) {
        u3x_rp_frame_world(base, frame, world);
        u3x_camera_spawn(base, own, u3x_camera_type(base, 1), fov_bits, world, target);
    }
    uint8_t *cam = u3x_rp_h(own + 0x1a0);
    if (cam && u3x_rp_isa(base, cam, CLASS_FIXED)) {
        u3x_rp_frame_world(base, frame, world);
        u3x_rp_fixed_set(base, cam, fov_bits, target, world);
    }
}

// camera modes 1 and 2: the periodic re-record, and in mode 1 the free camera driving the Cinema camera
extern "C" U3X_FN void u3x_rp_cam_mode12(uintptr_t base, uint8_t *st, uint8_t *own) {
    using namespace film_cameras_kept;
    const uint8_t *clock = global<const uint8_t *>(base, G_FILM_CLOCK);
    if (rd<int32_t>(st, 0x18) <= rd<int32_t>(clock, 0xc)) {
        u3x_camera_rerecord(base, own);
        wr<uint32_t>(st, 0x18, rd<uint32_t>(clock, 0xc) + 9);
    }
    if (rd<int32_t>(own, 0xa60) == 0 || global<int32_t>(base, G_CAMERA_MODE) != 1) return;

    alignas(16) uint8_t frame[0x60];
    float world[8];
    u3x_frame_make(frame, reinterpret_cast<const uint8_t *>(base + G_LOCATOR));
    if (!u3x_rp_h(own + 0x1a0)) {
        u3x_rp_frame_world(base, frame, world);
        u3x_camera_spawn(base, own, static_cast<uint64_t>(base + G_CINEMA_TYPE), F_75, world, nullptr);
    }
    game_call<void>(base + FN_FREE_CAMERA, own + 0x6c0, frame);
    uint8_t *cam = u3x_rp_h(own + 0x1a0);
    if (cam && rd<uint32_t>(cam, 0x30) == CLASS_CINEMA) {   // the exact class here, not is-a
        u3x_rp_frame_world(base, frame, world);
        u3x_camera_cinema_set(cam, world);
    }
}
