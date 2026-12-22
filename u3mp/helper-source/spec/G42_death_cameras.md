# G42. What a dead player's screen shows

The code: `../reimpl2/G42/redone.cpp`, written from this text only. Section 10 describes the functions of the group
that stayed as they were.

Behaviour description: what the code must achieve, not how.

## 1. Purpose

While a local net player is dead in a multiplayer match, that player's screen must show something useful: another
living player seen through a follow camera, or a fixed camera placed at one of the level's camera locators. The pad
moves between fixed cameras or between followed players, and a black fade covers the screen while the match is not
ready. The game keeps the camera classes and its own "pick the next player to follow" routine (0x7868a0); this group
supplies the per-frame decisions around them and the fixed-camera spawn.

Everything here is local presentation on this machine: no value of this group is sent to another console or PC.

## 2. What the new code must provide

All of it goes into the helper's C++ part (appended to `u3x_fixes.cpp`) under the rules of `reimpl2/CONVENTIONS.h`.

| Name | Signature | Linkage |
|---|---|---|
| `u3x_cam_fixed` | `int u3x_cam_fixed(uintptr_t base, void *s, uint8_t *p, int32_t idx)` | `extern "C"`, `U3X_FN` |
| `u3x_follow_aim` | `void u3x_follow_aim(uintptr_t base, void *s, uint8_t *p, uint8_t *q)` | `extern "C"`, `U3X_FN` |
| `u3x_follow_update` | `void u3x_follow_update(uintptr_t base, void *s, uint8_t *p)` | `extern "C"`, `U3X_FN` |
| `u3x_camera_tick` | `void u3x_camera_tick(uintptr_t base, void *s, uint8_t *p, int idx)` | `extern "C"`, `U3X_FN` |

These four names are declared earlier in `u3x_fixes.cpp` and called from the C part as well as from the test rig, so each
stays its own `extern "C"` function with exactly this name and signature. Parameter names are free (the file's
earlier declarations leave the second parameter of `u3x_follow_aim` and the last of `u3x_camera_tick` unnamed).
Internal helpers, namespaces and constant names are free.

Callers (unchanged, for context):
- `u3x_camera_tick`: every frame, for each player on this machine, from the respawn step of another group (through the
  C export `u3h_camera_tick`). Game thread only; nothing is locked.
- `u3x_cam_fixed`: only through the C export `u3h_cam_fixed`, which forwards to it. Callers of that export: this
  group and the co-op spectate group (always with `idx` 0).
- `u3x_follow_update`: only `u3x_camera_tick`. `u3x_follow_aim`: only `u3x_follow_update`.

Calls inside the group go through the exported names: `u3x_camera_tick` calls `u3x_follow_update`;
`u3x_follow_update` calls `u3x_follow_fx` and `u3x_follow_aim`; every fixed-camera request made by
`u3x_follow_update` and `u3x_camera_tick` goes through `u3h_cam_fixed` (never directly to `u3x_cam_fixed`).

Parameters: `base` = load address of the game image (every game address below is `base + offset`); `s` = the
helper's state object; `p` = a local net player record (section 5.1); `q` = the net player record being followed;
`idx` of `u3x_cam_fixed` = the wanted camera locator index (any int32). `s` is not used by `u3x_follow_aim` and
`idx` is not used by `u3x_camera_tick`.

## 3. Build constraints

- Flags: `-ffreestanding -fno-builtin -mno-sse -O2`, no library, no exceptions, no RTTI, no jump tables.
- Every function `U3X_FN`; constant tables `U3X_RO`; no string literals outside `U3X_RO` arrays; no static tables of
  game values. No float or double passed or returned by value. This group does no float arithmetic of its own.
- Game functions: `game_call<Result>(base + offset, args...)`; a function whose address is stored in game memory is
  called the same way with that address. Game data: `at<Type>(base + offset)`, fields `rd<Type>(pointer, offset)`.
- Local blocks handed to the game (the 0x60-byte spawn block, the 0x60-byte frame, the 0x20-byte location buffer)
  are 16-byte aligned.

## 4. Existing project functions the new code may call

Declare them `extern "C"` exactly as below (`u3h_ext` already comes with CONVENTIONS.h).

```
int u3h_mp_code_is(uintptr_t base, uint32_t off, const char *hex12);
int u3h_net_coop_mode(uintptr_t base, void *s);
int u3h_net_late_joining(uintptr_t base);
int32_t u3h_netgame_type(uintptr_t base, void *s);
int u3h_np_alive(void *s, uint8_t *p);
void u3h_spawn_fade(uintptr_t base, void *s, uint8_t *p, int on);
int u3h_cam_fixed(uintptr_t base, void *s, uint8_t *p, int32_t idx);
uint32_t u3x_entity_sid(uintptr_t base, const uint8_t *e);
uint32_t u3x_entity_tag(const uint8_t *e, uint32_t tag, uint32_t fallback);
uint32_t u3x_xz_dist2(const uint32_t *a, const uint32_t *b);
int u3x_bf_handle_valid(uintptr_t base, const uint8_t *bf);
void u3x_follow_fx(uintptr_t base, void *s, uint8_t *p);
int u3x_coop_spectate(uintptr_t base, void *s, uint8_t *p, uint8_t *menu);
uint32_t u3x_pad_pressed(uintptr_t base, int32_t screen);
uint8_t *u3x_screen_menu(uintptr_t base, int32_t screen);
uint32_t u3x_menu_page(const uint8_t *m);
int u3x_menu_back(uintptr_t base, uint8_t *m, int silent);
void u3x_menu_close(uintptr_t base, uint8_t *m);
void u3x_frame_identity(uint8_t *frame);
```

Black boxes (their own behaviour is not part of this group):

