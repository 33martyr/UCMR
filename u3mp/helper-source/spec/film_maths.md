# Film maths: vectors, quaternions, bound frames and the film's render settings

The code: `../reimpl2/film_maths/redone.cpp`, written from this text only.

Behaviour description. Every function is defined by its mathematical result. The order of
operations, grouping, helper split and method (polynomial, iteration, x87 or SSE steps) are free;
results only have to be within the tolerances of section 5. A few discrete outcomes (fallbacks, the blend switch,
clamps, sign choice, pass-through values, the calls of the render settings) are rules and must hold exactly.

## 1. Purpose

The film player (theatre replay of a recorded match) moves its cameras every frame. Its camera code (another group,
"film cameras") needs: the x and z axes of a rotation, a unit vector with a fallback, a "look along this direction"
rotation, a spherical blend between two rotations, and conversions between a bound frame's local and world location.
The film player also applies the film's colour, fog, tint and depth-of-field settings as overrides of the game's
render settings, or releases them. All of it is local presentation (camera placement, picture look).

Notation: a quaternion is 4 floats in the order x, y, z, w. A 4-float vector uses lanes 0..2 for x, y, z; lane 3 is
an extra lane whose value is stated per function. `p ⊗ l` is the Hamilton product (the rotation "first l, then p"):
`p ⊗ l = (p_w l_v + l_w p_v + p_v × l_v,  p_w l_w − p_v · l_v)`. `conj(q) = (−x, −y, −z, w)`. `rotate(q, v)` is the
vector part of `q ⊗ (v, 0) ⊗ conj(q)` for a unit q. "Unit" means length 1 up to float rounding.

## 2. What the new code must provide

