# Film cameras: follow camera, death look and scope HUD of the film player

The code: `../reimpl2/film_cameras/redone.cpp`, written from this text only. Section 10 describes the functions of
the group that stayed as they were.

Behaviour description: what the code must achieve, not how.

## 1. Purpose

When a saved film (a recorded multiplayer match) is played back, the viewer can follow one player. Once per frame
the film player decides what the camera looks at: the followed player's own view (camera mode 0) or an orbit
camera around that player (other modes). This group provides four pieces of that:

- `u3x_rp_cam_target`: the per-frame step. It picks the followed player, builds the view frame the camera should use
  (the player's own view, or a point 3 m behind the player's body when only the body is left), turns that frame
  toward the place of death a few seconds after the player died, hands it to the existing camera step, and runs the
  scope HUD. With nobody followed it only feeds the Cinema camera its slider values.
- `u3x_rp_follow_set`: (re)configures an orbit ("Follow") camera from the current camera locator and the sliders.
- `u3x_rp_death_look`: the gradual turn toward the place of death.
- `u3x_rp_scope_hud`: shows the followed player's weapon HUD and fades the scope overlay in as the view zooms.

Everything here is local to the viewer's machine: no value of this group is sent to another console or PC.

## 2. What the new code must provide

All of it goes into the helper's C++ part (appended to `u3x_fixes.cpp`) under the rules of the shared conventions
header (`reimpl2/CONVENTIONS.h`).

| Name | Signature | Linkage | Called by |
|---|---|---|---|
| `u3x_rp_cam_target` | `void u3x_rp_cam_target(uintptr_t base, uint8_t *own)` | `extern "C"`, `U3X_FN` | The C part's wrapper `u3h_rp_cam_target`, once per film frame. |
| `u3x_rp_follow_set` | `void u3x_rp_follow_set(uintptr_t base, uint8_t *cam, const uint8_t *target)` | `extern "C"`, `U3X_FN` | The existing `u3x_rp_follow_cam` (section 4). |
| `u3x_rp_death_look` | `void u3x_rp_death_look(uintptr_t base, uint8_t *frame, const uint8_t *tracker)` | `extern "C"`, `U3X_FN` | `u3x_rp_cam_target` only. |
| `u3x_rp_scope_hud` | `void u3x_rp_scope_hud(uintptr_t base, uint8_t *player, uint32_t fov_bits)` | `extern "C"`, `U3X_FN` | `u3x_rp_cam_target` only. |

All four names appear in the helper's symbol profile, so keep each as its own `extern "C"` function with exactly this
name and signature, even the two that only `u3x_rp_cam_target` calls. Internal helpers, namespaces and constant
names are free (no internal symbol of this group is referenced from outside).

Parameters:
- `base`: load address of the game image; every game address below is `base + offset`.
- `own`: the film player's owner object (section 5.2).
- `cam`: a Follow camera object (section 5.3). `target`: the object the camera follows (player or body), or null.
- `frame`: a bound frame (section 5.1), 16-byte aligned, read and written.
- `tracker`: the followed player's tracker (section 5.4).
- `player`: the followed player object. `fov_bits`: the view's field of view in degrees, as a 32-bit float pattern.

No float is passed or returned by value anywhere (helper build rule). Floats are 32-bit patterns in `uint32_t` or
arrays of 4-byte lanes in memory.

## 3. Build constraints (from CONVENTIONS.h and the head of u3x_fixes.cpp)

- Flags: `-ffreestanding -fno-builtin -mno-sse -O2`, no library, no exceptions, no RTTI, no jump tables.
- Every function `U3X_FN`; every constant table `U3X_RO`; no string literals outside `U3X_RO` arrays; no static
  tables of game values. Small float constants can be `constexpr uint32_t` patterns.
- Float maths only through the pattern helpers of CONVENTIONS.h: `f_add`, `f_sub`, `f_mul`, `f_div`, `f_root`,
  `f_madd`, `f_from_int`, `f_to_int`, `f_less` (a < b, false with a NaN). There is no "less or equal", no select and no
  field-write helper there: write your own small inline ones (inline asm in the same style, or compare via `f_less`
  with swapped operands) if you need them.
- Game functions: `game_call<Result>(base + offset, args...)`. Game data: `at<Type>(base + offset)`, fields with
  `rd<Type>(pointer, offset)`.

## 4. Existing project functions the new code may call

Declare them `extern "C"` exactly as below (these are the declarations the helper already uses; a different
parameter type would clash inside the one translation unit).