| Function | Role |
|---|---|
| `u3x_bf_handle_valid(base, bf)` | 1 while the body that frame `bf` is bound to (handle at +8 / +0x10) is still that same live body, else 0. |
| `u3x_cam_fixed` / `u3h_cam_fixed` | The export forwards to the group's own `u3x_cam_fixed` (section 6.1). |
| `u3x_coop_spectate(base, s, p, menu)` | Spectating for a player on the hunter team of a co-op game; non-zero when it took care of this frame's camera. |
| `u3x_entity_sid(base, e)` | The id the level's entity name list gives to `e`; 0 when `e` is not in that list. Needs the code check of 0x72fb00 to have passed. |
| `u3x_entity_tag(e, tag, fallback)` | The u32 value of tag `tag` of level entity `e`, or `fallback` when it has none. |
| `u3x_follow_fx(base, s, p)` | Updates the hurt overlay on the screen of `p` (lets the blood picture fade while watching). |
| `u3x_frame_identity(frame)` | Writes the identity frame of 5.5 into 0x60 bytes (use optional). |
| `u3x_menu_back(base, m, silent)` / `u3x_menu_close(base, m)` | Steps the screen menu back one page / closes it. |
| `u3x_menu_page(m)` | Id of the top page of menu `m`; 0 for a null menu. |
| `u3x_pad_pressed(base, screen)` | The "pressed this frame" button bits of that screen's pad. |
| `u3x_screen_menu(base, screen)` | The menu object of a screen (may be null). |
| `u3x_xz_dist2(a, b)` | (x difference)^2 + (z difference)^2 of two positions (lanes 0 = x and 2 = z of 4-lane float vectors), returned as the bits of a non-negative float. |
| `u3h_mp_code_is(base, off, hex12)` | 1 when the 12 bytes at image offset `off` equal the 24 lower-case hex digits of `hex12`. Reads only. |
| `u3h_net_coop_mode(base, s)` | Non-zero in a co-op game type. |
| `u3h_net_late_joining(base)` | Non-zero while this machine is joining a match already running. |
| `u3h_netgame_type(base, s)` | Game type of the current net game (10 = Elimination). |
| `u3h_np_alive(s, rec)` | Non-zero when net player record `rec` is alive. |
| `u3h_spawn_fade(base, s, p, 1)` | Requests the black fade on the screen of `p` (one request per call; each call is counted elsewhere). |

Game functions (System V AMD64 convention, integer and pointer arguments only):

| Offset | Arguments | Result | Meaning | Expected first 12 bytes |
|---|---|---|---|---|
| 0x101b530 | camera manager; pointer to a u64 holding `base + 0x1ae95e0`; pointer to a u64 holding 0x0000000200000000; spawn block (5.4) | new camera object or null | Adds a camera to a screen's camera manager. | U |
| 0x10e6f30 | out: 0x20-byte location; level entity | none | Writes the entity's world location: position (4 floats), rotation quaternion (4 floats). Always writes. | U |
| 0x746ab0 | manager | u8 | Non-zero when every player is in the match. | U |
| 0x7868a0 | `p`; int32 direction (1 or -1); int32 "first" flag (0 or 1) | u8 | The game's own next-player picker. On success it starts a follow camera, sets `p`+0x381 = 1, the followed index `p`+0x37c and the camera handle `p`+0x388; returns 0 when nobody can be followed. | U |
| 0x73a4e0 | manager | none | Rebuilds the camera locator list (manager +0x6820 / +0x6a20). The rebuilt order may differ from call to call. | U |
| 0x72fb00 | manager | pointer | The level object of the running match (used inside `u3x_entity_sid`). | L |
| 0x685b80 | character + 0x400; in/out 0x60-byte bound frame; in/out pointer to a u32 fov pattern | u8 | A net character's camera frame and field of view; 0 = none. | U |

U = 55 48 89 E5 41 57 41 56 41 55 41 54. L = 55 48 89 E5 53 50 48 89 FB BF 7D 06.
"Code check of X" = the 12 bytes at image offset X equal its expected bytes. It only reads. It may be made with an
own byte compare or with `u3h_mp_code_is` and the 24-digit texts `554889e54157415641554154` /
`554889e553504889fbbf7d06` (kept in `U3X_RO` arrays).

Functions reached through pointers:

| Pointer | Arguments | Meaning |
|---|---|---|
| u64 at `s` + 768 + 8 x 57 | object | Removes (kills) a game process; used on the dead player's body. |
| u64 at `s` + 768 + 8 x 58 | streamer (`base` + 0x1afcf10, as a 64-bit value); u32 spawner id (zero-extended) | Finds a spawner object by id, or null. |
| u64 at (u64 at camera + 0) + 0x158 | camera | Ends that camera. |

## 5. Records and globals

### 5.1 Net player record (`p`, `q`, NP(i))

| Offset | Type | Meaning |
|---|---|---|
| +0x000 | 4 floats | Position (x at +0, z at +8). |
| +0x010 | handle | The player's character (while dead: the body). |
| +0x0e1 | u8 | Joined. |
| +0x1e8 | s32 | Screen number (0 or 1). |
| +0x21c | s32 | Team; in co-op, team 1 is the hunter side. |
| +0x378 | s32 | Fixed-camera index in use (not reduced to a slot, see 6.1). |
| +0x37c | s32 | Index 0..9 of the followed record; -1 = none. |
| +0x380 | u8 | Non-zero: a timed move to the next locator camera is due after 5 s (6.4.5; this group only clears it). |
| +0x381 | u8 | Non-zero: a player is being followed. |
| +0x384 | s32 | Net time of the last fixed-camera spawn. |
| +0x388 | handle | The player's death camera (u64 at +0x388, u32 at +0x390). |
| +0x39c | s32 | Net time of the last death; 0 = never died. |
| +0x3a0 | s32 | Net time of the last spawn. |
| +0x5e4 | u8 | Leaving. |
| +0x600 | s32 | Co-op hunter: spawner id of the AI the player picked; 0 = none. |
| +0x7a0 | u8 | Non-zero: a new fixed camera takes the current place of the screen's camera instead of a locator's. |

### 5.2 Globals (image offsets)