Nine entry points, exact names and signatures, `extern "C"`, marked `U3X_FN` (hidden visibility comes from the build
flags). Other code links to them by name (the helper's link profile has relocations to each of these names). No float
is passed or returned by value; pointers to floats need only 4-byte alignment.

| Function | Called by (unchanged, other groups) |
|---|---|
| `extern "C" U3X_FN void u3x_rp_axis_x(const float *q, float *out);` | film cameras: Follow camera set-up (flat direction) |
| `extern "C" U3X_FN void u3x_rp_axis_z(const float *q, float *out);` | film cameras: Follow set-up (fallback), the "3 m behind a body" step |
| `extern "C" U3X_FN void u3x_rp_unit_or(const float *v, const float *fallback, float *out);` | film cameras: death look |
| `extern "C" U3X_FN void u3x_rp_look_at(const float *dir, const float *up, float *out);` | film cameras: death look |
| `extern "C" U3X_FN void u3x_rp_slerp(const float *q0, const float *q1, uint32_t t_bits, float *out);` | film cameras: death look (t from 0 to 1) |
| `extern "C" U3X_FN void u3x_rp_frame_world(uintptr_t base, uint8_t *frame, float *out);` | film cameras: target step, follow camera, death look, free-camera mode |
| `extern "C" U3X_FN void u3x_rp_frame_local_pos(uint8_t *frame, const float *p);` | film cameras: behind-body step, Fixed camera set-up |
| `extern "C" U3X_FN void u3x_rp_frame_local_rot(uint8_t *frame, const float *q);` | film cameras: death look, Fixed camera set-up |
| `extern "C" U3X_FN void u3x_rp_render_vars(uintptr_t base, uint8_t *own);` | the C part's wrapper `u3h_rp_render_vars`, once per film-player update |

`t_bits` is the 32-bit pattern of the float t. `base` is the game image base. `own` is the film player's owner object.

Internal helpers are free: cross product, quaternion product, vector rotation, sine, arc cosine, power, square root
wrappers and so on may exist or not, under any name, in any shape. Put them in a namespace of your own (the file has
many groups). Do not define or call these existing names, which belong to other groups and differ in detail:
`u3x_q_mul`, `u3x_q_rot`, `u3x_loc_mul`, `u3x_loc_rel`, `u3x_bf_world`.

## 3. Existing project functions/macros the new code may call

From the shared conventions header (`reimpl2/CONVENTIONS.h`; these are in scope in `u3x_fixes.cpp`):

```
#define U3X_FN [[gnu::section(".text.ext"), gnu::noinline]]
#define U3X_RO [[gnu::section(".rodata.ext")]]
constexpr uint32_t F_ONE = 0x3f800000u;
uint32_t f_add(uint32_t a, uint32_t b);      // a + b, single precision on bit patterns, rounded to float
uint32_t f_sub(uint32_t a, uint32_t b);      // a - b
uint32_t f_mul(uint32_t a, uint32_t b);      // a * b
uint32_t f_div(uint32_t a, uint32_t b);      // a / b
uint32_t f_madd(uint32_t a, uint32_t b, uint32_t c);   // a * b + c with one rounding
uint32_t f_root(uint32_t a);                 // square root (single precision)
bool     f_less(uint32_t a, uint32_t b);     // a < b as floats; false when either is NaN
uint32_t f_from_int(int32_t v);              // int -> float pattern
int32_t  f_to_int(uint32_t a);               // float pattern -> int, truncating
template <typename T> T rd(const void *p, uintptr_t off);   // read a field
template <typename T> T &at(uintptr_t address);             // game data at base + image offset
float x87_const(uint32_t u); float x87_float(uint32_t u); uint32_t x87_bits(float f);   // x87 helpers (see 8)
```

The header has no `<=`/`>=` helper, no sine, arc cosine, power or reciprocal square root, and there is no maths
library: build what you need from the tools above (any method meeting section 5).

Helper functions of other groups (already in the build, declare them yourself exactly like this):

```
extern "C" {
void u3x_frame_parent(uintptr_t base, uint8_t *frame);   // see 4.1
uint8_t *u3x_rp_rs(uintptr_t base);                      // the render-settings structure; no side effect
void u3x_ovr_blend(uintptr_t base, uint32_t t, uint8_t *addr, const void *val, int32_t frames, uint8_t *owner);
void u3x_ovr_release(uintptr_t base, uint8_t *addr, uint8_t *owner);
}
```

* `u3x_frame_parent`: when the frame is bound to a live rigid body, copies that body's current position and
  rotation into frame +0x20..+0x3f; otherwise leaves the frame unchanged.
* `u3x_rp_rs`: returns the pointer stored at image offset 0x16e2fb8 (the render-settings structure).
* `u3x_ovr_blend`: adds, for `owner`, an override of the 4-byte render variable at `addr`, with the value that `val`
  points to, blend parameter `t` (a float pattern) and hold `frames`. Does nothing when `owner` is null. It hands
  the pointer `val` to a game function; whether the game copies the 4 bytes at once or reads them later is not known.
* `u3x_ovr_release`: removes `owner`'s override of the variable at `addr`.

No game function is called directly by this group.

## 4. Records and layouts

### 4.1 Bound frame (0x60 bytes)

| Offset | Type | Meaning |
|---|---|---|
| +0x00..+0x1f | | header and body binding; only `u3x_frame_parent` uses them |
| +0x20 | 4 floats | parent position P (lanes 0..3) |
| +0x30 | quaternion | parent rotation Q |
| +0x40 | 4 floats | local position L |
| +0x50 | quaternion | local rotation R |

Q and R are unit quaternions in every call the film player makes.

### 4.2 Location (8 floats, 0x20 bytes)

Position (4 floats) followed by rotation (quaternion).

### 4.3 Film writer W (image offset 0x17c3ba8)

| W offset | Type | Meaning |
|---|---|---|
| +0x1e94 | u32 | blend parameter of the saturation override (a float pattern, passed through) |
| +0x1e98 | u32 | blend parameter of the three fog overrides (passed through) |
| +0x1e9c, +0x1ea0, +0x1ea4 | float | colour triple A |
| +0x1ea8 | float | a value handed over by address |
| +0x1eac, +0x1eb0, +0x1eb4 | float | colour triple B |
| +0x1eb8, +0x1ebc, +0x1ec0 | float | three values handed over by address |
| +0x1ec4 | float | gamma base g0 |
| +0x1ec8, +0x1ecc, +0x1ed0, +0x1ed4 | float | four values scaled by g0^2.2 |
| +0x1f94, +0x1f98, +0x1f9c | float | additions to triple A |
| +0x1fa0, +0x1fa4, +0x1fa8 | float | additions to triple B |
| +0x1fb8 | i32 | depth of field on (non-zero) |
| +0x1fbc, +0x1fc0 | float | focus values F1, F2 |

Other data: owner byte `own + 0x1bf` = "the film's render settings are on"; image byte 0x17d7ad8 = a debug switch
that turns them off (non-zero = off). Render-settings fields are given as byte offsets from `u3x_rp_rs(base)`; each is
one 32-bit float.

## 5. Exactness and tolerance

**Decision: no bit-exact float results are required.** Evidence:

* Every result is used only on the local machine: camera frames and locations handed to the local game, and local
  render-setting overrides. None goes into a network message, a hash, or anything a PS3 or PS4 peer recomputes.
* The film "re-record" step stores the game's resulting camera location into the film stream as recorded data;
  playback reads it back as data and nothing recomputes or compares it.
* The last bits have changed before without any effect (another way of computing square roots, another precision of the
  steps in between).
* No test or tool in the project pins these bits.

**Tolerance.** Each float output lane is within tol of the value the formula of section 6 gives:

| Function | tol |
|---|---|
| `u3x_rp_axis_x`, `u3x_rp_axis_z` (unit q) | 1e-6 |
| `u3x_rp_unit_or` lanes 0..2 | 1e-6 |
| `u3x_rp_look_at` | 2e-6 + 2e-7 / s, where s = length of unit(up) × unit(dir); not compared for s < 1e-3 (except the axis cases of 6.4) |
| `u3x_rp_slerp` (unit q0, q1; t in 0..1) | 2e-6 |
| `u3x_rp_frame_world` position lanes | 1e-5 × max(1, M), M = largest magnitude among the lanes of P and L |
| `u3x_rp_frame_world` rotation lanes | 1e-6 |
| `u3x_rp_frame_local_pos` (all 4 lanes) | 1e-5 × max(1, M), M = largest magnitude among the lanes of p and P |
| `u3x_rp_frame_local_rot` | 1e-6 |
| render: triples A and B | 1e-6 × max(1e-30, largest magnitude of the two terms) |
| render: the four gamma-scaled values | relative 4e-6 (or both zero); tested for g0 in 0.001..1000 with the scaled results in the normal float range, not compared outside |
| render: depth-of-field values | 4e-6 × max(1, A1 + A2) (A_i as in 6.9); tested for F1, F2 of magnitude up to 1000 |

**Exact, always:** a fallback is copied bit for bit; values passed through (the two blend parameters from W, the
pointers into W, the constants 1.0 and 0.0, the hold counts 200 and 100151); which branch/rule applies (fallback or
not, linear blend or not, clamp reached or not) outside the boundary bands named in each section; NaN-ness: where the
formula gives a NaN the result is a NaN (any payload) and the other way round. A zero result may be +0.0 or −0.0
unless a section says otherwise.

## 6. Behaviour

### 6.1 `u3x_rp_axis_x(q, out)` and `u3x_rp_axis_z(q, out)`

For q = (x, y, z, w):

* axis_x: out = (1 − 2(y² + z²), 2(xy + wz), 2(xz − wy), lane 3 any value). This is rotate(q, (1, 0, 0)) for unit q.
* axis_z: out = (2(xz + wy), 2(yz − wx), 1 − 2(x² + y²), lane 3 = lane 1). This is rotate(q, (0, 0, 1)) for unit q.
  Lane 3 is live: the behind-body step carries it into a frame's local position.
* Callers always pass a unit q (results for other q are not tested). `out` may be the same buffer as `q`.

| q | axis_x | axis_z |
|---|---|---|
| (0, 0, 0, 1) | (1, 0, 0, ·) | (0, 0, 1, 0) |
| (0, 1, 0, 0) | (−1, 0, 0, ·) | (0, 0, −1, 0) |
| (0.5, 0.5, 0.5, 0.5) | (0, 1, 0, ·) | (1, 0, 0, 0) |
| (0.18257419, 0.36514837, 0.54772256, 0.73029674) | (0.13333333, 0.93333334, −0.33333331, ·) | (0.73333329, 0.13333336, 0.66666669, 0.13333336) |

### 6.2 `u3x_rp_unit_or(v, fallback, out)`

* len² = v0² + v1² + v2² (lane 3 does not count).
* When len² > 1e-30 (float pattern 0x0da24260): out lanes 0..2 = v_i / sqrt(len²). Lane 3 may be any value (no caller
  reads it).
* Otherwise, and also when len² is a NaN (a NaN in lane 0, 1 or 2): out = fallback, all four lanes copied unchanged.
* Range: lanes 0..2 of magnitude up to 1e18. Larger or infinite lanes: result not specified.
* `out` may be the same buffer as `v`. Boundary band: len² within 1% of 1e-30 is not tested.

| v | fallback | out |
|---|---|---|
| (2, 0, 0, 6) | (0, 1, 0, 0) | (1, 0, 0, ·) |
| (3, 4, 0, 1) | (0, 1, 0, 0) | (0.6, 0.8, 0, ·) |
| (0, 0, 0, 5) | (0, 1, 0, 0) | (0, 1, 0, 0) exact |
| (−0, −0, −0, 7) | (0, 1, 0, 0) | (0, 1, 0, 0) exact |
| (2^−47, 0, 0, 0) [0x28000000] | (0, 1, 0, 0) | (1, 0, 0, ·) (len² ≈ 5e−29) |
| (2^−52, 0, 0, 0) [0x25800000] | (0, 1, 0, 0) | (0, 1, 0, 0) exact (len² ≈ 4.9e−32) |
| (NaN, 0, 0, 0) | (0, 1, 0, 0) | (0, 1, 0, 0) exact |
| (1, 0, 0, NaN) | (0, 1, 0, 0) | (1, 0, 0, ·) |

### 6.3 Rotation of a direction: definitions used below

Z = unit_or(dir, fallback (0, 1, 0, 0)); U = unit_or(up, fallback (0, 0, 1, 0)); X = unit_or(U × Z, fallback
(1, 0, 0, 0)); Y = unit_or(Z × X, fallback (0, 1, 0, 0)), each by the rule of 6.2 (so a too-short or NaN vector takes
its fallback). Lane 3 of dir and up has no effect.

### 6.4 `u3x_rp_look_at(dir, up, out)`

* out = the unit quaternion whose rotation maps the x axis onto X, the y axis onto Y and the z axis onto Z (6.3). So
  axis_z(out) = Z and axis_x(out) = X within the tolerance: the camera looks along dir with up as the upward hint.
* Sign (q and −q are the same rotation; this picks one). With the diagonal D = (X lane 0, Y lane 1, Z lane 2):
  when D0 + D1 + D2 > 0, out's w is positive. Otherwise let i be the index of the largest of D0, D1, D2 (on a tie
  the lower index wins); out's component i (x for 0, y for 1, z for 2) is positive.
  Boundary bands, where either sign is accepted: |D0 + D1 + D2| < 1e-5, or (in the second case) the two largest
  diagonal values within 1e-5 of each other.