```
uint8_t *u3x_rp_h(const uint8_t *handle);
uint8_t *u3x_rp_trk(uintptr_t base, uint32_t index);
int u3x_rp_dead(const uint8_t *tracker);
void u3x_rp_send(uintptr_t base, uint32_t message, uint8_t *target);
void u3x_frame_identity(uint8_t *frame);
void u3x_frame_parent(uintptr_t base, uint8_t *frame);
void u3x_rp_hud_flag(uintptr_t base, uint32_t flag);
void u3x_rp_hud_fade(uintptr_t base, uint32_t a, uint32_t b, uint32_t c, uint32_t i, uint8_t by);
void u3x_rp_hud_weapon(uintptr_t base, const uint8_t *w);
int u3x_rp_isa(uintptr_t base, uint8_t *obj, uint32_t hash);
void u3x_rp_axis_x(const float *q, float *out);
void u3x_rp_axis_z(const float *q, float *out);
void u3x_rp_unit_or(const float *v, const float *fallback, float *out);
void u3x_rp_look_at(const float *dir, const float *up, float *out);
void u3x_rp_slerp(const float *q0, const float *q1, uint32_t t_bits, float *out);
void u3x_rp_frame_world(uintptr_t base, uint8_t *frame, float *out);
void u3x_rp_frame_local_pos(uint8_t *frame, const float *p);
void u3x_rp_frame_local_rot(uint8_t *frame, const float *q);
void u3x_rp_follow_cam(uintptr_t base, uint8_t *own, uint8_t *target, uint8_t *frame, uint32_t fov_bits, int ok);
```

What they do (`u3x_rp_follow_cam` is described in section 10, the others belong to other groups):

| Function | Role |
|---|---|
| `u3x_rp_h(handle)` | Resolves a 12-byte object handle (u64 slot pointer, u32 id at +8) to the object, or null when it is gone. |
| `u3x_rp_trk(base, i)` | Tracker number `i` (0..9) of the net game, or null when there is no net game. |
| `u3x_rp_dead(tracker)` | Non-zero when that tracker's player is dead. |
| `u3x_rp_isa(base, obj, hash)` | Non-zero when the object's class is the class with that name hash or derives from it. |
| `u3x_rp_send(base, msg, target)` | Sends the game message `msg` (no arguments) to the object `target`. |
| `u3x_frame_identity(frame)` | Makes `frame` an unbound identity frame (no rigid body; position 0, rotation identity). |
| `u3x_frame_parent(base, frame)` | Refreshes the frame's parent part from the rigid body it is bound to (nothing when unbound). |
| `u3x_rp_frame_world(base, frame, out)` | Refreshes the parent, then writes the frame's world location: 4-lane position, then 4-lane rotation quaternion (x y z w) = 8 floats. |
| `u3x_rp_frame_local_pos(frame, p)` | Sets the frame's local position so that its world position is `p` (4 lanes), using the parent part as it is now. |
| `u3x_rp_frame_local_rot(frame, q)` | Sets the frame's local rotation so that its world rotation is `q`, using the parent part as it is now. |
| `u3x_rp_axis_x(q, out)`, `u3x_rp_axis_z(q, out)` | The rotated x / z unit axis of quaternion `q` in lanes 0..2; lane 3 is a by-product (it repeats lane 1). |
| `u3x_rp_unit_or(v, fallback, out)` | `v` scaled to length 1 (length from lanes 0..2, all 4 lanes scaled), or `fallback` copied when the squared length is at most 1e-30. |
| `u3x_rp_look_at(dir, up, out)` | The rotation quaternion whose z axis points along `dir` and whose y axis leans toward `up`. |
| `u3x_rp_slerp(q0, q1, t, out)` | Spherical blend from `q0` (t = 0) to `q1` (t = 1) the shorter way; `t` as a float pattern; result not normalised. |
| `u3x_rp_hud_weapon(base, w)` | Shows weapon `w` on the film HUD. |
| `u3x_rp_hud_flag(base, f)` | Sets HUD flag `f` (8 = weapon HUD, 0x40 = scope HUD) and shows the elements carrying it. |
| `u3x_rp_hud_fade(base, a, b, c, i, by)` | Sets the film HUD fade (five values; `a` = opacity pattern). |
| `u3x_rp_follow_cam(base, own, target, frame, fov_bits, ok)` | The camera step: in camera mode 0 it spawns / places a Fixed camera at the frame's world location with `fov_bits` (spawn only when `ok`); in other modes it spawns a Follow camera or calls `u3x_rp_follow_set` on it. Never pass a null `target`. |

Game functions:

| Offset / place | Arguments | Result | Meaning |
|---|---|---|---|
| 0x685b80 | `player + 0x400`, `frame` (in/out), pointer to a float pattern (in/out) | `uint8_t`, non-zero = success | The player's own view: fills the frame and the field of view. It may change both also when it fails. |
| player vtable slot at byte offset 0x3d8 (vtable pointer = u64 at player +0) | `player` | weapon object or null | GetWeapon. |
| 0xd436b0 | `weapon` | scope record or null | The weapon's scope settings. |