| Offset | Type | Meaning |
|---|---|---|
| 0x16e3188 | pointer | Menu object of screen 0, or null; u32 at +8 = its state (0 = no menu shown). |
| 0x17b4ca4 | s32 | Net clock, ticks of 1/300 s ("now"). |
| 0x17cb060 | object | The net game manager ("manager"), fields below. |
| manager +0x31e | u8 | Non-zero once the match has started waiting for all players. |
| manager +0x34e | u8 | Non-zero: players of any team may be followed. |
| manager +0x390 + 0x9c0 x i | record | Records of the ten net players, numbered 0 to 9; see NP(i) in section 6. |
| manager +0x6820 + 8 x k | pointer | Camera locator entity k (64 entries). |
| manager +0x6a20 | s32 | Number of camera locators N. |
| manager +0x6a24 | u8 | Non-zero: the match is over (no death cameras). |
| manager +0x6a7c | u8 | Non-zero: the screen must stay black. |
| 0x17d5c61 | u8 | Non-zero while multiplayer is on. |
| 0x17d7b10 | u8 | Non-zero: a debug camera is on. |
| 0x1ae95e0 | object | Camera type object of both death cameras (only its address is used). |
| 0x1afcf10 | object | The level streamer. |
| 0x1d52b80 + 0x10 x n | handle | Camera manager of screen n. |

### 5.3 Objects

- Handle: 12 bytes, u64 slot pointer at +0 and u32 id at +8. Every game object holds its own handle: u64 at object
  +0x70, u32 at object +0x7c.
- Camera manager: +0x4c0 = 0x20-byte location of the screen's current camera (position, rotation).
- Death camera object: u64 at +0 = its function table; +0xf0 = address of its type object; +0x230 = bound frame
  (0x60 bytes) it looks from; u32 +0x294 = fov pattern.
- Character object: u32 +0x30 = class id: 0xf2c86c22 = net character (a player on another machine; +0x400 is the
  argument of 0x685b80), 0xa5a63e9b = local Player.

### 5.4 Fixed-camera spawn block (0x60 bytes, 16-aligned)

| Offset | Value |
|---|---|
| +0x00 u32 | 0x50000064 |
| +0x04 u32 | Name id of the entity the camera sits at (0 = none), see 6.1 |
| +0x08 u32 | 0 |
| +0x0c u32 | 0x42aa0000 (85.0) |
| +0x10 u32, +0x14 u32 | 0xbf800000 (-1.0) each |
| +0x18 .. +0x1f | 0 |
| +0x20 .. +0x3f | Location (position 4 floats, rotation 4 floats) |
| +0x40 .. +0x4f | 0 |
| +0x50 u8, +0x51 u8 | 1, 1 |
| +0x52 .. +0x5f | 0 |

### 5.5 Bound frame (0x60 bytes, 16-aligned)

+0x08 u64 body handle slot pointer, +0x10 u32 body handle id, +0x20 parent part (0x20 bytes), +0x40 local position, +0x50
local rotation. The identity frame: all zero except u32 +0x00 = u32 +0x04 = 0x7fcccccc and u32 +0x3c = u32 +0x5c =
0x3f800000.

### 5.6 Helper counters (u32 words; each "+ 1" unless stated)

Labels: SR[n] = word n at `s` + 0x3d78; XA[n] = word n at `u3h_ext()` + 0x100; XF[n] = word n at `u3h_ext()` +
0x20f0; XW = the word at `u3h_ext()` + 0x20a0; EC0 = the word at `u3h_ext()` + 0x4450 (read only).

| Label | Meaning |
|---|---|
| EC0 | Read only: bit value 2 set = the Elimination late-join exception (6.4.1) is switched off. |
| SR[11] | Fixed-camera spawn calls (every call of 0x101b530, a null result included). |
| SR[12] | Follow cameras started by the tick's own selection (6.4.3). |
| XA[11] | Co-op AI spawners found by `u3x_cam_fixed`. |
| XA[14] | Pad presses that request the next or previous fixed camera (6.4.5). |
| XA[15] | Pad presses that ask the game for the next or previous player to follow (6.4.5). |
| XA[16] | Follow updates that could not keep their target (6.3). |
| XF[2] | Aims at a net character whose view was obtained. |
| XF[3] | Aims at a local Player whose screen camera was found. |
| XF[4] | Aims abandoned before any camera write (6.2). |
| XF[5] | Aims skipped because the debug camera is on. |
| XF[6] | Aims skipped because `p`'s camera is of another type. |
| XF[7] | Set (not added) to the fov pattern of the last camera write. |
| XF[8] | Aims at a target of another class. |
| XW | Fade requests made because not every player is in yet. |

XF[0] and XF[1] belong to `u3x_follow_fx`; this group does not touch them.

## 6. Rules

Shared definitions used below:

- **Resolve(handle)**: the live object behind a handle, or none: none when the slot pointer is null, the id is 0, the
  pointer stored in the slot is null, or that object's own id (u32 at +0x7c) differs from the handle's id.
- **NP(i)**: none while the multiplayer byte (0x17d5c61) is 0; else manager + 0x390 + 0x9c0 x i.
- **Present(r)**: r exists, its joined byte (+0xe1) is non-zero and its leaving byte (+0x5e4) is zero.
- **SCM(n)**: Resolve(handle at image 0x1d52b80 + 0x10 x n), the camera manager of screen n. Screen numbers other than
  0 and 1 do not occur and are not judged.
- **Elapsed(a, b)**: the int32 obtained by subtracting b from a modulo 2^32. "More than 5 s" means Elapsed > 1500.
- **Fixed request(i)**: `u3h_cam_fixed(base, s, p, i)`; index arithmetic (+1, -1) wraps in 32 bits.

### 6.1 `u3x_cam_fixed(base, s, p, idx)`: spawn a fixed camera for the screen of `p`

Values for this call: N = s32 at manager +0x6a20 after the locator list was rebuilt (0x73a4e0); A = s32 at `p`+0x600
when co-op mode is on and `p`'s team is 1, otherwise 0; SM = SCM(s32 at `p`+0x1e8).

**Index and locator.** With N > 0: the index is `idx + N` when `idx` is negative, otherwise `idx` (raised by N at
most once); the entry number r is the remainder of index / N with the sign of the index (C `%`); the locator entity E
= the pointer at manager +0x6820 + 8 x r. With N <= 0 there is no locator entity and the index is `idx`.

**Refusals (result 0).** Listed by what has happened when they end the call:

| Condition | Effects that did happen |
|---|---|
| SM is none (decided once the anchor is settled) | list rebuilt; old camera ended; AI lookups made and XA[11] counted as below; possibly a location fetched |
| no anchor (below) and the screen-camera start does not hold | list rebuilt; old camera ended; AI lookups made and XA[11] counted as below |
| E is null and A is 0 | list rebuilt only |
| N > 0 and r is negative (`idx` < -N), A zero or not | list rebuilt only |
| N <= 0 and A is 0 | list rebuilt only |
| any of the code checks of 0x101b530, 0x73a4e0 (U) and 0x72fb00 (L) fails | nothing at all, no call |

Only these three functions are code-checked here; 0x10e6f30 is called without a check of its own.

**Old camera.** Once the three "list rebuilt only" refusals are passed, the current death camera
(Resolve(`p`+0x388)) is ended through its table entry 0x158, before the spawn and before any location is taken.
Nothing is ended when the handle does not resolve. This holds in every such call, whichever way the location is
then obtained (screen-camera start included) and whether or not the call later ends with 0 or spawns.

**Anchor entity and name id.**

| A | Spawner with id A (native 58) | Spawner with id T = `u3x_entity_tag(S1, 0x24f280a0, A)` | Anchor | Block name id |
|---|---|---|---|---|
| 0 | not looked up | not looked up | E | `u3x_entity_sid(base, E)` |
| non-zero | none | not looked up | E (may be none) | `u3x_entity_sid(base, E)`, or 0 without E |
| non-zero | S1 | none | S1 | A |
| non-zero | S1 | S2 | S2 | T |

When S1 is found, XA[11] + 1 (whatever the second lookup gives). With A non-zero, the lookups and this count happen in
every call that gets past the three "list rebuilt only" refusals, also when the call then ends with 0 for lack of an
anchor or of SM; a call ended by one of those three refusals makes no lookup and counts nothing.

**Location.** Screen-camera start = the byte `p`+0x7a0 is non-zero and SM exists. Then the block location is a copy
of the 0x20 bytes at SM +0x4c0 (the anchor is not used for it). Otherwise it is what 0x10e6f30 writes for the
anchor. 0x10e6f30 is never called with a null entity.

**Spawn.** Block as in 5.4; 0x101b530(SM, &u64 `base`+0x1ae95e0, &u64 0x0000000200000000, block). With O = its
result, the end state (by offset):

| Field | Value |
|---|---|
| `p`+0x378 s32 | the index (after the raise by N, not r) |
| `p`+0x384 s32 | the net clock (s32 at 0x17b4ca4) |
| `p`+0x388 u64 | u64 at O +0x70, or 0 when O is null |
| `p`+0x390 u32 | u32 at O +0x7c, or 0 when O is null |
| SR[11] | + 1 |

Result 1 when O is not null, else 0. Bytes +0x394..+0x397 of `p` are not written. After a refusal none of these
fields and not SR[11] change.

### 6.2 `u3x_follow_aim(base, s, p, q)`: aim the follow camera of `p` along the view of `q`

A frame F starts as the identity frame (5.5) and a fov word as 0x42960000 (75.0). Let CH = Resolve(`q`+0x10) and
CAM = Resolve(`p`+0x388).

Source of F, by class id of CH (u32 at +0x30):

| CH | Source of F and fov | Counter |
|---|---|---|
| any other class | F stays identity, fov 75.0 | XF[8] + 1 |
| 0xa5a63e9b (local Player) and SCM(s32 at `q`+0x1e8) exists | F +0x40..+0x5f = the 0x20 bytes at that manager +0x4c0; fov 75.0 | XF[3] + 1 |
| 0xa5a63e9b, SCM of `q`'s screen is none | abandon | XF[4] + 1 |
| 0xf2c86c22 (net character), 0x685b80 passes its code check and returns non-zero for (CH + 0x400, F, &fov) | whatever the call left in F and in the fov word | XF[2] + 1 |
| 0xf2c86c22, code check fails (no call) or the call returns 0 | abandon | XF[4] + 1 |
| CH is none | abandon | XF[4] + 1 |

After "abandon" nothing else happens. Otherwise (rows are disjoint):

| Debug camera byte (0x17d7b10) | CAM | u64 at CAM +0xf0 | Outcome |
|---|---|---|---|
| zero | exists | `base` + 0x1ae95e0 | camera write (below) |
| zero | exists | anything else | XF[6] + 1; nothing written |
| zero | none | - | nothing written, no counter |
| non-zero | any | any | XF[5] + 1; nothing written |

Camera write: its end state is given below (F and fov as the source above left them). "Stale" = F's handle pointer
(u64 at F +8) is non-zero and `u3x_bf_handle_valid(base, F)` is 0 for that F. Store order free; camera rows from the
highest address:

| Field | Value |
|---|---|
| XF[7] | fov |
| u32 CAM +0x294 | fov |
| CAM +0x244..+0x28f | F +0x14..+0x5f |
| u32 CAM +0x240 | 0 when stale, else u32 at F +0x10 |
| u64 CAM +0x238 | 0 when stale, else u64 at F +8 |
| CAM +0x230..+0x237 | not written |

### 6.3 `u3x_follow_update(base, s, p)`: keep or change the followed player

Nothing at all happens unless all three hold: `p`+0x381 non-zero, Resolve(`p`+0x388) exists, the code check of
0x7868a0 passes. Then `u3x_follow_fx(base, s, p)` is called first, and:

- Target Q = NP(s32 at `p`+0x37c) when that index is 0..9, else none.
- Q may be kept when Present(Q), `u3h_np_alive(s, Q)` is non-zero, and at least one of: the game type is 10; the byte
  manager +0x34e is non-zero; co-op mode is on and `p`'s team is 1; Q's team equals `p`'s team.

| Q may be kept | 0x7868a0(`p`, 1, 0) | Outcome |
|---|---|---|
| yes | not called | `u3x_follow_aim(base, s, p, Q)`; no counter |
| no | non-zero | XA[16] + 1; nothing else (the game set up the new target) |
| no | 0 | `p`+0x380 = 0 and `p`+0x381 = 0 (both already 0 when the request below is made); Fixed request(s32 at `p`+0x378); XA[16] + 1 |

