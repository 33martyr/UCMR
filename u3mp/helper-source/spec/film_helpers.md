# film_helpers: float helpers, the call bridge, camera spawn, overrides, bookmarks (b003)

Group of the clean-room pipeline (reimpl2): the parts of work groups G01 and G02 that `film_maths.md` and
`film_cameras.md` do not cover. Old code: v7.212, `u3_lan_profiles.c` hand-written part (lines 5100 to 5456) and
`u3x_fixes.cpp` (lines 3812, 6080 to 6125, 18489, 18550 to 18649, 18955). Everything here is behaviour; nothing is
copied from the old statements.

Covered here:

| old name | where | what |
|---|---|---|
| `fbits`, `bitsf`, `rd_f`, `rp_fsel`, `kf`, `rp_sqrt` | C, inline one-liners | float helpers (4.1) |
| `rp_fcall` | C file, top-level assembly | call bridge for game functions with float register arguments (4.2) |
| `u3x_camera_spawn`, `u3x_camera_rerecord`, `u3x_camera_type` | C++ | camera spawn, camera re-record, the two rebuilt camera types (4.7) |
| `u3x_rp_hud_flag` | C++ | HUD flag with element stamping (4.8) |
| `u3x_rp_trk_by_id`, `u3x_rp_isa` | C++ | tracker by network id, class test (4.9) |
| `u3x_rp_send`, `u3x_ovr_blend`, `u3x_ovr_scale`, `u3x_ovr_byte` | C++ | message send and script-variable overrides through the bridge (4.10) |
| `u3x_bookmark_create` | C++ | film bookmark snapshot (4.11) |
| `rp_screenshot_step` | C++, file-private | screenshot request step (4.12) |

The power, the sine with the blend and the flat direction are not described here any more: see `film_maths.md` (6.5 blend, 6.9
power inside the render settings) and `film_cameras.md` (6.2 flat direction of the Follow camera). The free camera step of camera
modes 1 and 2 (`u3x_rp_cam_mode12`) is in section 10 of `film_cameras.md`.

## 1. Purpose and callers

All of this serves the film player (RePlaying state; PS3 1.19 f_279d6c, PS4 state vtable 0x167e180 slot 5), whose
per-frame function is `u3x_rp_update`.

| piece | called from | when |
|---|---|---|
| float one-liners | every float function of the film block (C); `kf`, `fbits`, `bitsf` also from other C sections (game time, colour and exposure code of other groups) | - |
| bridge `rp_fcall` | only through the export `u3h_rp_fcall`, from `u3x_camera_rerecord`, `u3x_rp_send`, `u3x_ovr_blend`, `u3x_ovr_scale`, `u3x_ovr_byte` | whenever a game function needs a float in xmm0 |
| `u3x_camera_spawn` | free camera step; follow / fixed camera step (`film_cameras.md` section 10); C wrapper `rp_cam_spawn` | no live camera yet |
| `u3x_camera_rerecord` | free camera step; C wrapper `rp_rerecord_cam` | every 9 clock ticks |
| `u3x_camera_type` | follow / fixed camera step; C wrapper `rp_camtype` | before a Follow / Fixed spawn |
| `u3x_rp_hud_flag` | scope HUD (`film_cameras.md` 6.4); C wrapper `rp_hud_flag` | flags 8 and 0x40 |
| `u3x_rp_trk_by_id` | Fixed setter (`film_cameras.md` section 10); C wrapper `rp_trk_by_id` | - |
| `u3x_rp_isa` | camera steps (C wrapper `rp_isa`); also the C code at line 3616 (class 0xa5a63e9b, another group) | - |
| `u3x_rp_send` | scope HUD (C wrapper `rp_send`); `u3x_rp_update` (play, pause, camera mode messages) | - |
| `u3x_ovr_blend` | render-variable function (C wrapper `ovr_blend`), up to 26 times per frame | - |
| `u3x_ovr_scale` | `u3x_rp_update` (play speed onto clocks 1 and 0), screenshot step | - |
| `u3x_ovr_byte` | `rp_rumble_off` in `u3x_rp_update` (`G03_film_playback.md`) | - |
| `u3x_bookmark_create` | `u3x_rp_update` | every 3000 clock ticks |
| screenshot step | `u3x_rp_update`, instead of the rest of the update | owner byte +0x1b2 non-zero |

## 2. Interface