## 5. Records and globals

### 5.1 Bound frame (0x60 bytes, 16-byte aligned)

+0x00 and +0x04: "unbound" marker words; +0x08 rigid-body handle slot, +0x10 u32 id; +0x20 parent position
(4 floats), +0x30 parent rotation (4 floats); +0x40 local position (4 floats), +0x50 local rotation (4 floats).
Only the helpers of section 4 interpret it; this group copies, passes and changes frames through them.

### 5.2 Owner (film player) `own`

| Offset | Type | Meaning |
|---|---|---|
| +0x198 | u32 float pattern | "no view" value: 0.0 (0) or 1.0 (0x3f800000). |
| +0x19c | u32 float pattern | Set to 1.0 when the view is lost; never cleared by this group. |
| +0x1a0 | handle (u64 + u32 at +0x1a8) | The film camera. |
| +0x1b0 | u8 | Non-zero = a player is followed. |
| +0x1b8 | u32 | Followed selection; the tracker index is this value modulo 10 (unsigned). |

### 5.3 Camera objects

| Offset | Type | Meaning |
|---|---|---|
| +0xb0 | u64 | Target handle, slot pointer. |
| +0xb8 | u32 | Target handle, id. |
| +0xc8 | u8 | Flags; only bit value 2 is touched here. |
| +0x1a8 | u32 | Follow: cleared. |
| +0x1ac | 3 floats | Follow: anchor position. |
| +0x1b8 | 3 floats | Follow: anchor direction. |
| +0x1c4 / +0x1c8 / +0x1cc | 3 floats | Follow: flat direction (x, y, z). |
| +0x1d0 | u32 | Follow: cleared. |
| +0x1d4 | float | Follow / Cinema: distance. |
| +0x1e0 | 8 floats | Follow: location (position +0x1e0, rotation +0x1f0). |
| +0x210 | float | Follow: 6.0. |
| +0x214 | float | Follow / Cinema: field of view. |
| +0x218 | u8 | Cinema: follow flag. |
| +0x224 | u8 | Follow: follow flag. |

Class name hashes: Cinema camera 0xb1f56f8c.

### 5.4 Tracker (one of ten, 0x9c0 bytes)

+0x00 position (4 floats; lanes 0..2 used here), +0x10 handle of the player object, +0x20 handle of the player's
body (left after death), +0xe1 player name (C string, shorter than 32 bytes including its zero),
+0x39c int32 death time in clock-7 ticks.

### 5.5 Player, body, weapon scope

- Any object: +0x70 u64 and +0x7c u32 = its own handle (slot pointer, id).
- Player: +0x00 vtable pointer; +0x400 the sub-object for the view function.
- Body: +0xb0 its bound frame (0x60 bytes).
- Scope record: +0x68 float `S` (the scope's field of view); +0x70 float `N` (a second field-of-view value; the
  name "near" used below is only a label); +0x144 u32 kind id; +0x148 u32 second kind id; +0x184 u32 flag
  (non-zero forces the zoomed case, see 6.4).
  Kind ids: A = 0x84713f65, B = 0x63b89c77.

### 5.6 Globals (image offsets)

| Offset | Type | Meaning |
|---|---|---|
| 0x17c5a10 | int32 | Camera mode: 0 = the followed player's own view; other values = orbit / free camera. |
| 0x17c5a14 | char[0x20] | Name of the followed player (C string; film writer field). |
| 0x17c5a34 | int32 | Followed index. |
| 0x17c5b54 | float | Field-of-view slider. |
| 0x17c5b58 | float | Distance slider. |
| 0x17c5b5c | int32 | Follow flag (non-zero = on). |
| 0x17cb3d0 | pointer | Current tracker (null = none). |
| 0x17b4a68 | u64 | Only tested for zero. |
| 0x17b4ca4 | int32 | Clock 7, in ticks of 1/300 s. |
| 0x16ea550 | 8 floats | Camera locator: position (4 floats), rotation quaternion (4 floats, +0x10). |
| 0x16ea7c0 | 3 floats | Camera locator direction vector. |

Message id: 0xd8a6f55a ("zoomed"), sent to the player.

## 6. Rules

### 6.1 Slider values

- Field of view from the slider: `fovslider * 10 + 75` (degrees).
- Follow camera distance: a quarter of `distslider * 10`, i.e. `distslider * 2.5`.
- Cinema camera distance: `distslider * 10`.
- Follow flag byte: 1 when the int32 at 0x17c5b5c is non-zero, else 0.

### 6.2 `u3x_rp_follow_set(base, cam, target)`

Afterwards the camera holds:

| Field | Value |
|---|---|
| +0xb0 / +0xb8 | `target`'s own handle (its u64 +0x70 and u32 +0x7c); both 0 when `target` is null. |
| +0x1a8, +0x1d0 | 0. |
| +0x1ac..+0x1b7 | Locator position x, y, z (the first 3 floats at 0x16ea550), copied. |
| +0x1b8..+0x1c3 | The 3 floats at 0x16ea7c0, each negated. |
| +0x1e0..+0x1ff | The 32 bytes of the locator at 0x16ea550, copied. |
| +0xc8 | Bit value 2 set; other bits unchanged. |
| +0x210 | 6.0 (0x40c00000). |
| +0x214 | Slider field of view (6.1). |
| +0x1d4 | Follow distance (6.1). |
| +0x224 | Follow flag byte (6.1). |
| +0x1c4 / +0x1c8 / +0x1cc | The flat direction, below. |

Flat direction (a horizontal unit vector telling which way the locator faces sideways), from the locator rotation
`q` (the 4 floats at 0x16ea550 + 0x10):
- `h` = the x axis of `q` with its height (y) set to 0.
- When the length of `h` is below 0.01 (the x axis is nearly vertical), `h` = up x (z axis of `q`), that is
  (z axis.z, 0, -z axis.x).
- When the length of `h` is above 2^-63, `h` is scaled to length 1; otherwise `h` is stored as it is (a zero vector
  stays zero).
- Stored: +0x1c4 = h.x, +0x1c8 = 0.0, +0x1cc = h.z.

No other camera field changes. No game function is called.

### 6.3 `u3x_rp_death_look(base, frame, tracker)`

The frame's world rotation becomes a blend between its current world rotation and the rotation that looks at the
place of death:

- Look rotation: `u3x_rp_look_at(d, (0, 1, 0, 0))` where `d` is the unit vector from the frame's world position to the
  tracker position (+0x00), or (0, 0, 1, 0) when the two points coincide (squared distance at most 1e-30;
  `u3x_rp_unit_or` with that fallback gives exactly this). Lane 3 of the positions plays no part.
- Blend factor `t`: elapsed = (int32 at 0x17b4ca4) - (int32 at tracker +0x39c) as a wrapping 32-bit signed
  difference; `t = clamp((elapsed - 900) / 150, 0, 1)`. So the turn starts 3 s after the death and is complete
  0.5 s later; a negative elapsed time gives 0.
- New world rotation: `u3x_rp_slerp(current world rotation, look rotation, t)`.
- It is applied in every case (also for t = 0): refresh the parent with `u3x_frame_parent`, then
  `u3x_rp_frame_local_rot(frame, new rotation)`. The frame's local position is not changed. Nothing else is written
  and no game function is called.

### 6.4 `u3x_rp_scope_hud(base, player, fov_bits)`

Let `F` = the float of `fov_bits`, `S` and `N` from the scope record, `L = S - 5`.

No weapon (GetWeapon gives null) or no scope record (0xd436b0 gives null): nothing happens. Otherwise the calls
made depend on three conditions (defined below the table):

| Zoomed? | F above S? | k above 0.15? | Calls made, in this order |
|---|---|---|---|
| no | yes | (not used) | none |
| no | no | (not used) | `hud_weapon(weapon)`, `hud_flag(8)`, `hud_fade(1.0, 0, 1.0, 1, 0)` |
| yes | no | yes | `send(0xd8a6f55a, player)`, `hud_weapon(weapon)`, `hud_flag(scope flag)`, `hud_fade(k, 0, 1.0, 1, 0)` |
| yes | no | no | `hud_weapon(weapon)`, `hud_flag(scope flag)`, `hud_fade(k, 0, 1.0, 1, 0)` |
| yes | yes | yes | `send(0xd8a6f55a, player)`, `hud_weapon(weapon)`, `hud_fade(k, 0, 1.0, 1, 0)` |
| yes | yes | no | `hud_weapon(weapon)`, `hud_fade(k, 0, 1.0, 1, 0)` |

- Zoomed: the kind id (+0x144) is A and either (F is not above L and N is above -1.0) or +0x184 is non-zero. With
  any other kind id there is never a zoom. "F is not above L" also holds for a NaN F; "N above -1.0" is false for a
  NaN N.
- Zoom fraction (only when zoomed): `z = clamp((F - N) / (L - N), 0, 1)`, where a quotient that is not a number
  counts as 0, plus infinity as 1 and minus infinity as 0 (so with L = N: F below or equal to N gives z = 0, F above
  N gives z = 1). Fade `k = 1 - z`.
- Scope flag: 0x40 when the second kind id (+0x148) is A or B, else 8.
- The order within each row is required (the game may depend on it): the message
  (if any), then the weapon call, then the flag call (if any), then the fade call.

`hud_fade` arguments are patterns: 1.0 = 0x3f800000; the fourth argument is the integer 1, the fifth the byte 0.