* dir exactly parallel to up along a coordinate axis gives U × Z = 0 exactly, so X falls back to (1, 0, 0). dir
  parallel to a non-axis up, and dir and up both along the x axis, are not specified (the film player always passes up =
  (0, 1, 0)). Infinite input lanes: not specified.
* `out` may be the same buffer as `dir` or `up`.

| dir | up | out (within tolerance) |
|---|---|---|
| (0, 0, 1, 0) | (0, 1, 0, 0) | (0, 0, 0, 1) |
| (0, 0, −1, 0) | (0, 1, 0, 0) | (0, 1, 0, 0) (trace −1, i = 1) |
| (0, 0, −1, 0) | (0, −1, 0, 0) | (1, 0, 0, 0) (i = 0) |
| (0, 0, 1, 0) | (0, −1, 0, 0) | (0, 0, 1, 0) (i = 2) |
| (1, 0, 0, 0) | (0, 1, 0, 0) | (0, 0.70710677, 0, 0.70710677) |
| (−1, 0, 0, 0) | (0, 1, 0, 0) | (0, −0.70710677, 0, 0.70710677) |
| (1, 0, 0, 0) | (0, 0, 1, 0) | (0.5, 0.5, 0.5, 0.5) |
| (0, 0, 1, 0) | (1, 1, 0, 0) | (0, 0, −0.38268346, 0.92387956) |
| (0, 0, 1, 0) | (−1, 1, 0, 0) | (0, 0, 0.38268346, 0.92387956) |
| (1, 2, 3, 0) | (0, 1, 0, 0) | (−0.27465674, 0.15385647, 0.044570658, 0.94810617) |
| (3, −1, 4, 9) | (0, 1, 0, 0) | (0.093480997, 0.31468877, −0.031160334, 0.94406635) |
| (−0.7, 0.1, −0.7, 0) | (0, 1, 0, 0) | (0.019254955, 0.92270935, 0.046485573, −0.38219869) (trace ≤ 0, i = 1: y positive, w negative) |
| (0, 1, 0, 0) | (0, 1, 0, 0) | (−0.70710677, 0, 0, 0.70710677) (X fell back) |
| (0, 0, 0, 0) | (0, 0, 0, 0) | (0, 0.70710677, 0.70710677, 0) (all fallbacks: Z = (0,1,0), U = (0,0,1), X = (−1,0,0), Y = (0,0,1)) |
| (NaN, 0, 1, 0) | (0, 1, 0, 0) | (−0.70710677, 0, 0, 0.70710677) (Z fell back to (0,1,0)) |