No float is passed or returned by value. A "location" is 0x20 bytes: position x y z w, rotation quaternion x y z w
(8 floats). A "frame" is a 0x60-byte bound frame, 16-byte aligned.

Functions that keep their name and signature (they already are `extern "C"` entry points of the C++ part; the C
wrappers and the C++ callers stay as they are):

| function | parameters / result |
|---|---|
| `void u3x_camera_spawn(uintptr_t base, uint8_t *own, uint64_t type, uint32_t fov, const void *locator, const uint8_t *target)` | image base; owner; address of a camera type object; fov as a float pattern; a location or null; target object or null |
| `void u3x_camera_rerecord(uintptr_t base, uint8_t *own)` | base; owner |
| `uint64_t u3x_camera_type(uintptr_t base, int fixed)` | 0 = Follow, 1 = Fixed; returns the address of the type object |
| `void u3x_rp_hud_flag(uintptr_t base, uint32_t f)` | HUD flag value |
| `uint8_t *u3x_rp_trk_by_id(uintptr_t base, uint32_t id)` | network id; tracker or null |
| `int u3x_rp_isa(uintptr_t base, uint8_t *obj, uint32_t hash)` | object; class name hash; 1 or 0 |
| `void u3x_rp_send(uintptr_t base, uint32_t msg, uint8_t *target)` | message id; receiving object |
| `void u3x_ovr_blend(uintptr_t base, uint32_t t, uint8_t *addr, const void *val, int32_t frames, uint8_t *owner)` | blend weight as a float pattern; address of the variable; pointer to the 4-byte value; hold frames; owner key |
| `void u3x_ovr_scale(uintptr_t base, uint8_t *addr, const void *val)` | address of the variable; pointer to the 4-byte value |
| `void u3x_ovr_byte(uintptr_t base, uint32_t hash, uint8_t *addr, const uint8_t *val, int32_t frames, int32_t time)` | override id; address of the byte; pointer to the value byte; hold frames; time offset |
| `void u3x_bookmark_create(uintptr_t base, uint8_t *bm, int32_t t)` | a bookmark slot (0x30 bytes); the film clock time |
| `int rp_screenshot_step(uintptr_t base, uint8_t *st, uint8_t *own)` | file-private (anonymous namespace), called only by `u3x_rp_update`; returns 1 |

The float one-liners get no exported form (they take or return floats): the C++ part's `x87_bits`, `x87_float`,
`x87_const` and `rd<float>` are the same contracts as `fbits`, `bitsf`, `kf`, `rd_f`; SEL and the x87 square root
are stated in 4.1. The C one-liners stay in the C file as long as any C function still uses them.

`rp_fcall` and its export `uint64_t u3h_rp_fcall(uint64_t *r)` stay exactly as they are (section 7).

## 3. Game facts

All addresses are image offsets (add `base`). Calls use the System V x86-64 convention.

### 3.1 Game functions

| image | arguments | result | meaning |
|---|---|---|---|
| 0x101b530 | rdi = camera manager, rsi = pointer to a u64 holding the type object's address, rdx = pointer to a u64 0x0000000200000000 (two u32: 0, then 2), rcx = parameter block (below) | rax = the new camera object or null | camera manager "add camera" (PS3 f_81ee8c) |
| 0x6c1d60 | xmm0 = play speed (float), dil = camera mode (byte), sil = followed index (byte), rdx = frame | none | writes a camera record into the current record stream (PS3 1.10 f_2ec7c8) |
| 0xd94550 | edi = 0, rsi = C string, edx = 1 | eax = 32-bit name hash | the game's string hash |
| 0x7a3e30 | rdi = owner + 0x6c0 (free-camera controller), rsi = frame (in/out) | none | free camera controller playback (PS3 f_385ad4) |
| 0x1197380 | rdi = result block (0x20 bytes), rsi = 0, edx = message id, rcx = target object, r8, r9, [rsp], [rsp+8] = four argument blocks (0x18 bytes each) | ignored | send a message to an object (PS3 f_9555d0) |
| 0x12284e0 | xmm0 = blend weight (float), edi = override id, rsi = address of the variable, rdx = pointer to the value, ecx = value size in bytes, r8 = compare function, r9 = set function, [rsp] = owner key, [rsp+8] = 0 | rax = override object or null | add a script-variable override (PS3 f_9c28dc / f_9c3904) |
| 0x1228b20, 0x1228b30, 0x1228ca0, 0x12284c0, 0x12284d0 | never called here; their addresses are the compare / set arguments of 0x12284e0 | - | 4-byte compare, 4-byte blended set, 4-byte scaled set, 1-byte compare, 1-byte set |
| 0xd9e990 | rdi = size (u64), rsi = pointer to a 32-bit heap tag, rdx = alignment (u64) | rax = memory | the game allocator (PS3 f_7124e0) |
| 0x6b1b90 | edi = network id | none | bookmark snapshot, step 1 (PS3 f_2ebe58) |
| 0x6b1dc0 | none | none | step 2 (PS3 f_2ebce0) |
| 0x7427d0 | rdi = net manager (image 0x17cb060) | none | step 3 (PS3 f_3073a8) |
| 0x72e560 | rdi = net manager, esi = network id | none | step 4 (PS3 f_30a040) |