### 6.5 `u3x_rp_cam_target(base, own)`

Let `sel` = (u32 at own +0x1b8) modulo 10.

The stores of cases A, B1 and B3 (and those common to case B) are given as end-state tables, sorted by address (own
fields, then image globals, then camera fields). Within a case, the order of the stores in its tables is free; the
"Order of effects" block at the end of this section holds the only order rules for these stores. The order of the
calls stated in each case is kept as written.

Case A, nobody followed (own +0x1b0 is 0). Afterwards:

| Field | Value |
|---|---|
| own +0x198 | 0.0 |
| followed name (0x17c5a14) | empty: only its first byte is set to 0; the rest of the field keeps its bytes |
| current tracker (0x17cb3d0) | null |

When the camera handle own +0x1a0 resolves and the camera is-a Cinema camera (0xb1f56f8c), the camera also holds:

| Camera field | Value |
|---|---|
| +0xc8 | bit value 2 set when the u64 at 0x17b4a68 is zero, cleared otherwise; other bits unchanged |
| +0x1d4 | Cinema distance (6.1) |
| +0x214 | slider field of view (6.1) |
| +0x218 | follow flag byte (6.1) |

Nothing else: own +0x19c, the followed index and every other field keep their values; no game call.

Case B, somebody followed:
- No tracker (`u3x_rp_trk(base, sel)` is null): nothing at all is written.
- Otherwise, in every sub-case below, these stores are made as well:

| Field | Value |
|---|---|
| followed name (0x17c5a14) | a copy of the tracker name (+0xe1) including its zero |
| followed index (0x17c5a34) | `sel` |

B1, the player object exists (handle tracker +0x10):
- The view: a local frame made identity with `u3x_frame_identity` and a field of view of 75.0 (0x42960000) are given
  to game function 0x685b80. Whatever the call leaves in the frame and the field of view is used below, also when it
  fails.
- Stores (Success / Failure = the result of the view call; the current tracker is written before that call, see
  "Order of effects"):

| Field | Success | Failure |
|---|---|---|
| own +0x198 | 0.0 | 1.0 |
| own +0x19c | not written | 1.0 |
| current tracker (0x17cb3d0) | the tracker | the tracker |

- Death look: on success, when the tracker's player is dead (`u3x_rp_dead`), the death look (6.3) is applied to the
  frame. On failure there is no death look.
- `u3x_rp_follow_cam(base, own, player, frame, field of view, success ? 1 : 0)` is called once; after it, when the
  camera mode (0x17c5a10) is 0, `u3x_rp_scope_hud(base, player, field of view)`.

B2, no player object, but a body (handle tracker +0x20):
- Current tracker = the tracker.
- A local frame = a copy of the body's 0x60-byte frame (body +0xb0), binding included.
- The frame is moved 3 m backwards along its own view direction: its new world position, as a 4-lane vector, is its
  world position (4 lanes, from `u3x_rp_frame_world`) minus 3 times the z axis of its world rotation (4 lanes, from
  `u3x_rp_axis_z`). It is applied with `u3x_frame_parent`, then `u3x_rp_frame_local_pos`. The rotation is unchanged.
- own +0x198 = 0.0.
- When the tracker's player is dead, the death look (6.3) is applied to the moved frame.
- Then `u3x_rp_follow_cam(base, own, body, frame, 75.0, 1)`. No scope HUD.

B3, neither player nor body. Afterwards (besides the Case B name and index):

| Field | Value |
|---|---|
| own +0x198 | 1.0 |
| own +0x19c | 1.0 |
| current tracker (0x17cb3d0) | null |

Nothing else.

Order of effects:
- The current tracker, the followed name and the followed index are written before the first game or helper call
  of the branch (in B1 before the view call 0x685b80, which may read the current tracker). The own +0x198 / +0x19c
  values are written before `u3x_rp_follow_cam` is called (conservative: the camera code may read them).
- The frame is complete (view call or body copy and move, then the death look) before `u3x_rp_follow_cam`; the scope
  HUD comes after it.
- Any other order of stores is free.

## 7. Exactness and tolerance

Bit-exact floats are not observable: every value of this group only steers the viewer's own film camera and HUD fade;
none is sent to another machine or recomputed by a peer. The last bits have changed before (another precision of the
steps in between) with the same camera behaviour and calls. So:

- Copies are exact: handles, the locator copies (+0x1ac, +0x1e0), flags, bytes, integers, the 0.0 / 1.0 / 6.0 / 75.0
  constants, the frame bytes copied from the body, the name, and all call arguments that are not computed floats.
- The negated direction (+0x1b8) is exact up to the sign of a zero.
- Computed floats are compared with a tolerance of 1e-5 times max(1, |expected value|), per lane: slider fields of
  view and distances, the flat direction, the blend factor, the fade `k`, quaternion lanes, and positions (for
  positions use max(1, largest |coordinate| of the inputs) as the scale).