### 6.5 `u3x_rp_slerp(q0, q1, t_bits, out)`

t = the float with pattern t_bits. Spherical blend from q0 (t = 0) to q1 (t = 1), the shorter way, not normalised:

* d = q0 · q1 (4-lane dot product). When d < −1e-7, use q1' = −q1 and d' = −d; otherwise (d ≥ −1e-7, so an
  exact 0 and −0.0 included) q1' = q1, d' = d. The sign choice must hold for inputs whose exact dot product is 0
  even when float rounding makes a computed d a tiny negative number: compute d accurately enough (for example in
  double) or compare against −1e-7 as stated. Results with 0 < |exact d| ≤ 1e-7 are not compared (either choice is
  accepted there).
* When d' ≥ 0.999 (float pattern 0x3f7fbe77), or d' is a NaN: out = (1 − t) q0 + t q1' (plain linear blend).
* Otherwise, with θ = arccos(d') (in 0..π/2 here): out = (sin((1 − t)θ) q0 + sin(tθ) q1') / sin θ.
* The film player passes unit q0, q1 and t in [0, 1]; only that domain is tested (angles θ, tθ, (1 − t)θ all lie
  in [0, π/2]). Any sine / arc cosine method meeting the tolerance is fine.
* The switch at 0.999 is a rule: the two forms differ by up to about 2.5e-4 per lane there. Boundary band, not tested:
  d' within 1e-6 of 0.999.