Only 0x6c1d60 and 0x12284e0 take a float in a register; 0x1197380 is called through the bridge too (with xmm0 to
xmm3 = 0 and al = 4), and that is kept.

### 3.2 Existing functions the new code uses

| function | contract |
|---|---|
| `uint64_t u3h_rp_fcall(uint64_t *r)` (C part) | the call bridge, 4.2 |
| `uint8_t *u3h_camera_manager(uintptr_t base)` (C part) | the screen-0 camera manager: the object of the handle at image 0x1d52b80; when there is none it raises the game's assert (handler at 0x1bf27b8, then interrupt 0x41) and returns null |
| `uint8_t *u3x_rp_h(const uint8_t *handle)` | a handle is {u64 pointer to an object slot, u32 id at +8}; returns the object in the slot when slot pointer, id and object are non-zero and the object's u32 at +0x7c equals the id, else null |
| `void u3x_frame_make(uint8_t *frame, const uint8_t *location)` | writes a frame without binding: all zero, the two marker words 0x7fcccccc, parent rotation (0, 0, 0, 1), local position and rotation = the 0x20 bytes of the location |
| WORLD(frame) = `void u3x_rp_frame_world(uintptr_t base, uint8_t *frame, float *out)` | `film_maths.md` 6.6: refreshes the frame's parent, then world location (8 floats) = parent after local |
| `void u3x_camera_cinema_set(uint8_t *cam, const void *location)` | Cinema camera: position +0x1e0, rotation +0x1f0, byte +0x224 = 1 |
| `void u3x_stream_write(uintptr_t base, uint8_t *stream, uint32_t value, uint32_t n)` | writes the low n bits of value at the stream's bit position (most significant bit first, 32-bit words), adds n to the position (u32 +8) and raises the game's assert when the new position is past the capacity (u32 +0xc) |
| `uint32_t *u3x_rp_pad(uintptr_t base)` | address of pad 0's "pressed buttons" word: (pointer at image 0x16e2fa0) + 0x874 |

### 3.3 Globals

| image | type | meaning |
|---|---|---|
| 0x17c3580 | pointer | film clock object; i32 +0xc = current time in ticks |
| 0x17c5a10 | i32 | camera mode (1 = free camera) |
| 0x16e716c | float | play speed |
| 0x16ea550 | location | the screen-0 camera locator |
| 0x17b30e8 | object | the kCameraCinema type object |
| 0x1b5b4d0, 0x1b5b6c0 | objects | parameter descriptors of the classes CameraControlCinemaFollow and CameraControlCinemaFixed |
| 0x17c5d00 | u32 | non-zero while a re-recording runs (film reader 0x17c5cf8, field +8) |
| 0x1b68840 | pointer | the bit stream the game's record functions currently write to |
| 0x17c3850 | bit stream | the re-record stream |
| 0x17c3840 | u32 | bit position of the film read stream (stream 0x17c3838, field +8) |
| 0x17c3c58 | u64 | the film writer's stamp (writer 0x17c3ba8, field +0xb0) |
| 0x17d5c61 | u8 | non-zero while a net game exists |
| 0x17cb060 | object | net manager; trackers at +0x390 + i x 0x9c0 (10 of them; the first is image 0x17cb3f0) |
| 0x16e2f50 | pointer | the net manager again, as a pointer (used by the tracker search) |
| 0x1805fa0 | object | HUD of screen 0 |
| 0x1b24b98 | pointer | game object; i32 +0x94 = game frame time |
| 0x1b3efd8 | object | class registry |
| 0x17c3571, 0x17c3572 | u8 | pause request, and its companion flag |
| 0x17b4adc, 0x17b4b1c | float | time scale of clock 0 and of clock 1 |