- Branches on a float threshold (length 0.01, length 2^-63, k above 0.15, F against L and S, N against -1.0) are not
  judged for inputs whose compared values lie within that tolerance of the threshold but are not equal to it; either
  outcome is accepted there. Exact equality is decided by the rule as worded ("not above" includes equal, "above"
  excludes it), so the equality rows of sections 8 and 9 (F = L, F = S, N = -1, L = N with F = N) are pass/fail.
  Integer thresholds (ticks, ids, flags) are exact.
- NaN and infinite inputs: only the outcomes stated as rules in section 6 are required; NaN payloads and signs of
  NaN results are free.

## 8. Edge cases

| Input | Result |
|---|---|
| `follow_set` with null target | +0xb0 and +0xb8 become 0; all other fields as usual. |
| Flat direction: locator x axis exactly vertical | Fallback from the z axis; e.g. a quarter turn about z gives (1, 0, 0). |
| Flat direction: degenerate rotation where both candidates are (near) zero | The short vector is stored unscaled (e.g. (0, 0, 0)). |
| Death look at the place of death (distance 0) | Look direction +z (0, 0, 1). |
| Death look, elapsed negative or the wrapped difference negative | t = 0 (rotation unchanged in world, local rotation rewritten). |
| Scope: L = N, F = N | z = 0, k = 1: message sent, fade 1.0. |
| Scope: L = N, F above N with +0x184 set | z = 1, k = 0: no message, fade 0.0. |
| Scope: kind id not A, F above S | Nothing. |
| `cam_target`: selection 0xffffffff | Tracker index 5. |
| `cam_target`: tracker name empty | Followed name becomes empty. |
| `cam_target`: nobody followed, camera of another class (e.g. a Follow camera) or no camera | Only the three resets of case A. |
| `cam_target`: view call fails but writes a frame and field of view | Those are passed to `u3x_rp_follow_cam` with ok = 0, and (mode 0) to the scope HUD. |

## 9. Examples

Stand-ins take the place of the game's functions. "H" = 0.70710677 (0x3f3504f3). Quaternions are (x, y, z, w).

### 9.1 `u3x_rp_follow_set`

Locator position (100, 2, -50, 1), direction vector (1, -2, 0), camera +0xc8 = 0x81 before. Target handle
(0x1122334455667788, 0x99).

| Locator rotation | fov slider | dist slider | flag | target | +0x214 | +0x1d4 | +0x224 | Flat direction (+0x1c4, +0x1c8, +0x1cc) |
|---|---|---|---|---|---|---|---|---|
| (0, 0, 0, 1) | 0.5 | 0.4 | 1 | yes | 80 | 1.0 | 1 | (1, 0, 0) |
| (0, H, 0, H) (yaw 90) | 0 | 2 | 0 | null | 75 | 5.0 | 0 | (0, 0, -1) |
| (0, 0, 0.38268343, 0.92387953) (roll 45) | -2.5 | 0.35 | 7 | yes | 50 | 0.875 | 1 | (1, 0, 0) |
| (0, 0, H, H) (roll 90: x axis vertical) | 1 | 1 | 0 | yes | 85 | 2.5 | 0 | (1, 0, 0) (fallback) |
| (0.5, 0.5, 0.5, 0.5) | 1 | 1 | 0 | yes | 85 | 2.5 | 0 | (0, 0, -1) (fallback) |
| (0.16773126, 0.2392983, -0.04147078, 0.95533649) (yaw 30, pitch 20) | 1 | 1 | 0 | yes | 85 | 2.5 | 0 | (0.88205594, 0, -0.47114494) |
| (0.5, 0.5, 0.49, 0.51) (x axis nearly vertical, flat length about 0.028: no fallback) | 1 | 1 | 0 | yes | 85 | 2.5 | 0 | (0.70354402, 0, -0.71065170) |
| (0, 0, 0, 0) | 1 | 1 | 0 | yes | 85 | 2.5 | 0 | (1, 0, 0) |

In every row: +0xb0/+0xb8 = the target handle (zeros for null), +0x1a8 = 0, +0x1d0 = 0, +0x1ac = (100, 2, -50),
+0x1b8 = (-1, 2, -0.0), +0x1e0..+0x1ff = the locator bytes, +0xc8 = 0x83, +0x210 = 6.0.

### 9.2 `u3x_rp_death_look`

Unbound identity frame at the origin unless stated (parent identity, local position 0); clock - death time =
elapsed. Result = the frame's local rotation afterwards (parent rotation identity, so it equals the world rotation).