* `out` may be the same buffer as q0 or q1.

| q0 | q1 | t | out (within tolerance) |
|---|---|---|---|
| (0, 0, 0, 1) | (1, 0, 0, 0) | 0 | (0, 0, 0, 1) |
| (0, 0, 0, 1) | (1, 0, 0, 0) | 1 | (1, 0, 0, 0) |
| (0, 0, 0, 1) | (1, 0, 0, 0) | 0.5 | (0.70710671, 0, 0, 0.70710671) |
| (0, 0, 0, 1) | (1, 0, 0, 0) | 0.25 | (0.38268343, 0, 0, 0.9238795) |
| (0, 0, 0, 1) | (0, 0, 0, 1) | 0.25 | (0, 0, 0, 1) (linear) |
| (0, 0, 0, 1) | (0, 0, 0, −1) | 0.5 | (0, 0, 0, 1) (q1 negated, then linear) |
| (0, 0, 0, 1) | (0, 0.70710677, 0, 0.70710677) | 0.5 | (0, 0.38268343, 0, 0.9238795) |
| (0, 0, 0, 1) | (0, 0, −0.70710677, −0.70710677) | 0.5 | (0, 0, 0.38268343, 0.9238795) (q1 negated) |
| (0, 0.70710677, 0, 0.70710677) | (0, −0.70710677, 0, 0.70710677) | 0.5 | (0, 0, 0, 1) (exact dot 0: not negated) |
| (0, 0.70710677, 0, 0.70710677) | (0, −0.70710677, 0, 0.70710677) | 0.25 | (0, 0.3826834, 0, 0.9238795) (exact dot 0) |
| (0.281612545, 0.615582049, 0.55473429, −0.483759254) | (−0.615582049, 0.281612545, 0.483759254, 0.55473429) | 1 | q1 (exact dot 0: not negated) |
| (0.18257419, 0.36514837, 0.54772256, 0.73029674) | (0, 0, 0, 1) | 0.3 | (0.13428493, 0.26856986, 0.4028548, 0.86460727) |
| (0, 0, 0, 1) | (NaN, 0, 0, 1) | 0.5 | (NaN, 0, 0, 1) |
| (0, 0, 0, 1) | (sqrt(1 − c²), 0, 0, c), c = 0x3f7fbe75 (0.99899989) | 0.5 | (0.022361869, 0, 0, 0.9997499) (sine form) |
| (0, 0, 0, 1) | (sqrt(1 − c²), 0, 0, c), c = 0x3f7fbe77 (0.99900001) | 0.5 | (0.022354946, 0, 0, 0.99950004) (linear form) |