### 3.4 Structures

* Camera spawn parameter block, 0x60 bytes, 16-aligned: u32 +0 = 0x30000000; u32 +0xc = fov pattern; u32 +0x10 and
  +0x14 = 0xbf800000 (-1.0); +0x20 location (0x20 bytes); +0x40 target handle (u64 slot pointer, u32 id at +0x48);
  u8 +0x50 = "location given". Everything else zero.
* Any game object: u64 +0x70 and u32 +0x7c = its own handle (slot pointer, id); pointer +0x38 = type info, whose
  u64 words from +0x20 are the class bit set.
* Camera type object, 0x28 bytes: u64 +0 = name (C string), u32 +8 = hash of the class name, u64 +0x10 = parameter
  descriptor, u32 +0x18 = 0x60 (parameter size), u32 +0x1c = 0x20000000, u32 +0x20 = 2. This is how the game's own
  initialiser builds kCameraCinema (PS4 0x4ca66a).
* Owner: +0x1a0 camera handle (u64, u32 id at +0x1a8); u8 +0x1b2 screenshot request; i32 +0x1b4 screenshot state;
  u8 +0x1b8 = low byte of the followed selection; u8 +0x1bc controls-help toggle; +0x6c0 free-camera controller;
  i32 +0xa60 (free camera active when non-zero).
* State object: i32 +0x18 = next re-record time.
* Follow camera: rotation quaternion at +0x1f0 (x y z w); flat direction 3 floats at +0x1c4, +0x1c8, +0x1cc.
* HUD: u32 +8 flags; u32 +0x38 element count; from +0x40 an array of element pointers. Element: u32 +8 flag value,
  u32 +0xc "shown", u32 +0x10, i32 +0x18 time stamp.