| Tracker position | Elapsed (ticks) | Frame before | Local rotation after |
|---|---|---|---|
| (0, 0, 10) | 975 | identity | (0, 0, 0, 1) |
| (10, 0, 0) | 0 | identity | (0, 0, 0, 1) |
| (10, 0, 0) | -50 | identity | (0, 0, 0, 1) |
| (10, 0, 0) | 900 | identity | (0, 0, 0, 1) |
| (10, 0, 0) | 975 | identity | (0, 0.38268343, 0, 0.92387950) |
| (10, 0, 0) | 1000 | identity | (0, 0.50000018, 0, 0.86602527) |
| (10, 0, 0) | 1040 (clock 0x80000400, death 0x7ffffff0: wrapped) | identity | (0, 0.66913062, 0, 0.74314475) |
| (10, 0, 0) | -1 (clock 0x7fffffff, death 0x80000000: wrapped) | identity | (0, 0, 0, 1) |
| (10, 0, 0) | 1050 | identity | (0, H, 0, H) |
| (10, 0, 0) | 100000 | identity | (0, H, 0, H) |
| (0, 0, -10) | 1050 | identity | (0, 1, 0, 0) |
| (0, 10, 0) | 1050 | identity | (-H, 0, 0, H) |
| (3, 4, -5) | 1050 | identity | (-0.07904544, 0.92049187, 0.28537914, 0.25496146) |
| (0, 0, 0) (same point) | 1050 | local rotation (0, H, 0, H) | (0, 0, 0, 1) |
| (15, 2, 5) | 1100 | local position (5, 2, 5) | (0, H, 0, H); local position stays (5, 2, 5) |
| (10, 0, 0) | 1050 | parent rotation (0, H, 0, H), local identity | (0, 0, 0, 1) (world rotation already looks at +x) |
| (1, 0, -10) | 1100 | bound: parent refreshed to position (1, 0, 0), rotation (0, H, 0, H); local identity | (0, H, 0, H) (world rotation (0, 1, 0, 0)) |

### 9.3 `u3x_rp_scope_hud`

Scope S = 40, N = 10 (so L = 35), kind ids A / A, +0x184 = 0 unless stated. Calls in order.

| Case | Calls |
|---|---|
| No weapon, or no scope record | none |
| F = 75 | none |
| F = 38 (between L and S) | weapon, flag 8, fade(1.0) |
| F = 30 | send(0xd8a6f55a), weapon, flag 0x40, fade(0.2) |
| F = 30, second kind B | send, weapon, flag 0x40, fade(0.2) |
| F = 30, second kind other (0x1234) | send, weapon, flag 8, fade(0.2) |
| F = 33 | weapon, flag 0x40, fade(0.08) |
| F = 10 | send, weapon, flag 0x40, fade(1.0) |
| F = 5 | send, weapon, flag 0x40, fade(1.0) |
| F = 35 (= L) | weapon, flag 0x40, fade(0.0) |
| F = 50, +0x184 set | weapon, fade(0.0) |
| F = 38, +0x184 set | weapon, flag 0x40, fade(0.0) |
| F = 40 (= S), +0x184 set | weapon, flag 0x40, fade(0.0) |
| N = -1, F = 30 | weapon, flag 8, fade(1.0) |
| N = -1, F = 30, +0x184 set | weapon, flag 0x40, fade(0.13888890) |
| kind id 0x5555, F = 38, +0x184 set | weapon, flag 8, fade(1.0) |
| kind id 0x5555, F = 41 | none |
| S = 15, N = 10 (L = N = 10), F = 10 | send, weapon, flag 0x40, fade(1.0) |
| S = 15, N = 10, F = 12, +0x184 set | weapon, flag 0x40, fade(0.0) |

Every fade call here is `hud_fade(k, 0, 0x3f800000, 1, 0)`; every send goes to `player`.

### 9.4 `u3x_rp_cam_target`

Start values in these examples: own +0x198 = 0x11111111, +0x19c = 0x22222222, current tracker = a marker value,
followed name "OLDNAME", followed index -1, sliders 0.5 / 0.4, follow flag 3, camera mode 0. Tracker 3 has the name
"Drake_77". The view function, when it writes, writes local position (10, 1.5, -4, 0), local rotation (0, H, 0, H)
and field of view 55. "fc(...)" = the `u3x_rp_follow_cam` call with (target, field of view, ok, frame world position,
frame world rotation).