### 6.4 `u3x_camera_tick(base, s, p, idx)`: what the screen of `p` shows this frame

Values: T = net clock; D = s32 `p`+0x39c (death time); TM = s32 `p`+0x21c; S = s32 `p`+0x1e8; MN =
`u3x_screen_menu(base, S)`; CO = co-op mode on; HS = CO and TM is 1 (hunter side); ET = the game type is 10 and EC0
has bit value 2 clear. The calls made before these are used do not change them, so where they are read is free.

LJ (late-join cover) = this machine is late joining, and not HS, and not ET.

#### 6.4.1 Fade requests

Each condition that holds gives one call `u3h_spawn_fade(base, s, p, 1)` (0 to 3 calls per frame, identical, in any
order among themselves), before any other effect of this section:

| Condition | Extra effect |
|---|---|
| LJ | none |
| 0x746ab0 passes its code check, and (manager +0x31e is 0, or 0x746ab0(manager) returns 0) | XW + 1 |
| the byte manager +0x6a7c is non-zero | none |

0x746ab0 is called only when its code check passes and the byte manager +0x31e is non-zero.

#### 6.4.2 How far a frame goes

After the fade requests, the frame takes the first outcome of this table whose condition holds. This precedence is
observable (an outcome that applies prevents every later one) and is the one order this table imposes.

| Precedence | Condition | Outcome |
|---|---|---|
| 1 | `u3h_np_alive(s, p)` non-zero, or LJ, or the byte manager +0x6a24 non-zero | class-page dismissal (below); frame ends |
| 2 | HS, and D is 0 or Elapsed(T, D) > 1500 | `u3x_coop_spectate(base, s, p, MN)` is called; when it returns non-zero the frame ends, otherwise the rows below are checked |
| 3 | the code check of 0x7868a0 fails, or SCM(S) is none | frame ends, nothing more |
| 4 | none of the above | camera selection (6.4.3) |

`u3x_coop_spectate` is called in no other case. Class-page dismissal: only when `u3x_menu_page(MN)` is 0xd3a938b7
(the co-op class selection page): `u3x_menu_back(base, MN, 0)`, then `u3x_menu_close(base, MN)`; otherwise nothing.

#### 6.4.3 Camera selection

BL (body lost) = Elapsed(T, D) > 1500, or Resolve(`p`+0x10) is none. D = 0 has no special meaning here.

When `p`+0x381 is non-zero at this point the selection is skipped (go to stepping). Otherwise:

| BL | 0x7868a0(`p`, 1, 1) | `p`+0x381 afterwards | Resolve(`p`+0x388) | Outcome |
|---|---|---|---|---|
| yes | returned 0 | 0 | none | closest-locator camera (6.4.4); frame ends |
| yes | returned 0 | 0 | exists | stepping |
| yes | returned 0 | non-zero | any | stepping |
| yes | returned non-zero | 0 | none | `p`+0x380 = 0, SR[12] + 1, then closest-locator camera (6.4.4); frame ends |
| yes | returned non-zero | 0 | exists | `p`+0x380 = 0, SR[12] + 1, then stepping |
| yes | returned non-zero | non-zero | any | `p`+0x380 = 0, SR[12] + 1, then stepping |
| no | not called | 0 | none | frame ends, nothing done |
| no | not called | 0 | exists | stepping (6.4.5) |

("afterwards" = the byte as the call left it; `p`+0x380 is cleared only after a non-zero return, so it still holds
its old value while 0x7868a0 runs.)

#### 6.4.4 Closest-locator camera

Eligibility over NP(0)..NP(9): count those that are Present; a "living candidate" is a Present record with s32
+0x39c <= s32 +0x3a0 (signed) that is not (CO and its team is 1). `p` itself is counted like the others.

Nothing happens unless all of these hold (queries, free in count and order; all must hold before this part makes any
game call: no rebuild, no location call, no request):
- the code check of 0x10e6f30 passes;
- the code check of 0x73a4e0 passes;
- there is a living candidate, or the count is exactly 1.

Otherwise the outcome is a Fixed request(W), W being the winning index (rule below) of a freshly rebuilt locator
list (0x73a4e0(manager), one call). If that request returns 0, nothing else changes. If it returns non-zero, the end
state is `p`+0x381 = 0, `p`+0x380 = 0, `p`+0x37c = -1, and the body (Resolve(`p`+0x10), when it is an object) has
been passed to the kill function (native 57); no kill when the handle does not resolve.

Observable order: the rebuild comes before W is computed; W is computed before the request (which rebuilds the list
again on its own and uses entry W of that new list); the kill comes after the request.

Winning index: among the locator entries k with 0 <= k < N whose pointer is not null, with location from 0x10e6f30
and distance d_k = the squared horizontal distance between `p`'s position (`p`+0) and that location (the value
`u3x_xz_dist2` gives): the k with the smallest d_k wins; equal smallest distances go to the lowest k; a d_k that is
NaN, infinite or not below the largest finite float (0x7f7fffff) never wins; with no winner (N <= 0, every pointer
null, every distance excluded) W is 0.

#### 6.4.5 Stepping

FL = `p`+0x381 non-zero as it stands when stepping starts. X = s32 `p`+0x378 as it stands when stepping starts (the
request below changes it).

Timed move: when `p`+0x380 is non-zero and Elapsed(T, s32 `p`+0x384) > 1500: Fixed request(s32 `p`+0x378 + 1).
Nothing else in this part (no pad read, no flag change, no counter).

Otherwise the pad is read only when the pointer at 0x16e3188 is not null and the u32 at that object +8 is 0:
K = `u3x_pad_pressed(base, S)`; bit 0x80 = left, bit 0x20 = right.