* Class registry (0x1b3efd8): u8 +0 = initialised; from +8, 257 list heads of 16 bytes (first field = pointer to the
  first entry; an empty or finished chain points back at the head's own address). Entry: pointer +0 = next,
  u32 +0x10 = class name hash, u32 +0x14 = bit number.
* Tracker (0x9c0 bytes): u32 +0x1e4 (low 12 bits = local id), u32 +0x1e8 (user number), u8 +0x1ec (guest flag).
  Network id = L + (u32 +0x1e8) x 0x1000 (32-bit wrap), with L = low 12 bits, plus 0x800 when the guest flag is
  non-zero and the low 12 bits are not zero.
* Bookmark (0x30 bytes): bit stream {u64 +0 word pointer, u32 +8 bit position, u32 +0xc capacity in bits,
  u32 +0x10 length}, i32 +0x18 time, u32 +0x1c read-stream position, u64 +0x20 buffer, u64 +0x28 writer stamp.
* Override object (result of 0x12284e0): i32 +0x10 time, i32 +0x28 frame count, u8 +0x49 flags.

### 3.5 Ids, strings, constants

Type names "kCameraCinemaFollow", "kCameraCinemaFixed"; class names "CameraControlCinemaFollow",
"CameraControlCinemaFixed" (zero-terminated; they are the game's own names and must be spelled exactly, the hash of
the class name selects the class). Class id of the plain Cinema camera at object +0x30: 0xb1f56f8c. Override id
0x309861e2 (scale). Heap tag 0x14. Bookmark buffer 0x2800 bytes = 0x14000 bits.

Float constants (pattern = value): 0x3f800000 = 1.0; 0x3f000000 = 0.5; 0x40000000 = 2.0; 0x42960000 = 75.0;
0x3c23d70a = 0.01; 0x20000000 = 2^-63; 0x3f7fbe77 = 0.999; 0x40490fdb = 3.14159274 (pi); 0x3f22f983 = 0.636619747
(2/pi); 0x4effffff = 2147483520.0; 0x4f000000 = 2147483648.0; 0x3fc90fda = 1.57079625 and 0x33a22169 = 7.54979e-08
(pi/2 split in a high and a low part); 0x400ccccd = 2.2 (the only exponent used).

Polynomial coefficients. They are published mathematical constants, each the single-precision float nearest to the
decimal given, not game data, so the rule "nearest float to the published decimal" generates them (PS3 1.19 keeps
them at 0xdc6050..0xdc60b0 and 0xd9da00..0xd9da50; no place in the PS4 image is known from which they could be
read at run time):
* arc cosine, Abramowitz and Stegun 4.4.46 (acos a = sqrt(1 - a) x polynomial of degree 7), by power of a:
  a^0 1.5707963050 (0x3fc90fda), a^1 -0.2145988016 (0x3e5bbfca), a^2 0.0889789874 (0x3db63a9e),
  a^3 -0.0501743046 (0x3d4d8392), a^4 0.0308918810 (0x3cfd10f8), a^5 -0.0170881256 (0x3c8bfc66),
  a^6 0.0066700901 (0x3bda90c5), a^7 -0.0012624911 (0x3aa57a2c). Patterns are those of the magnitudes.
* sine on [-pi/4, pi/4] (the coefficients of the open Sony SIMD math library's `sinf4`):
  S3 = 0.1666665247 (0x3e2aaaa1), S5 = 0.0083320758 (0x3c088342), S7 = 0.0001950727 (0x394c8c6e), for
  sin x = x - S3 x^3 + S5 x^5 - S7 x^7.
* cosine on the same range: C2 = 0.4999990225 (0x3effffdf), C4 = 0.0416566950 (0x3d2aa036),
  C6 = 0.0013602249 (0x3ab24993), for cos x = 1 - C2 x^2 + C4 x^4 - C6 x^6.

## 4. Behaviour

### 4.0 Float rules and notation

* The helper is compiled without SSE: float arithmetic runs on the x87 unit with the rounding mode and precision
  control the calling game thread has (round to nearest even; the helper never changes the precision; on PS4 the
  significand is 64 bits). "Register precision" below means one x87 operation with that setting, its result not
  rounded to 32 bits.
* F32(v): v rounded to a 32-bit float (what a 4-byte store does). Every input read from memory or passed as a
  pattern is a 32-bit float; every result written to memory or returned as a pattern is F32.
* The formulas give the exact sequence and grouping of the elementary operations. Each operation is one x87
  operation at register precision unless F32 is written around it. Do not re-associate.
* SEL(a, b, c): b when a >= 0, otherwise c; a NaN `a` gives c; -0.0 counts as >= 0.
* Comparisons are ordered: any comparison with a NaN is false.
* An integer converted to float is loaded exactly (not rounded to 24 bits) unless F32 is written. Float to integer
  is truncation toward zero; a NaN or a value outside the 32-bit range gives 0x80000000.

### 4.1 The float one-liners

| old name | exact contract |
|---|---|
| `fbits(f)` | the 32-bit pattern of f as a 32-bit float; forces F32 on a register value |
| `bitsf(u)` | the float whose pattern is u |
| `rd_f(p)` | the 32-bit float at address p (no alignment needed) |
| `rp_fsel(a, b, c)` | SEL(a, b, c) |
| `kf(u)` | the float constant with pattern u, loaded from a stack word by an x87 load, so that no constant lands in the helper's read-only constant section; value identical to `bitsf(u)` for every pattern used (none is a NaN) |
| `rp_sqrt(x)` | the x87 square root of x at register precision (correctly rounded at that precision); sqrt(-0.0) = -0.0; a negative x gives the default NaN |

### 4.2 The call bridge `rp_fcall` (stays as it is)

`uint64_t rp_fcall(uint64_t *r)`: r points to 14 quadwords.

| slot | use |
|---|---|
| r[0] | address of the function to call |
| r[1] .. r[6] | integer arguments 1 to 6 (rdi, rsi, rdx, rcx, r8, r9), full 64 bits |
| r[7] .. r[10] | low 32 bits = float patterns for xmm0 .. xmm3 (the rest of each register is zero) |
| r[11], r[12] | two stack arguments, at [rsp] and [rsp+8] when the function is entered by the call |
| r[13] | after the call: its low 32 bits hold the low 32 bits of xmm0 (a float result); its high 32 bits are left untouched |

The stack pointer is 16-byte aligned at the call; al = 4 (number of vector registers used, for variadic callees).
The result is the callee's rax, unchanged. The bridge reads all of r before the call and writes only r[13]
afterwards; it keeps the callee-saved registers. Every caller in this group zeroes all 14 slots first and never
reads r[13].

### 4.3 to 4.6

Described in `film_maths.md` and `film_cameras.md` (see the top).

### 4.7 Cameras

`u3x_camera_spawn(base, own, type, fov, locator, target)`:
1. Builds the parameter block of 3.4: fov pattern; the location copied when `locator` is given (else zeros) and
   the byte +0x50 = 1 / 0 accordingly; the target handle = the target's own handle (u64 at target +0x70, u32 at
   target +0x7c) when `target` is given, else zeros.
2. mgr = `u3h_camera_manager(base)`; cam = game 0x101b530(mgr, &type word, &0x0000000200000000 word, block). The
   call is made also when mgr is null (after its assert).
3. Owner handle: u64 owner +0x1a0 = u64 at cam +0x70 and u32 owner +0x1a8 = u32 at cam +0x7c; both 0 when cam is
   null.

`u3x_camera_rerecord(base, own)`:
1. When the u32 at 0x17c5d00 is 0: return with nothing done.
2. A local frame = `u3x_frame_make(frame, base + 0x16ea550)`.
3. Pointer 0x1b68840 = base + 0x17c3850.
4. Through the bridge: game 0x6c1d60 with xmm0 = the 32-bit pattern at 0x16e716c, first argument = the low byte of
   the camera mode (0x17c5a10) zero-extended, second = the byte at owner +0x1b8, third = the frame; every other
   bridge slot 0.
5. Pointer 0x1b68840 = null.

`u3x_camera_type(base, fixed)`: the helper owns two type objects (0x28 bytes each, zero at load, 16-aligned, in its
own zero-initialised storage; index 0 = Follow, 1 = Fixed; `fixed` is used as the index, callers pass 0 or 1). When
the selected object's first u64 is still 0 it is filled as in 3.4: name = the type name string (in the helper's
read-only data), hash = game 0xd94550(0, class name string, 1), descriptor = base + 0x1b5b4d0 (Follow) or
base + 0x1b5b6c0 (Fixed), then 0x60, 0x20000000, 2. The name pointer is written before the hash call. Returns the
object's address; later calls return the same address without a game call.