| Case | Result |
|---|---|
| A, no camera | +0x198 = 0, current tracker null, name "", index -1, +0x19c unchanged. No calls. |
| A, Cinema camera with +0xc8 = 0x81, u64 0x17b4a68 = 0 | As above, camera +0xc8 = 0x83, +0x214 = 80, +0x218 = 1, +0x1d4 = 4.0, +0x224 unchanged. |
| A, Cinema camera +0xc8 = 0x83, u64 = 5, sliders -2.5 / 0.35, flag 0 | Camera +0xc8 = 0x81, +0x214 = 50, +0x218 = 0, +0x1d4 = 3.5. |
| B, selection 23, tracker 3 missing | Nothing written (marker, "OLDNAME", -1, 0x11111111, 0x22222222 remain). No calls. |
| B1, selection 13, view succeeds, alive, mode 0, player without weapon | View called with an identity frame and 75.0. fc(player, 55, 1, (10, 1.5, -4, 0), (0, H, 0, H)). +0x198 = 0, +0x19c unchanged, current tracker = tracker 3, name "Drake_77", index 3. |
| B1, view fails and writes nothing, mode 0, scope S 40 | fc(player, 75, 0, (0, 0, 0, 0), (0, 0, 0, 1)). +0x198 = +0x19c = 1.0. Scope HUD runs (here no call: F 75 > S). |
| B1, view fails but writes the frame and 30, mode 0, scope S 40 N 10 kind A / 0 | fc(player, 30, 0, (10, 1.5, -4, 0), (0, H, 0, H)); then send, weapon, flag 8, fade(0.2). +0x198 = +0x19c = 1.0. |
| B1, view succeeds, player dead 1050 ticks ago at (10, 1.5, 6) | fc(player, 55, 1, (10, 1.5, -4, 0), (0, 0, 0, 1)). |
| B1, mode 2 | fc(player, 55, 1, (10, 1.5, -4, 0), (0, H, 0, H)); no scope HUD. |
| B2, body frame unbound, local position (10, 0, 5, 0), rotation (0, H, 0, H), alive | fc(body, 75, 1, (7, 0, 5, 0), (0, H, 0, H)). +0x198 = 0, current tracker = tracker 3. No scope HUD. |
| B2, body position (10, 0, 5, 1), rotation (0, 0, H, H) | fc(body, 75, 1, (10, 0, 2, 1), (0, 0, H, H)). |
| B2, body position (10, 0, 5, 0), rotation (-0.25881905, 0, 0, 0.96592583) (z axis (0, 0.5, 0.866)) | fc(body, 75, 1, (10, -1.5, 2.4019240, -1.5), same rotation); the frame's local position lane 3 is -1.5. |
| B2, body (10, 0, 5) yaw 90, dead 1050 ticks ago at (7, 0, 15) | fc(body, 75, 1, (7, 0, 5, 0), (0, 0, 0, 1)). |
| B3, selection 0xffffffff, tracker 5 has neither | +0x198 = +0x19c = 1.0, current tracker null, name "Drake_77", index 5. No calls. |
| B3 with an empty tracker name | Name "", index 3. |

## 10. Kept functions

These functions of the group stayed as they were (`../reimpl2/film_cameras/part.cpp`). "The camera" = the object of the
owner's camera handle at +0x1a0 (`u3x_rp_h`); "place of a frame" = its world position and rotation
(`u3x_rp_frame_world`); the camera mode is the s32 at image 0x17c5a10.

- **`u3x_rp_follow_cam(base, own, target, frame, fov_bits, ok)`** keeps the camera of the current mode on the followed
  object.
  - Camera mode other than 0 (orbit): a Follow camera (class 0x54aee225) is set up again for the target (6.2); without a
    camera a new one is made (`u3x_camera_spawn` with camera type 0, no place). A camera of another class is left
    alone. Frame, field of view and ok play no part.
  - Camera mode 0 (the player's own view): without a camera, and only when ok is set, a new one of type 1 is made at the
    place of the frame with the field of view. Then a Fixed camera (class 0xb8ffda36) gets field of view, target and
    place, also when ok is 0.
- **`u3x_rp_fixed_set(base, cam, fov_bits, target, location)`** gives a Fixed camera its field of view (+0x210), its
  target handle (+0xb0; empty for no target) and its place (the bound frame at +0x1b0; game function 0x1196230 ends the
  change). While the target is a player (class 0xf2c86c22) whose tracker says he is dead, the camera stays where it is.
- **`u3x_rp_cam_mode12(base, st, own)`** runs once per film frame in camera modes 1 and 2. When the film clock (s32 at +0xc
  of the object the pointer at image 0x17c3580 names) reaches the time at `st`+0x18, the cameras are recorded again
  (`u3x_camera_rerecord`), next time 9 ticks later. In mode 1, and when the s32 at owner +0xa60 is set, the free camera
  moves the Cinema camera: a frame made from the camera locator (image 0x16ea550) goes through the game's free camera
  (0x7a3e30, state at owner +0x6c0), and a Cinema camera (exactly class 0xb1f56f8c) takes the frame's place
  (`u3x_camera_cinema_set`). Without a camera one of the type at image 0x17b30e8 is made first, field of view 75.