| FL | left (0x80) | right (0x20) | Effect |
|---|---|---|---|
| any | clear | clear | none |
| yes | set | any | XA[15] + 1; 0x7868a0(`p`, 1, 0), called once; `p`+0x380 = 0, already 0 when that call is made; `p`+0x381 = 1 when that call returned non-zero (on 0 the helper does not write `p`+0x381) |
| yes | clear | set | XA[15] + 1; 0x7868a0(`p`, -1, 0), called once; `p`+0x380 = 0, already 0 when that call is made; `p`+0x381 = 1 when that call returned non-zero (on 0 the helper does not write `p`+0x381) |
| no | any | set | XA[14] + 1; Fixed request(X + 1), once; `p`+0x380 = 0 and `p`+0x381 = 0, both already 0 when that request is made |
| no | set | clear | XA[14] + 1; Fixed request(X - 1), once; `p`+0x380 = 0 and `p`+0x381 = 0, both already 0 when that request is made |

The order of the counter against the other effects of a row is free.

#### 6.4.6 End of every frame that reached stepping

`u3x_follow_update(base, s, p)`, after the stepping actions.

### 6.5 Effects versus queries

- Effects (count, arguments and the orders stated above are required): every store and counter; the calls of
  0x73a4e0, 0x101b530, 0x7868a0, native 57, the camera end (table entry 0x158), `u3h_spawn_fade`, `u3h_cam_fixed`,
  `u3x_menu_back`, `u3x_menu_close`, `u3x_coop_spectate`, `u3x_follow_fx`, `u3x_follow_aim`, `u3x_follow_update`.
- Queries (how often and in which order they are made is free; arguments as stated when made): code checks and
  `u3h_mp_code_is`, `u3h_net_coop_mode`, `u3h_net_late_joining`, `u3h_netgame_type`, `u3h_np_alive`,
  `u3x_screen_menu`, `u3x_menu_page`, `u3x_pad_pressed`, `u3x_entity_sid`, `u3x_entity_tag`, `u3x_xz_dist2`,
  `u3x_bf_handle_valid`, native 58, 0x10e6f30. Two limits: 0x746ab0 only as stated in 6.4.1; 0x685b80 only for a
  net character after its code check (its success decides the counters of 6.2).
- No game function is called when its code check (where this spec names one) fails.
- No query or call is made with a missing record or object: `u3h_np_alive` only for an existing Q, `u3x_entity_sid`
  only with an entity, 0x10e6f30 only with an entity, native 57 only with an object.

## 7. Exactness and tolerance

Nothing of this group is computed in floating point: every float-looking value (85.0, 75.0, -1.0, 1.0, locations,
frames, fov words) is a 32-bit pattern copied or stored as it is, so all of them are exact. The one decision that
depends on float values is the closest-locator choice (6.4.4). It only picks which local fixed camera is shown; the
helper sends no camera field to any peer, so bit-exact distances are not observable outside this machine. If the
code computes distances other than through `u3x_xz_dist2`, distances that differ by less than
1e-5 x max(1, |d|) count as near-ties whose winner is not judged; exactly equal distances still go to the lowest k. Integer thresholds (1500 ticks, indices, ids, bits)
are exact.

## 8. Edge cases

| Input | Result |
|---|---|
| Stepping, no timed move, not following, right pressed, `p`+0x378 = 0x7fffffff | Fixed request(-0x80000000). |
| Closest-locator search, every distance infinite | W = 0. |
| Elapsed exactly 1500 | Not "more than 5 s": no hand-off by time, BL not by time, no timed move. |
| Tick, HS, D = 0, T = 100 | Spectate asked; if it returns 0, BL only if Resolve(`p`+0x10) fails. |
| `u3x_follow_update`, followed index 10 or -1, or multiplayer byte 0 | Q is none: the "may not be kept" rows of 6.3. |
| `u3x_follow_aim`, debug byte set, net character with a view | XF[2] and XF[5] both + 1. |
| `u3x_follow_aim`, target of an unknown class | Camera gets the identity frame bytes +8..+0x5f and fov 75.0. |
| `u3x_follow_aim`, the view hands back a stale body handle | Only the handle pointer and id become 0 in the copy; bytes +0x14..+0x5f stay as the game wrote them. |
| N above 64 | Does not occur (the list holds 64 entries); not judged. |
| `u3x_cam_fixed`, spawn returns null | Handle 0 / 0, index and clock stored, SR[11] + 1, result 0. |
| `u3x_cam_fixed`, SM none, `p`+0x7a0 set | Screen-camera start does not hold; the anchor's location is fetched and the call ends with 0 (old camera ended). |
| `u3x_cam_fixed`, AI spawner without the tag | The second lookup uses A itself; if it finds S1 again, the anchor is S1 and the name id A. |
| `u3x_cam_fixed`, AI spawner unknown, N = 0 | 0 after the old camera was ended; nothing stored. |
| `u3x_cam_fixed`, A set but co-op off | A counts as 0. |
| `u3x_cam_fixed`, N = 4, `idx` = -0x80000000 | Index -0x7ffffffc, r = 0; stored -0x7ffffffc. |
| `u3x_cam_fixed`, N = 4, `idx` = 0x7fffffff | r = 3; stored 0x7fffffff. |
| `u3x_cam_fixed`, N = 4, `idx` = -8 | r = 0; stored -4. |
| `u3x_cam_fixed`, N = 4, `idx` = -5 | 0; only the list rebuilt; old camera kept. |

## 9. Examples

Stand-ins take the place of the game's functions. Locator k sits at x = 10k, y = 1, z = 0 (rotation
(0, 0, 0, 1)) unless stated; the level names locators 0, 1, 2, 3 as 0xabc0, 0xabc1, 0xabc2, 0xabc3. "list" = a
call of 0x73a4e0, "end" = the old camera ended. Where an "Effects" or "Calls" column lists queries (lookups, locations, 0x746ab0, pad read), their position in the list is not binding (6.5); only the effects are.

### 9.1 `u3x_cam_fixed`, N = 4, A = 0, spawn succeeds

| `idx` | Result | Entry used | `p`+0x378 | SR[11] |
|---|---|---|---|---|
| 0 | 1 | 0 | 0 | 1 |
| 3 | 1 | 3 | 3 | 1 |
| 4 | 1 | 0 | 4 | 1 |
| 9 | 1 | 1 | 9 | 1 |
| -1 | 1 | 3 | 3 | 1 |
| -3 | 1 | 1 | 1 | 1 |
| -4 | 1 | 0 | 0 | 1 |
| -5 | 0 | none | unchanged | 0 |
| -8 | 1 | 0 | -4 | 1 |
| -9 | 0 | none | unchanged | 0 |