(The last two rows show the jump at the switch and lie in
the boundary band, so they illustrate the rule but are not compared.)

### 6.6 `u3x_rp_frame_world(base, frame, out)`

* First `u3x_frame_parent(base, frame)` is called exactly once, so the result uses the refreshed parent, and
  frame +0x20..+0x3f hold the refreshed values afterwards. Nothing else in the frame changes.
* Then, with P, Q, L, R of the frame (4.1): out position lanes 0..2 = P + rotate(Q, L); position lane 3 = P3 + L3;
  out rotation (out + 4) = Q ⊗ R. That is: the parent's location applied after the local one.
* `out` (8 floats) does not overlap the frame.

| P | Q | L | R | out |
|---|---|---|---|---|
| (0, 0, 0, 0) | (0, 0, 0, 1) | (1, 2, 3, 7) | (0, 0, 0, 1) | (1, 2, 3, 7; 0, 0, 0, 1) |
| (10, 20, 30, 1) | (0, 1, 0, 0) | (1, 2, 3, 7) | (0, 0, 0, 1) | (9, 22, 27, 8; 0, 1, 0, 0) |
| (10, 20, 30, 1) | (0, 0.70710677, 0, 0.70710677) | (1, 2, 3, 0) | (0, 0, 0.70710677, 0.70710677) | (13, 22, 29, 1; 0.5, 0.5, 0.5, 0.5) within tolerance |

With a live body binding, the outcome equals the table computed with the body's position and rotation as P and Q.

### 6.7 `u3x_rp_frame_local_pos(frame, p)`