### 4.8 `u3x_rp_hud_flag(base, f)` (PS3 1.19 f_99479c as PS4 inlines it at 0xb83d3f)

HUD = image 0x1805fa0. u32 HUD +8 |= f. Then for each of the (u32 HUD +0x38) element pointers from HUD +0x40, in
order: skip a null pointer and an element whose u32 +8 is not f; otherwise u32 element +0xc = 1 and, when its u32
+0x10 is not 1, i32 element +0x18 = the i32 at (pointer 0x1b24b98) +0x94. The count is read once.

### 4.9 Lookups

`u3x_rp_trk_by_id(base, id)`: null for id 0. Otherwise the first of the 10 trackers at (pointer at 0x16e2f50)
+0x390 + i x 0x9c0, i = 0..9, whose network id (3.4) equals id; null when none. No test whether a net game exists.

`u3x_rp_isa(base, obj, hash)`: 0 when the registry's first byte is 0. Otherwise walk the chain of list head number
(hash modulo 257, unsigned) until it returns to the head's address; at the first entry whose hash equals `hash`:
b = its bit number, result = bit (b mod 64) of the u64 at (type info of obj) + 0x20 + 8 x (b / 64), as 0 or 1. No
entry: 0. `obj` is only touched when an entry is found.

### 4.10 Message send and overrides (through the bridge, every unused slot 0)

`u3x_rp_send(base, msg, target)`: game 0x1197380 with a zero-filled result block of 0x20 bytes as the first
argument, 0 as the second, msg, target, and four separate zero-filled argument blocks of 0x18 bytes (fifth and sixth
argument, then the two stack arguments, in this order). 8-byte aligned blocks; the result is ignored.

`u3x_ovr_blend(base, t, addr, val, frames, owner)`: nothing when owner is null. Otherwise game 0x12284e0 with
xmm0 = t, override id 0, addr, val, size 4, compare = base + 0x1228b20, set = base + 0x1228b30, stack arguments
owner and 0. When it returns an object o: i32 o +0x28 = frames + 1; u8 o +0x49 |= 2.

`u3x_ovr_scale(base, addr, val)`: game 0x12284e0 with xmm0 = 1.0, id 0x309861e2, addr, val, size 4,
compare = base + 0x1228b20, set = base + 0x1228ca0, stack arguments 0 and 0. Object o: i32 o +0x28 = 0;
u8 o +0x49 |= 8.

`u3x_ovr_byte(base, hash, addr, val, frames, time)`: game 0x12284e0 with xmm0 = 1.0, id = hash, addr, val, size 1,
compare = base + 0x12284c0, set = base + 0x12284d0, stack arguments 0 and 0. Object o:
u8 o +0x49 = (old value AND 0xdb) OR 4; i32 o +0x28 = frames + 1;
i32 o +0x10 = (i32 at (pointer 0x1b24b98) +0x94) + 9 + time.