Block for `idx` = 6 (entry 2, name id 0xabc2), as u32 words from +0x00: 50000064 0000abc2 00000000 42aa0000 |
bf800000 bf800000 00000000 00000000 | 41a00000 3f800000 00000000 3f800000 | 00000000 00000000 00000000 3f800000 |
four zero words | 00000101 00000000 00000000 00000000 (bytes +0x50 and +0x51 = 1). Spawned object with own id
0x77: `p`+0x388 = its slot pointer, `p`+0x390 = 0x77, `p`+0x378 = 6, `p`+0x384 = net clock, result 1. Effects in
order: list, end, spawn (the location fetch anywhere before the spawn).

### 9.2 `u3x_cam_fixed`, other cases

| Case | Effects | Result | Stored |
|---|---|---|---|
| Entry 1 null, A = 0, `idx` 1 | list | 0 | nothing; old camera kept |
| N = 0, A = 0 | list | 0 | nothing |
| One wrong byte at 0x72fb00 + 11 | none | 0 | nothing |
| One wrong byte at 0x10e6f30 (`idx` 2) | list, end, location, spawn | 1 | as usual |
| `p`+0x7a0 = 1, SM present, old camera valid, `idx` 1 | list, end, spawn; block +0x04 = 0xabc1, block +0x20..+0x3f = SM +0x4c0..+0x4df (no location fetch) | 1 | as usual |
| SM none, `idx` 1 (with or without `p`+0x7a0) | list, end, location | 0 | nothing |
| Spawn returns null, `idx` 5, clock 4242 | list, end, location, spawn (name 0xabc1) | 0 | 0x378 = 5, 0x384 = 4242, handle 0 / 0, SR[11] = 1 |
| Hunter, A = 0x1234, its tag 0x24f280a0 = 0x5678, spawner 0x5678 exists, N = 0, `idx` 3 | list, end, lookup 0x1234, lookup 0x5678, location of spawner 0x5678, spawn | 1 | block +0x04 = 0x5678; 0x378 = 3; XA[11] = 1 |
| Same, spawner 0x5678 missing, `idx` 0 | list, end, lookups 0x1234 and 0x5678, location of spawner 0x1234, spawn | 1 | block +0x04 = 0x1234; XA[11] = 1 |
| Hunter, AI spawner unknown, N = 4, `idx` 1 | list, end, lookup 0x1234, location of locator 1, spawn | 1 | block +0x04 = 0xabc1; XA[11] = 0 |
| Hunter, AI spawner unknown, N = 0 | list, end, lookup 0x1234 | 0 | nothing |
| Co-op off, team 1, `p`+0x600 set, N = 0 | list | 0 | nothing |
| Hunter, A = 0x1234 found (no tag), SM none, `idx` 1 | list, end, lookups, location | 0 | nothing stored; XA[11] = 1 |
| Hunter, A = 0x1234 would be found, N = 4, `idx` -5 | list | 0 | nothing; no lookup; XA[11] = 0; old camera kept |
| Hunter, A = 0x80000000, spawner has no tag, the lookup of 0x80000000 finds it again | list, end, two lookups with id 0x80000000 (zero-extended) | 1 | block +0x04 = 0x80000000 |

### 9.3 `u3x_follow_aim` (`q` = NP(1); `p`'s camera of the death-camera type, its frame bytes 0xee before)

| Case | Camera +0x230..+0x237 | Camera +0x238..+0x28f | +0x294 | XF [2] [3] [4] [5] [6] [7] [8] |
|---|---|---|---|---|
| Net character, view ok, view writes handle 0, fov 0x42a00000 | ee x 8 | F as the view left it (+8..+0x1f zero) | 0x42a00000 | 1 0 0 0 0 0x42a00000 0 |
| Net character, view writes a stale body handle | ee x 8 | same, handle and id zero | 0x42a00000 | 1 0 0 0 0 0x42a00000 0 |
| Net character, view returns 0 | unchanged | unchanged | unchanged | 0 0 1 0 0 0 0 |
| Net character, wrong code byte | unchanged (no view call) | unchanged | unchanged | 0 0 1 0 0 0 0 |
| Local Player on screen 1 | ee x 8 | identity bytes, then +0x270..+0x28f = SCM(1) +0x4c0..+0x4df | 0x42960000 | 0 1 0 0 0 0x42960000 0 |
| Local Player on screen 2 (no manager) | unchanged | unchanged | unchanged | 0 0 1 0 0 0 0 |
| Other class | ee x 8 | identity frame bytes +8..+0x5f | 0x42960000 | 0 0 0 0 0 0x42960000 1 |
| Net character, debug byte set | unchanged | unchanged | unchanged | 1 0 0 1 0 0 0 |
| Net character, `p`'s camera of another type | unchanged | unchanged | unchanged | 1 0 0 0 1 0 0 |
| Net character, `p`'s camera handle stale | - | - | - | 1 0 0 0 0 0 0 |
| `q`'s character stale | unchanged | unchanged | unchanged | 0 0 1 0 0 0 0 |

### 9.4 `u3x_follow_update` (`p`+0x381 = 1, camera valid, followed index 1, NP(1) Present, `p`+0x378 = 2)

| Case | Calls after `u3x_follow_fx` | End state |
|---|---|---|
| NP(1) alive, same team | `u3x_follow_aim(p, NP(1))` | XA[16] 0 |
| Other team, game type 10 / byte +0x34e set / co-op with `p` team 1 | `u3x_follow_aim` | XA[16] 0 |
| Other team, next player found | 0x7868a0(p, 1, 0) -> 1 | flags unchanged, XA[16] 1 |
| Other team, nobody to follow | 0x7868a0(p, 1, 0) -> 0, then `u3h_cam_fixed(2)` with both flags 0 | 0x381 = 0, 0x380 = 0, XA[16] 1 |
| Index 10, or NP(1) dead, or multiplayer byte 0 (next found) | 0x7868a0(p, 1, 0) -> 1 | XA[16] 1 |
| `p`+0x381 = 0, or `p`'s camera stale | none, not even `u3x_follow_fx` | nothing |