Gives the frame the local position for which its world position (6.6, with the frame's current P and Q) is p:

* local lanes 0..2 = rotate(conj(Q), (p − P) lanes 0..2).
* local lane 3 = (p3 − P3) + (local lane 2 − (p2 − P2)): the lane-3 offset plus the z lane's correction.
* Writes frame +0x40..+0x4f only. Does not call `u3x_frame_parent` (the callers refresh first).

| P | Q | p | local position written |
|---|---|---|---|
| (10, 20, 30, 1) | (0, 1, 0, 0) | (9, 22, 27, 5) | (1, 2, 3, 10) |
| (10, 20, 30, 1) | (0, 0, 0, 1) | (9, 22, 27, 5) | (−1, 2, −3, 4) |
| (10, 20, 30, 1) | (0, 0.70710677, 0, 0.70710677) | (13, 22, 29, 0) | (1, 2, 3, 3) within tolerance |

### 6.8 `u3x_rp_frame_local_rot(frame, q)`

Gives the frame the local rotation for which its world rotation (6.6) is q: frame +0x50..+0x5f = conj(Q) ⊗ q. Writes
only those 16 bytes; no `u3x_frame_parent` call. `q` does not overlap the frame's local rotation.

| Q | q | local rotation |
|---|---|---|
| (0, 1, 0, 0) | (0, 1, 0, 0) | (0, 0, 0, 1) |
| (0, 0, 0, 1) | any q | q |
| (0, 0.70710677, 0, 0.70710677) | (0, 0, 0.70710677, 0.70710677) | (−0.5, −0.5, 0.5, 0.5) within tolerance |

Round trip: for unit Q, R and any P, L, setting local position and rotation from the world location of 6.6 gives back
L lanes 0..2 and R within tolerance.

### 6.9 `u3x_rp_render_vars(base, own)`

Below, "set field f to (t, value, hold)" means one call `u3x_ovr_blend(base, t, u3x_rp_rs(base) + f, pointer to value,
hold, own)`; "release f" means `u3x_ovr_release(base, u3x_rp_rs(base) + f, own)`. ONE is the pattern 0x3f800000.

Part 1, colour and fog (fields, sorted by offset: 0x000, 0x004, 0x008, 0x00c, 0x04c, 0x08c, 0x0cc, 0x230, 0x234,
0x238, 0x240, 0x244, 0x250, 0x880, 0x884, 0x888, 0x898, 0xba4):

* When the byte at own + 0x1bf is 0, or the byte at image 0x17d7ad8 is not 0: release each of these 18 fields once
  (in any order).
* Otherwise set each of them once:

| Field | t | value | hold |
|---|---|---|---|
| 0x898 (saturation) | u32 at W+0x1e94 | 1.0 | 200 |
| 0x240, 0x244, 0x250 (fog) | u32 at W+0x1e98 (each) | 1.0 | 200 |
| 0x230 + 4k, k = 0..2 | ONE | max(0, A_k × 0.2 + W[0x1f94 + 4k]) | 100151 |
| 0x00c | ONE | the float at W+0x1ea8, passed as the address W+0x1ea8 itself | 100151 |
| 0x000 + 4k, k = 0..2 | ONE | max(0, B_k × 0.4 + W[0x1fa0 + 4k]) | 100151 |
| 0x880, 0x884, 0x888 | ONE | the floats at W+0x1eb8, +0x1ebc, +0x1ec0, each passed as its own address in W | 100151 |
| 0xba4, 0x04c, 0x08c, 0x0cc | ONE | W[0x1ec8 + 4k] × G, k = 0..3 | 100151 |

  A_k = float at W+0x1e9c+4k, B_k = float at W+0x1eac+4k. max(0, c): +0.0 when c ≤ 0 (−0.0 included), c when c > 0,
  a NaN c stays a NaN. G = g0^2.2 (g0 = float at W+0x1ec4; exponent = the float 2.2, pattern 0x400ccccd): +0.0 when
  g0 is ±0; a NaN when g0 < 0 or g0 is a NaN; otherwise g0^2.2 (g0 = +infinity: not specified).

Part 2, depth of field (fields, sorted by offset: 0x8f0, 0x8f4, 0x8f8, 0x8fc, 0x900, 0x904, 0x908, 0x90c); done in
every call, whatever part 1 did:

* When the i32 at W+0x1fb8 is 0: release each of these 8 fields once (in any order).
* Otherwise, with F1 = float at W+0x1fbc, F2 = float at W+0x1fc0 and A_i = F_i² / 9 (= 100 (F_i / 30)²):

| Field | value (all with t = ONE, hold 100151) |
|---|---|
| 0x900 near start | 0.0 |
| 0x904 near end | max(0.05, A1 − A2) (NaN stays NaN) |
| 0x908 far start | S = A1 + A2 (NaN stays NaN) |
| 0x90c far end | S + max(1, 2 (S + near end)) (NaN stays NaN) |
| 0x8f0 | 1.0 |
| 0x8f4 | 0.0 |
| 0x8f8 | 0.0 |
| 0x8fc amount | 1 − 0.6 r, where r = clamp((S − 20) / 40, 0, 1), and r = 0 when S is a NaN |

  0.05 is the float 0.05 (pattern 0x3d4ccccd); a clamped near end is exactly that pattern.

Value rules: each value pointer must point to 4 bytes holding the value at the time of the call, and those 4 bytes
must not change until `u3x_rp_render_vars` returns (it is not known whether the game reads them later). The fields
whose value comes "by address" must get the address inside W itself, not a copy. No other memory is written; W and
`own` are only read. The order of the calls is free (each field is distinct). Every field is handled exactly once
per part.

Examples (part 1 on, debug byte 0):

| W input | field: value |
|---|---|
| +0x1e94 = 0x3f000000, +0x1e98 = 0x40000000 | 0x898: t 0x3f000000, value 1.0, hold 200; 0x240/0x244/0x250: t 0x40000000, value 1.0, hold 200 |
| A = (1, −1, 0), additions (0.5, 0, 0) | 0x230: 0.7; 0x234: +0.0; 0x238: +0.0 |
| B = (1, −1, 0), additions (0.5, 0, 0) | 0x000: 0.9; 0x004: +0.0; 0x008: +0.0 |
| A_0 = −1, addition 0.2 (sum exactly 0) | 0x230: +0.0 |
| A_0 = NaN | 0x230: NaN |
| g0 = 4, values (1, 2, −0.0, 0.5) | 0xba4: 21.112127; 0x04c: 42.224255; 0x08c: zero; 0x0cc: 10.556064 |
| g0 = 1 / 0 / −0 / −1 / 0.5 / 2 / 10, value 1 | 1.0 / 0 / 0 / NaN / 0.21763763 / 4.5947938 / 158.48933 |

Depth of field on (values in field order 0x900, 0x904, 0x908, 0x90c, 0x8f0, 0x8f4, 0x8f8, 0x8fc):

| F1, F2 | values |
|---|---|
| 0, 0 | 0, 0.05, 0, 1, 1, 0, 0, 1 |
| 60, 30 | 0, 300, 500, 2100, 1, 0, 0, 0.4 |
| 30, 0 | 0, 100, 100, 500, 1, 0, 0, 0.4 |
| 0, 30 | 0, 0.05, 100, 300.1, 1, 0, 0, 0.4 |
| 20, 10 | 0, 33.33334, 55.55556, 233.3333, 1, 0, 0, 0.4666666 |
| 13.4164, 13.4164 | 0, 0.05, 39.99995, 120.0999, 1, 0, 0, 0.7000007 |
| −60, 30 | 0, 300, 500, 2100, 1, 0, 0, 0.4 |
| NaN, 0 | 0, NaN, NaN, NaN, 1, 0, 0, 1 |

Switch cases: own+0x1bf = 0 → 18 releases (part 1), then part 2; own+0x1bf = 1 and image 0x17d7ad8 = 1 → the same
18 releases; W+0x1fb8 = 0 → 8 releases (part 2). The render-settings pointer is whatever `u3x_rp_rs` returns at the
time; if it changes between two runs, all field addresses follow it.

## 7. Edge cases (summary)

* Unit vector: too short, zero, −0, NaN lane 0..2 → fallback copied; NaN only in lane 3 → normal result; huge or
  infinite lanes → not specified.
* Look-at: zero dir and up → all fallbacks (example in 6.4); NaN in dir → Z falls back; parallel along an axis → X
  falls back.
* Blend: dot below 0 → q1 negated; dot ≥ 0.999 or NaN → linear; NaN lane → NaN in that output lane.
* Frames: no body bound → the parent block is used as it is.
* Render: owner off / debug on / depth of field off → releases; g0 ≤ 0 or NaN as in 6.9.

## 8. Build constraints

From the header of `u3x_fixes.cpp`: "every function in .text.ext (U3X_FN), every constant in .rodata.ext (U3X_RO),
every variable in .bss.u3ext.x3x (U3X_BSS); no string literals outside U3X_RO arrays; no floats (the helper is built
without SSE: float maths through the f_* helpers ...); entry points extern "C"."
From `CONVENTIONS.h`: flags `--target=x86_64-unknown-elf -std=c++20 -O2 -ffreestanding -fno-builtin -fPIC
-fvisibility=hidden -mno-red-zone -mno-sse -fno-stack-protector -fno-exceptions -fno-rtti -fno-jump-tables
-nostdlibinc`; no library; no float/double passed or returned by value between non-inlined functions; no static tables
of game values.

So:
* Handle floats as `uint32_t` bit patterns with the `f_*` tools. Write constants as integer patterns (`constexpr
  uint32_t`), never float literals (they would land in a constant section outside the helper's regions).
* Functions that are not inlined carry `U3X_FN`; small helpers may be `[[gnu::always_inline]] inline`. Constant
  arrays, if any, are `U3X_RO`. This group needs no variables with static storage.
* No `float` / `double` variables, parameters or literals in the code. The x87 helpers of the header return a
  `float`; use them, if at all, only inside an always-inline helper whose inputs and outputs are bit patterns.
* No string literals, no logging.
* No libm: build sine / arc cosine / power yourself (polynomials, range reduction, square root from `f_root`, ...).
  A few lines of inline assembly are allowed where an instruction the tools lack is wanted (the x87 helpers in the
  header show the style); keep it to a minimum and make it portable across Windows/Linux builds of the helper (it is
  plain x86-64 code, no OS calls).
* No heap, no exceptions, no RTTI. Clear C++20.