A null result: nothing further. The value behind `val` is only handed to the game.

### 4.11 `u3x_bookmark_create(base, bm, t)` (PS3 1.19 f_275d48 + f_2712bc)

1. When the bookmark's buffer pointer (+0x20) is null: buffer = game 0xd9e990(0x2800, pointer to a 32-bit word
   0x14, 8), stored at +0x20 (also when null). An existing buffer is reused.
2. The bookmark's stream is emptied over the buffer: word pointer +0 = buffer, position +8 = 0, capacity
   +0xc = 0x14000, length +0x10 = 0. Stamp +0x28 = the u64 at 0x17c3c58. Read-stream position +0x1c = the u32 at
   0x17c3840. Time +0x18 = t. Pointer 0x1b68840 = bm. All of this before the first of the following calls.
3. first = the tracker at 0x17cb3f0; id = its network id (3.4).
4. Game calls in this order: 0x6b1b90(id); 0x6b1dc0(); 0x7427d0(base + 0x17cb060); 0x72e560(base + 0x17cb060, id).
   They write the snapshot into the stream 0x1b68840 points to.
5. `u3x_stream_write(base, bm, 0, 32)`: a 32-bit zero ends the snapshot.
6. Pointer 0x1b68840 = null.

### 4.12 `rp_screenshot_step(base, st, own)` (PS3 1.19 0x27a5ac..0x27a888)

PS4 has no photo utility; every step takes PS3's failure path.
1. u8 owner +0x1bc = 0; u8 0x17c3572 = 1; u8 0x17c3571 = 1.
2. With a local 32-bit word 0: `u3x_ovr_scale(base, base + 0x17b4b1c, &word)`, then
   `u3x_ovr_scale(base, base + 0x17b4adc, &word)` (clocks 1 and 0 stop).
3. The state, i32 owner +0x1b4: 0 becomes 1; 1 becomes 10; 10, 12 and 14 become 11, 13 and 15 and clear the request
   byte owner +0x1b2; every other value (11, 13, 15 included) stays, and nothing else changes.
4. The pressed-buttons word of pad 0 (`*u3x_rp_pad(base)`) = 0.
5. Returns 1. `st` is not used.

## 5. Test scenarios

Float code: compare patterns bit for bit, old and new built with the helper's command line and run on the same
machine with the same x87 control word.

* `u3x_camera_spawn`: locator null / given, target null / given (block bytes compared in full), manager returning
  null (owner handle zeroed) and an object; the two words passed by address.
* `u3x_camera_rerecord`: reader word zero (no call, 0x1b68840 untouched); non-zero: bridge record (speed pattern in
  slot 7, mode low byte with mode values 1, 2, 0x101, -1; owner byte), 0x1b68840 during and after the call, frame
  contents.
* `u3x_camera_type`: first call per kind (one hash call, fields), second call (no game call, same address), both
  kinds distinct.
* `u3x_rp_hud_flag`: count 0; elements null, with another flag value, matching with +0x10 = 1 (no stamp) and other
  values (stamp); flag bits already set.
* `u3x_rp_trk_by_id`: id 0; id of tracker 0, 9; an id present twice (first wins); guest flag with zero and non-zero
  low bits; no match.
* `u3x_rp_isa`: registry not initialised; empty chain; hash in the first / a later entry; other hashes in the same
  chain; bit numbers 0, 63, 64, 200 with the bit set and clear; hash 0 and 0xffffffff (chain index).
* `u3x_rp_send`: the bridge record (slot contents, the four blocks distinct and zero, result block zero).
* `u3x_ovr_blend`: null owner (no call); object returned / null; frames -1, 0, 200, 0x18737; flag byte with other
  bits. `u3x_ovr_scale`, `u3x_ovr_byte`: object returned / null; flag byte 0xff and 0x00 before; negative time.
* `u3x_bookmark_create`: slot without buffer (allocator called with 0x2800, tag 0x14, 8) and with one (not called);
  allocator returning null; all slot fields; 0x1b68840 seen by each of the four game calls and null afterwards; the
  order and arguments of the calls; the 32 zero bits written at the position the game calls left; the assert when
  the position passes the capacity.
* Screenshot step: every state 0, 1, 10 .. 15 and an unlisted one (e.g. 5, -1): state after, request byte, the two
  override calls and their order, pause bytes, pad word.