### 9.5 `u3x_camera_tick`

Net clock 10000 unless stated; manager +0x31e = 1 and 0x746ab0 returns 1 unless stated; `p` = NP(0), screen 0.

| Case | Calls / effects | End state |
|---|---|---|
| Black byte set, late joining (no co-op), +0x31e = 0; `p` alive; class page on top | fade x 3, menu back (silent 0), menu close | XW = 1 |
| Late joining, type 10, EC0 bit value 2 clear; dead 1000 ticks, body valid, no camera | 0x746ab0 | nothing (no LJ, no BL, no camera) |
| Same with EC0 bit value 2 set; page not the class page | fade x 1, 0x746ab0 | nothing more |
| HS, D = 0, spectate returns 1 | 0x746ab0, spectate | nothing more |
| HS, death exactly 1500 ticks ago | 0x746ab0 (no spectate) | nothing (no BL, no camera) |
| Dead 2000 ticks, nobody followed, +0x380 = 1; 0x7868a0(1, 1) returns 1 and sets +0x381, index 1 and a camera | 0x7868a0(p, 1, 1) while +0x380 = 1; pad read (0); follow update aims at NP(1) | 0x380 = 0, 0x381 = 1, SR[12] = 1, XF[2] = 1 |
| Body handle stale, nobody to follow, no camera, only `p` Present; `p` at the origin; locators at (x, z) = (50, 50), (3, 4), (-3, -4), (1, 1) | 0x7868a0(p, 1, 1) -> 0, list, 4 locations, `u3h_cam_fixed(3)`; inside it list, location of locator 3, spawn | 0x37c = -1, 0x378 = 3, 0x384 = 10000; no kill (body stale) |
| Same with entry 0 null and locators 1..3 at (3, 4), (-3, -4), (4, 3) (all distance 25) | `u3h_cam_fixed(1)` | 0x378 = 1 |
| Every locator distance infinite | `u3h_cam_fixed(0)` | 0x378 = 0 |
| Dead 2000 ticks, body valid, only `p` Present, +0x380 = 1, `p` at the origin | 0x7868a0(p, 1, 1) -> 0, list, 4 locations, `u3h_cam_fixed(0)` -> 1, kill(body) | 0x37c = -1, 0x380 = 0, 0x381 = 0 |
| Same, spawn returns null | ..., `u3h_cam_fixed(0)` -> 0 | no kill; 0x37c unchanged; handle 0 / 0 and 0x384 = 10000 from the spawn attempt |
| Two Present, NP(1) dead (death 0x10 > spawn 5), `p` dead | 0x7868a0(p, 1, 1) -> 0 | nothing |
| Two Present, NP(1) alive (death 5 = spawn 5) | closest-locator camera taken | as above |
| Co-op, NP(1) alive but team 1 | 0x7868a0(p, 1, 1) -> 0 | nothing |

Stepping (`p` dead 100 ticks, body valid, `p` has a camera, `p`+0x378 = 2, `p`+0x384 = 8500 unless stated):

| Case | Calls | End state |
|---|---|---|
| +0x380 = 1, `p`+0x384 = 8499 (1501 ticks) | `u3h_cam_fixed(3)` (0x381 = 0, 0x380 = 1 at the call), follow update | 0x380 = 1, 0x378 = 3, 0x384 = 10000 |
| +0x380 = 1, exactly 1500 ticks | pad read, follow update | unchanged |
| Not followed, left + right | `u3h_cam_fixed(3)` | XA[14] = 1 |
| Not followed, left | `u3h_cam_fixed(1)` | XA[14] = 1 |
| Followed (index 9), left + right, next found | 0x7868a0(p, 1, 0) -> 1; then the follow update cannot keep NP(9) (not Present): 0x7868a0(p, 1, 0) -> 1 | 0x381 = 1, XA[15] = 1, XA[16] = 1 |
| Followed, right, next not found | 0x7868a0(p, -1, 0) -> 0; follow update: 0x7868a0(p, 1, 0) -> 0, `u3h_cam_fixed(2)` | 0x381 = 0, XA[15] = 1, XA[16] = 1 |
| A menu shown (state word non-zero) | no pad read, follow update | unchanged |
| `p`+0x378 = 0x7fffffff, right | `u3h_cam_fixed(-0x80000000)`: index -0x7ffffffc, entry 0 | 0x378 = -0x7ffffffc, XA[14] = 1 |

## 10. Kept functions

These functions of the group stayed as they were (`../reimpl2/G42/part_a.cpp`, `part_b.cpp`). Section 4 says what they
answer; the details:

- **`u3x_entity_sid(base, e)`**: the name id of entity `e` in the running level. The level object (game function
  0x72fb00) has at +0x190 a pointer to its lists, there at +0x18 a pointer to the names (16 bytes each: u32 id at +0,
  entity pointer at +8) and at +0x20 their s32 count. The first matching name counts; 0 when there is none.
- **`u3x_xz_dist2(a, b)`**: the squared distance of two positions over the ground (x and z, not the height) in single
  precision, as a float pattern without a sign.
- **`u3x_bf_handle_valid(base, bf)`**: 1 while the body a bound frame hangs on is still the one it was bound to. The
  frame has the body's slot (pointer at +8) and id (u32 at +0x10); the body has its id at +0x50 and its slot number at
  +0x54 (u16; slots are 8 bytes each from the pointer at image 0x16e2f30 on). Slot, id and body must exist, the slot
  number must fit, and the ids must be equal; an id up to 0xfffe is compared with the low 16 bits only.
- **`u3x_follow_fx(base, s, p)`**: while a dead player watches others, his screen's damage effect keeps getting its update
  (effect function 0xc1ccc0) with full health (1.0), so the blood on the screen fades. The update also gets a "still
  hurt" flag: 1 while the time at s32 `p`+0x9a0 lies after the net clock, or while he has the effect 0x116b3043, or
  while the u8 at image 0x17d7b05 is set. XF[0] counts the updates, XF[1] is the last flag. Nothing happens for a
  screen other than 0 and 1, without an effect object (image 0x16fd020 + 8 x screen), or when that object's update is
  not the known function.