* Bridge: a stub function that records its six integer registers, xmm0..3, the two stack words, al and the stack
  alignment, and returns values in rax and xmm0.

## 6. Bugs, dead code and oddities to keep

5. 4.7 `u3x_camera_spawn`: the camera manager call is made even when the manager is missing (after the assert).
6. 4.7 `u3x_camera_rerecord` passes only the low bytes of the mode and of the followed selection.
7. 4.9 `u3x_rp_trk_by_id` reads the trackers through the pointer at 0x16e2f50 without a null test and without the
   net-game test the other tracker accessor has.
8. 4.10 `u3x_rp_send` goes through the bridge although it has no float argument (so xmm0..3 are zero and al is 4 at
   the call). `u3x_ovr_blend` tests its owner for null, the other two override functions have no owner at all.
9. 4.11: the first tracker is taken as null when the byte at 0x17d5c61 is 0, and the network id is then read from
   that null pointer (addresses 0x1e4, 0x1e8, 0x1ec): a fault. Not reachable while a film plays (a net game always
   exists). The new code needs the same precondition and must not give this case a meaning of its own. The heap tag
   is a single 32-bit word (other callers of the same allocator pass a second word 0 after it; either form is
   compatible).
10. 4.12: the branches that would follow a photo-utility callback (states 11, 13: advance; state 15: controls help
    back on, request byte cleared, both pause bytes = the byte at st +0x20) can never run: the callback flag is a
    constant false. Dead; no code is needed for them, and `st` is unused. Once the state reaches 11 a later request
    changes nothing but the pause bytes, the overrides and the pad word.
11. 4.2: the bridge saves one register it does not use and always sets al = 4.

## 7. What stays as it is

* `rp_fcall` (top-level assembly in the C file) and its export `u3h_rp_fcall`. It is the only way for code built
  without SSE to load xmm registers and place stack arguments for a game call; it is a pure calling-convention
  bridge with no game logic, fully determined by the System V convention and the record layout of 4.2. A rewrite
  from 4.2 would be the same instructions.
* The C one-liners `fbits`, `bitsf`, `rd_f`, `rp_fsel`, `kf`, `rp_sqrt` while C callers exist (other groups use
  `kf`, `fbits`, `bitsf`); the C++ part has its own equivalents.
* The C wrappers `rp_trk_by_id`, `rp_isa`, `rp_send`, `ovr_blend`, `rp_cam_spawn`, `rp_rerecord_cam`, `rp_camtype`,
  `rp_hud_flag` and the exports `u3h_camera_manager`, `u3h_rp_cam_mode12` (one-line forwards) until their C callers
  are gone.

## 8. Open questions

None.

## 9. Clarifications (tester, 2026-11-14)

Facts confirmed by the old-versus-new test (old = the v7.212 functions, new = `reimpl2/film_helpers/part.cpp`).

1. The helpers part holds 4.7 to 4.12.
2. 4.12: the screenshot step is delivered as
   `extern "C" int u3x_rp_screenshot_step(uintptr_t base, uint8_t *st, uint8_t *own)`, not as the file-private
   `rp_screenshot_step`; its caller `u3x_rp_update` has to use that name. Behaviour as described.
3. 4.7, camera types: the new part keeps one 0x28-byte object per kind in its zero-initialised storage, 16-aligned
   and apart from each other; the first call per kind makes exactly one hash call, later calls none (checked on the
   new part's own objects as loaded).
4. 4.11 and section 6 item 9, without a net game (byte 0x17d5c61 = 0): the old code compiled for the host does not
   fault. The compiler drops the null case (a read through a null pointer cannot happen in a valid program), so
   the network id is read from the first tracker at 0x17cb3f0 whatever the byte says. The new code reads it the
   same way, without looking at the byte. What the shipped helper does in that case was not checked; it cannot
   occur while a film plays.
5. 4.10, `u3x_ovr_byte`: "(old value AND 0xdb) OR 4" clears bit 0x20 and sets bit 0x04; the other bits stay.
   `frames + 1` and the time sum wrap as 32-bit values in all three override functions.
6. Everything else of 4.7 to 4.12 is confirmed as described: block contents, bridge slots, the order and the
   arguments of the game calls, the fields written.
7. Not covered: `u3x_rp_hud_fade` (inventory group G01, C++ "moved as written", next to `u3x_rp_hud_flag` in the
   old source) is described by none of the three film specs.
