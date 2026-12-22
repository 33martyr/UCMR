# G48. Player state message and spotting per screen

The code: `../reimpl2/G48/redone.cpp`, written from this text only. Section 9 describes the functions of the group
that stayed as they were.

Behaviour description: what the code must achieve. Any shape (other branches,
other helpers, other order of work) is fine as long as every rule and example holds. Offsets are hexadecimal when
written with 0x; "image X" means the address `base + X`; values are little-endian; s8 / s32 / u8 / u16 / u32 / u64 are
signed or unsigned integers of that width; a float is given as its IEEE-754 single-precision bit pattern.

## 1. Purpose

The PS4 game never builds the multiplayer **player state message** that PS3 1.19 sends many times a second for each
local player (time, animation stream, aim, stance, bound frame, weapons, lock-on, aim target).
Without it, remote players do not move on the other machines. This group restores it, and restores 1.19's
**per-screen spotting** (the Spotter perk marks enemies separately for each split-screen player):

| Function | Job |
|---|---|
| `u3x_replication` | every frame, for each local player: picks which remote slots are due for an update and sends one message to all of them |
| `u3x_send_player_state` | allocates one message, has it filled, hands it to the game's sender, releases it |
| `u3x_player_fill` | writes the player's state into a message |
| `u3x_weapons_fill` | writes the weapon part of the message |
| `u3x_spotter` | sets the spotting marks of the enemies near a player who has the Spotter perk |

The message object is passed to the game's own sender; the game's serializer turns it into bits that PS3 and PC peers
decode. So every field this group writes into the object must be exact (section 6). All of it runs on the main game
thread; no locking, no state kept between calls except what section 5 names.

## 2. What the new code must provide

Five functions with external C linkage, each marked `U3X_FN`, names and signatures exactly:

| Declaration |
|---|
| `extern "C" void u3x_spotter(uintptr_t base, void *s, uint8_t *spotter);` |
| `extern "C" void u3x_send_player_state(uintptr_t base, void *s, uint8_t *player, uint32_t mask);` |
| `extern "C" void u3x_replication(uintptr_t base, void *s, uint8_t *np, uint8_t *player);` |
| `extern "C" uint32_t u3x_player_fill(uintptr_t base, void *s, uint8_t *msg, uint8_t *pl);` |
| `extern "C" void u3x_weapons_fill(uintptr_t base, uint8_t *msg, uint8_t *pl);` |

Callers stay as they are: one-line wrappers of the helper's C part (the spotting hook, the C exports
`u3h_player_fill` and `u3h_weapons_fill`, unused wrappers) and the respawn tick of another group, which calls
`u3x_replication` once per frame for each local player. Parameters:

- `base`: game image base. `s`: the helper's state object; only passed on to `u3h_netgame`, `u3h_netgame_type` and
  `u3h_player_fill`.
- `spotter`: a net player record (4.1) of a living player; never null.
- `player`, `pl`: a character (4.3). `player` may be null in `u3x_send_player_state` and `u3x_replication`;
  `pl` is never null.
- `np`: the net player record of the local player whose state is sent; never null.
- `msg`: a message object (4.4); never null.
- `mask`: bit i set = send to net player slot i (i = 0..9).

Internal helpers are free (any number, any names). The same file keeps three namespaces named `g48a`, `g48b` and
`g48c` that hold functions of this block which stay (section 3); put new helpers in a namespace of another name or
make them file-private, and do not define the functions of section 3.

## 3. Existing project functions the new code may call

Exact declarations; declare them `extern "C"` in the part. They stay as they are.

| Declaration | Outcome |
|---|---|
| `uint32_t u3x_float_call(uintptr_t fn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);` | Runs the game function at `fn` with the four integers as arguments; the answer is the float it returns, as bits. |
| `uint8_t *u3h_spot_flags(void);` | Address of 10 bytes kept by the helper: the **screen-1 spotting marks**, one per slot (zero at start). |
| `uint8_t *u3h_netgame(uintptr_t base, void *s);` | Pointer to the record of the running net game (null when none); the game type is its s32 at +0xc. No side effect. |
| `int32_t u3h_netgame_type(uintptr_t base, void *s);` | The game type, 0 when there is no net game. No side effect. |
| `uint32_t u3h_player_fill(uintptr_t base, void *s, uint8_t *msg, uint8_t *player);` | Forwards to `u3x_player_fill` (the hop lets the C part and tests stand in). |
| `void u3h_weapons_fill(uintptr_t base, uint8_t *msg, uint8_t *pl);` | Forwards to `u3x_weapons_fill`. |
| `uint32_t u3h_np_code(uint8_t *np);` | The **net player id** of a slot record: (u32 +0x1e4 AND 0xfff), plus 0x800 when the u8 +0x1ec is non-zero and that low part is not 0, plus (s32 +0x1e8) × 0x1000, all modulo 2^32. Pure. |
| `int32_t u3h_net_now(uintptr_t base);` | Reads the net clock (s32 at image 0x17b4ca4; 1/300-second ticks). Pure. |
| `uint32_t *u3h_repl_error(void);` | Address of the **overflow word** of the animation packer: the packer makes it non-zero when its stream ran out of room. |
| `uint32_t u3h_anim_pack_full(uintptr_t base, uint8_t *msg, uint8_t *bs, uint8_t *actor, uint8_t **tabs, int32_t p5, int32_t p6);` | The **animation packer**: writes the animation state of character `actor` into the bit stream described by block `bs` (5.2, "Packing") and returns the number of bits written. Of the message it reads only bit 0x1 of the u32 at +0x148. |
| `void u3h_repl_loop(uintptr_t base, uint8_t *actor, uint8_t **tabs, uint8_t *msg, uint32_t bits);` | The **loop-back hook** of the animation decoder group (active only behind its own switch): decodes the stream just packed for a self-test. It reads the stream, `bits` and the u32 at +0x148. The helper's hook writes nothing in the message; should a stand-in change +0x144, the fill result and 5.3 follow the stored word (7.2). |
| `uint32_t u3x_distance(const uint8_t *a, const uint8_t *b);` | Distance between the positions of two records (floats at +0, +4, +8 of each) returned as float bits; 0 when the squared distance is NaN or not above the least normal single 0x00800000; infinity stays infinity. Pure. |
| `uint32_t u3x_weapon_item(uintptr_t base, uint32_t id);` | Maps a weapon id to its **weapon number** in PS3 the numbering PS3 1.19 uses (0..19 fixed weapons, 20 + k = entry k of the game's extra weapon list); 0 for an unknown id. No side effect. |
| `uint32_t u3x_weapon_mode_119(uint32_t mode);` | Converts the game's weapon mode to the numbering PS3 1.19 uses: 0 → 0, 1 → 1, 5 → 3, anything else → 4. Pure. |
| `int u3x_has_eff(uint8_t *c, uint32_t sid);` | 1 when the effect record `c` is running now carries the id `sid`, else 0. Pure. |
| `uint8_t *u3x_char_np(uintptr_t base, uint8_t *c);` | The record of the net player that controls character `c` (local player or networked character), or null (also for null `c` and while multiplayer is off). No side effect. |

From `CONVENTIONS.h`: `game_call`, `at`, `rd`, `f_less`, `f_mul`, `f_sub`, `f_add`, `f_div`,
`f_from_int`, `F_ONE`, `u3h_ext`, `U3X_FN`, `U3X_RO`.

**Diagnostic words ec[]**: the u32 array at `u3h_ext() + 0x4450` (not in CONVENTIONS.h; address it directly). ec[0]
holds two switches read here; the counters this group keeps are listed with each function. Other code reads them for
the helper's diagnostics, so they are effects.

### 3.1 Game functions (called through `game_call` unless said otherwise)

| Image address | Arguments → result | Meaning |
|---|---|---|
| 0x689d20 | through `u3x_float_call`: (image 0x17c3b78, u32 perk id, net player record or null, 0) → float | **perk value** of a player. Ids used: 0x01ca807a = Spotter radius (metres), 0x974e6226 = the aim marking value |
| 0x793280 | (net player record, u32 perk id, u32 0) → low byte non-zero = has it | **has perk**. Id used: 0x41479fa0 = the perk that protects against being spotted (**counter perk**) |
| 0xda1590 | (pointer to a u32 holding 0x14, image 0x13ac250, u64 0, image 0x13ac250) → nothing | enter the network allocation scope |
| 0xd9e990 | (u64 0x240, pointer to two u32 {0x14, 0}, u64 0x10) → pointer or null | allocate a 0x240-byte, 16-byte-aligned block |
| 0xda18b0 | () → nothing | leave the allocation scope |
| 0x7336e0 | (image 0x17cb060, message, u32 mask) → nothing | **the game's sender**: puts the message in the outgoing queue of every slot named by a set bit (it presumably takes its own hold on the message) |
| 0x6ae2a0 | (object, u32 mask) → nothing | sender the game uses for objects that are not players; it builds and queues that object's own message |
| 0x4ef790 | (s32 screen, pointer to a u64 holding a camera list address) → pointer or null | looks up, in the given list, the camera that belongs to the screen. The two lists are at image 0x17b39f0 and image 0x17b3138 |

**Calls on game objects.** "Method M" of an object O: the u64 at O + 0 points to the function table of O; the entry M bytes into
that table is called with O as its first argument, integer arguments only; "low byte / low 32 bits" says which part of its 64-bit result counts.
The game queries listed here (methods, perk value, has perk, camera lookup, `u3h_netgame`, `u3h_netgame_type`,
`u3x_char_np`, `u3x_weapon_item`, `u3x_has_eff`) have no side effects: how often they are asked and in what order is
free, but an object is only used when the rules say it exists (a null result is never called or read through).

## 4. Records and layouts

### 4.1 Slot records (net players)

Ten slots; slot i (0..9) is the record at image 0x17cb060 + 0x390 + 0x9c0·i. The **multiplayer byte** is the u8 at
image 0x17d5c61; while it is 0, no slot holds a player for the rules below. The **own record for screen n** (n = 0 or
1) is the pointer at image 0x17cb3d0 + 8·n (may be null).

| Offset | Type | Meaning |
|---|---|---|
| +0, +4, +8 | float | position x, y, z |
| +0xe1 | u8 | non-zero = joined |
| +0x1e4 | u32 | id word (low 12 bits used) |
| +0x1e8 | s32 | screen number of the player on his own machine (0 or 1) |
| +0x1ec | u8 | guest mark (enters the net player id) |
| +0x21c | s32 | team |
| +0x398 | u32 | copied to message +0x1d4 |
| +0x39c, +0x3a0 | s32 | last-death clock, last-spawn clock; the player is **down** while last-death > last-spawn |
| +0x430 | u8 | copied to message +0x1de |
| +0x5a4 | u32 | copied to message +0x1d8 |
| +0x5e4 | u8 | non-zero = leaving |
| +0x5f0 + 4·n | float | **due time**, seconds: when this machine's screen-n player next sends its state to this record (n = 0, 1) |
| +0x9a8 | s32 | aimed-at until (ticks of the clock object, 4.5) |
| +0x9ac | u32 | net player id of the player aiming at this one |
| +0x9b1 | u8 | the game's spotting mark, used for screen 0 (**screen-0 mark**) |

### 4.2 Image data

| Image address | Type | Meaning |
|---|---|---|
| 0x17b4ca4 | s32 | net clock, 1/300-second ticks (same value as `u3h_net_now`) |
| 0x17c3580 | pointer | the **clock object**; its s32 at +0xc is its time in ticks (never null while this runs) |
| 0x1b28330 | u64 | non-zero while a network session is open |
| 0x16d5b90 | table | the game's class (virtual table) of the player state message |

### 4.3 Player character `pl` / `player`

| Offset | Type | Meaning |
|---|---|---|
| +0x30 | u32 | class id (used by `u3x_char_np`) |
| +0x138 | pointer | animation controller; its pointer at +0x40 = A1; A1's pointer at +0x10 = A2; A2's u32 at +0x120 = **blend value** |
| +0x198 | pointer | state object or null; s32 at +0x50 = state number |
| +0x310 | pointer | object: method 0x70 = weapon pose id (low 16 bits) |
| +0x39c | u32 | copied to message +0x1d0 |
| +0x3a8 | u32 | copied to message +0x154 |
| +0x3b0 | 16 bytes | look direction, copied to message +0x160 |
| +0x3c0 | u32 | copied to message +0x150 |
| +0x520 | pointer | **weapon controller** WC: method 0x60 = weapon mode (low 32 bits); method 0x70 with u64 n = weapon object in slot n, or null; method 0x78 = pointer to a name text, or null; method 0x198 = a number (low 32 bits) |
| +0x528 | pointer | aim object: method 0xc8 with (pointer to a 64-byte, 16-byte-aligned, all-zero block, u32 0) answers with the character in the crosshair (null when none) |
| +0x538 | pointer | pose object or null; 0x60 bytes at +0x140 = its bound frame |
| +0x548 | pointer | object: method 0x98 = stance (low 32 bits) |
| +0x550 | pointer | move controller: method 0x80 = move mode (low 32 bits, signed) |
| +0x598 | pointer | object: method 0xa8 = a test (low byte) |
| +0x5f8 | pointer | cover object: method 0x68 = in cover (low byte); method 0x70 = second cover test (low byte) |
| +0x668 | pointer | lock-on object: method 0x60 answers with the locked-on record (null when none) |
| +0x688 | pointer | carry object: method 0x120 with u64 0 answers with the object being carried (null when none) |
| +0x6c0 | pointer | mount object or null: method 0x58 = the player's mount, or null |
| +0x1338 | u8 | non-zero = frozen |
| +0x1c20 | pointer | animation tables; only handed on (packer, loop-back hook) |
| +0x1c68 | s32 | screen number SCR |

The objects at +0x310, +0x520, +0x528, +0x548, +0x550, +0x598, +0x5f8, +0x668 and +0x688 always exist.

Weapon object: u32 +0x6ec = weapon id; u8 +0x6f0 = ammunition byte A; u8 +0x6f2 = ammunition byte B; method 0x438 =
weapon state (low byte); method 0x398 = a count (low 32 bits, signed). Lock target record: u32 at +0x98, +0x9ac,
+0x9b0. Carried object: u32 +0x30 = class id (0x310f465e = the kind that is reported); method 0xe8 = the object that
spawned it, or null (its u32 +0x28 = name id); u32 +0x440 = its own name id.

### 4.4 The message object (0x240 bytes)

Layout the game's serializer (class at image 0x16d5b90) reads. **Start value** = what `u3x_send_player_state` writes right
after allocation; **filled** = what the fill writes. "-" means not written by that step. Bytes in no row are never
written by this group: they keep the content they had when allocated (the game's serializer was not checked for
them, so writing them is not allowed either). These are +0xe..+0x13, +0x1df, +0x1e1..+0x1e3, +0x214..+0x21f and
+0x236..+0x23f. The 12 bytes +0x184..+0x18f get no start value; only the bound-frame copy of 5.2 writes them.

| Offset | Size | Encoding | Start value | Filled with (section) | On the wire (game writer) |
|---|---|---|---|---|---|
| +0x0 | 8 | u64 | base + 0x16d5b90 | - | class, not sent |
| +0x8 | 1 | u8 | 0x10 | - | kind of message |
| +0x9 | 1 | u8 | 2 | - | - |
| +0xa | 1 | u8 | 1 | - | holders of the object (5.3, release) |
| +0xb | 1 | u8 | 1 | - | - |
| +0xc | 1 | u8 | 1 | - | - |
| +0xd | 1 | u8 | 0 | - | - |
| +0x14 | 4 | float | - | time, seconds (5.2) | 11 bits (game time coder) |
| +0x18 | 300 | bytes | - | zeroed, then the animation stream (5.2) | the stream, bit count bits |
| +0x144 | 4 | u32 | - | stream bit count (5.2), rounded by 5.3 | 11 bits |
| +0x148 | 4 | u32 flags | 0 | flag bits (5.2) | values 1/2/4 in 3 bits; 8 and 0x40 as single bits |
| +0x14c | 4 | u32 | - | sender's net player id | 13 bits |
| +0x150 | 4 | u32 | - | character +0x3c0 | 5 bits |
| +0x154 | 4 | u32 | 0 | character +0x3a8 | 32 bits when +0x150 is 1..3 |
| +0x158 | 4 | u32 | 0 | stance | 3 bits when +0x150 is 1..3 |
| +0x15c | 4 | float | 0 | blend value (5.1) | 3 bits (value × 7) |
| +0x160 | 16 | 4 × u32 | - | look direction | first three words, 16 bits each, when +0x150 is 1..3 |
| +0x170 | 4 | u32 | 0x7fcccccc | bound frame, if a pose object is present | bound frame coder when +0x150 is 10 or 11 |
| +0x174 | 4 | u32 | 0x7fcccccc | bound frame | (same) |
| +0x178 | 8 | u64 | 0 | bound frame | (same) |
| +0x180 | 4 | u32 | 0 | bound frame | (same) |
| +0x184 | 12 | - | (none) | bound frame | (same) |
| +0x190 | 0x40 | 16 × u32 | 0, except 0x3f800000 at +0x1ac and at +0x1cc | bound frame | (same) |
| +0x1d0 | 4 | u32 | 0 | character +0x39c | bits 1 and 0 of the low byte |
| +0x1d4 | 4 | u32 | 0 | own record +0x398, or 0 | 32 bits when bit 0 of +0x1d0 is set |
| +0x1d8 | 4 | float | 0 | own record +0x5a4, or 0 | 8 bits (value × 255) when bit 0 of +0x1d0 is set |
| +0x1dc | 2 | u16 | 0 | weapon pose id | not sent in a player message |
| +0x1de | 1 | u8 | 0 | own record +0x430, or 0 | 8 bits |
| +0x1e0 | 1 | u8 | 0 | 1 when locked on | 1 bit |
| +0x1e4 | 4 | u32 | 0 | lock target +0x98 | 32 bits when +0x1e0 is 1 |
| +0x1e8 | 4 | u32 | 0 | lock target +0x9ac | 32 bits when +0x1e0 is 1 |
| +0x1ec | 4 | u32 | 0 | lock target +0x9b0 | 32 bits when +0x1e0 is 1 |
| +0x1f0 | 4 | u32 | 0 | weapon number, slot 0 (5.1) | 6 bits |
| +0x1f4 | 4 | u32 | 0 | weapon number, slot 1 | 6 bits |
| +0x1f8 | 4 | u32 | 0 | weapon number, slot 2 | 6 bits |
| +0x1fc | 4 | u32 | 0 | weapon number, slot 5 | 6 bits |
| +0x200 | 4 | u32 | 0 | weapon mode, 1.19 numbering | 3 bits |
| +0x204 | 4 | u32 | 1 | WC method 0x198 | 1 bit |
| +0x208 | 4 | u32 | 0 | carried object's name id | presence bit, then 32 bits |
| +0x20c | 4 | u32 | 0 | cover code (0, 1 or 2) | 2 bits |
| +0x210 | 4 | u32 | 0 | net player id of the player aimed at | presence bit, then 13 bits |
| +0x220 | 16 | bytes | 0 | - | not sent in a player message |
| +0x230 | 1 | u8 | 0 | slot 1 ammunition byte A | 8 bits |
| +0x231 | 1 | u8 | 0 | slot 0 ammunition byte A | 8 bits |
| +0x232 | 1 | u8 | 0xff | slot 1 ammunition byte B | 8 bits |
| +0x233 | 1 | u8 | 0xff | slot 0 ammunition byte B | 8 bits |
| +0x234 | 1 | u8 | 0 | slot 0 weapon state | presence bit, then 2 bits |
| +0x235 | 1 | u8 | 0 | slot 1 weapon state | 2 bits |

The wire column is for orientation only (the game's serializer and the peers' reader own it): the stream travels as
32-bit words with the most significant bit first, and a partial last 32-bit word of the animation stream does not
reach the peer intact; that is why 5.3 rounds the bit count up to a multiple of 32.

### 4.5 Clocks

Two different clocks are used. The **net clock** (image 0x17b4ca4, `u3h_net_now`) gives the message time and the send
schedule. The **clock object** (4.2) gives the aimed-at stamp.

## 5. Behaviour

### 5.1 `u3x_weapons_fill(base, msg, pl)`

Writes the weapon part of `msg` for character `pl`. **Slot n** means WC method 0x70 with u64 n (null = empty).
**number(w)** = `u3x_weapon_item(base, u32 at w + 0x6ec)`.

| Field | Result | When the condition fails |
|---|---|---|
| +0x235 | slot 1's weapon state (low byte of its method 0x438) | slot 1 empty: unchanged |
| +0x234 | slot 0's weapon state | slot 0 empty: unchanged |
| +0x233 | slot 0's ammunition byte B | slot 0 empty: unchanged |
| +0x232 | slot 1's ammunition byte B | slot 1 empty: unchanged |
| +0x231 | slot 0's ammunition byte A | slot 0 empty: unchanged |
| +0x230 | slot 1's ammunition byte A | slot 1 empty: unchanged |
| +0x20c | 0 when the low byte of cover method 0x68 is 0; otherwise 2 when the low byte of cover method 0x70 is non-zero, else 1 | (always written) |
| +0x208 | for a carried object O (carry method 0x120 with u64 0) of class 0x310f465e: the u32 at +0x28 of O's spawner (O's method 0xe8) when that is not null, else O's u32 at +0x440 | no carried object, or another class: unchanged |
| +0x204 | low 32 bits of WC method 0x198 | (always written) |
| +0x200 | `u3x_weapon_mode_119`(low 32 bits of WC method 0x60) | (always written) |
| +0x1fc | number(slot 5) | slot 5 empty: unchanged |
| +0x1f8 | number(slot 2), only when slot 2's count (method 0x398, signed) is above 0 | slot 2 empty or count ≤ 0: unchanged |
| +0x1f4 | number(slot 1) | slot 1 empty: unchanged |
| +0x1f0 | number(slot 0) | slot 0 empty: unchanged |
| +0x15c | the blend value (A2's u32 at +0x120, 4.3) | the pointer at `pl` + 0x138, A1 or A2 is null: 0, and ec[69] += 1 |

Nothing else in `msg` changes; nothing else is counted.

### 5.2 `u3x_player_fill(base, s, msg, pl)`

Writes the state of character `pl` into `msg` (prepared by 5.3) and returns the u32 at `msg` + 0x144 as it is when
the function ends. **Own record** OR = the own record for screen SCR (4.1) when SCR is 0 or 1, otherwise none (the
multiplayer byte plays no part here); "or 0" below means 0 when there is no own record (no call is made for it).

**Flag bits** are added to the u32 at +0x148 (bits already set stay set):

| Bit | Set when |
|---|---|
| 0x40 | the u8 at `pl` + 0x1338 is non-zero, or `u3x_has_eff(pl, id)` is 1 for any of 0xd69dcc37, 0x3eaffc07, 0x16b32ade |
| 0x20 | neither 0x5ec9a3e7 nor 0xe9be68ac is the effect `pl` is running now, and the move mode is 2 |
| 0x8 | the condition of bit 0x4 holds and the low byte of method 0xa8 of the object at `pl` + 0x598 is 0 |
| 0x4 | the u64 at image 0x1b28330 is non-zero, the state object exists and its state number is 3 |
| 0x2 | neither 0x5ec9a3e7 nor 0xe9be68ac is the effect `pl` is running now, and the move mode is 1 |
| 0x1 | always |

**Fields** (from the highest offset down; every one is always written unless the row says otherwise):

| Field | Value |
|---|---|
| +0x210 | aimed-at id, only under the aim rule below; otherwise unchanged |
| +0x1e0, +0x1e4, +0x1e8, +0x1ec | when the lock-on object's method 0x60 gives a record K: 1, K's u32 +0x98, +0x9ac, +0x9b0; otherwise all four unchanged |
| +0x1de | own record's u8 +0x430, or 0 |
| +0x1dc | weapon pose id: low 16 bits of method 0x70 of the object at `pl` + 0x310 |
| +0x1d8 | own record's u32 +0x5a4, or 0 |
| +0x1d4 | own record's u32 +0x398, or 0 |
| +0x1d0 | `pl`'s u32 +0x39c |
| +0x170 .. +0x1cf | when the pose object exists: a copy of its 0x60 bytes at +0x140; otherwise unchanged |
| +0x160 .. +0x16f | a copy of the 16 bytes at `pl` + 0x3b0 |
| +0x158 | low 32 bits of method 0x98 of the object at `pl` + 0x548 |
| +0x154 | `pl`'s u32 +0x3a8 |
| +0x150 | `pl`'s u32 +0x3c0 |
| +0x14c | `u3h_np_code`(own record), or 0 |
| +0x144 | the **stream bit count**: the packer's result, or 0 when the packer set the overflow word |
| +0x18 .. +0x143 | the animation stream: all 300 bytes are zero before the packer starts; afterwards they are what the packer left (also after an overflow) |
| +0x14 | time: the float value of `u3h_net_now(base)` (rounded to nearest) multiplied by the float 0x3b5a740e (about 1/300), the product rounded to nearest single precision. Exact; see 7.1 |
| weapon part | everything of 5.1, through `u3h_weapons_fill(base, msg, pl)` |

**Packing.** The packer is called once as `u3h_anim_pack_full(base, msg, B, pl, T, 1, 3)` with T = the pointer at
`pl` + 0x1c20 and B the address of a 16-byte, 16-byte-aligned **stream block**: pointer at +0 = `msg` + 0x18, u32 at
+8 = 0 (bit position), u32 at +0xc = 2400 (capacity in bits). The overflow word is 0 when the packer starts. When it is
non-zero afterwards, ec[71] += 1 and the bit count is 0. The loop-back hook is then called once as
`u3h_repl_loop(base, pl, T, msg, bit count)`.

**Aim rule.** The player **is allowed to tag** when all three hold:

- a camera exists for screen SCR (the s32 as read, whatever its value) in at least one of the two camera lists
  (3.1, 0x4ef790);
- `u3h_netgame_type(base, s)` is not 0xe;
- tagging is switched on, which is the case when either holds: the perk value 0x974e6226 of `u3x_char_np(base, pl)`
  (that record, or null) is above 0x3f7fffff as a float (NaN: not above); WC's name text (method 0x78) is not null
  and its first byte is not 0.

When tagging is allowed, the aim object's method 0xc8 gives the character aimed at; with that character's net player
record TN = `u3x_char_np(base, character)` (none when the character is null), and when TN exists:

| Effect | Value |
|---|---|
| ec[72] | += 1 |
| message +0x210 | `u3h_np_code`(TN) |
| TN's u32 +0x9ac | `u3h_np_code`(own record), or 0 |
| TN's s32 +0x9a8 | the clock object's time + 900, modulo 2^32 (3 seconds) |

No aim effect otherwise.

**Observable orders inside the fill** (each with its reason; everything else is free):

- All flag bits are in place before the packer starts (the packer reads bit 0x1) and before the loop-back hook
  (it reads the whole word).
- The 300 stream bytes are zero and the overflow word is 0 before the packer starts; the overflow word is read after
  it returns.
- +0x144 holds the final stream bit count before the loop-back hook is called (the hook is handed the same value).

### 5.3 `u3x_send_player_state(base, s, player, mask)`

`player` null: nothing at all (no game call, no counter). Otherwise a single message goes through allocation, fill,
send and release.

| Outcome | Rule |
|---|---|
| ec[65] | = mask when the message was sent |
| ec[64] | += 1 when the message was sent |
| ec[63] | = F when F is above it (largest count so far) |
| ec[62] | = F |
| ec[61] | += 1 for every message allocated (sent or not) |
| release | subtract 1 from the u8 at +0xa; if that leaves 0, call method 8 of the message (sole argument: the message) |
| send | when F is not 0: one call 0x7336e0(image 0x17cb060, msg, mask); nothing is sent when F is 0 |
| bit count | when R is not 0, the u32 at +0x144 becomes the smallest multiple of 32 that is not below R, except that an R above 0xffffffe0 gives 0 (table 7.2); when R is 0, +0x144 is left as the fill left it. The **final count** F is that rounded value (0 when R is 0) |
| fill | `u3h_player_fill(base, s, msg, player)` once; its result is the **raw count** R |
| start values | every "start value" of 4.4 |
| allocation | one call of 0xd9e990 (arguments of 3.1); when it gives null, nothing else of this table happens |
| allocation scope | entered once (0xda1590 with the arguments of 3.1) and left once (0xda18b0), also when the allocation gave null |

**Required orders** (each with its reason; everything else is free):

- Allocation happens inside the allocation scope: enter, then allocate, and leave only after the release (the game's
  allocator expects its scope around the allocation and the release).
- The start values are written before the fill (the fill adds flag bits to +0x148 and leaves some fields as they
  are).
- The send comes after the bit count is stored and the message is complete (the game's sender queues it as it is).
- The release comes after the send (the game's sender is assumed to take its own hold on the message; releasing first
  could free it).

### 5.4 `u3x_replication(base, s, np, player)`

Runs the send schedule of local player record `np` with character `player`.

**Off** (nothing happens, no counter): bit 0x100 of ec[0] is set; or `player` is null; or the pointer at `player` +
0x138 is null. Otherwise ec[60] += 1 and the rules below apply.

NOW = the net clock in seconds, defined exactly like message +0x14 (5.2) from the s32 at image 0x17b4ca4. SCR = the
s32 at `np` + 0x1e8.

**Which slots take part.** Slot record Q (i = 0..9; `np` itself included) takes part unless one of these holds:

| Not taking part when |
|---|
| SCR is neither 0 nor 1 (then no slot takes part) |
| Q's s32 +0x1e8 is 1 (a remote second-screen player gets his updates through the first-screen player of his machine) |
| Q's u8 +0x5e4 is non-zero |
| Q's u8 +0xe1 is 0 |
| the multiplayer byte is 0 |

**Distance of a taking-part slot.** D = `u3x_distance(Q, np)`. Q's **pair id** is (Q's u32 +0x1e4 AND 0xfff), plus
0x1000 when Q's s32 +0x1e8 is 0. When the pair id is not 0 and some slot record's net player id (`u3h_np_code`)
equals it, the lowest such slot is Q's **pair**, whatever its joined / leaving bytes say; D becomes the smaller of D
and `u3x_distance(pair, np)`. No such slot: D stays.

**Due.** W = Q's due time for screen SCR (float at Q + 0x5f0 + 4·SCR). Q is **due** unless NOW < W as floats (so a
NaN W is due, and W equal to NOW is due). For each due Q:

- bit i is set in the send mask;
- W is replaced by NOW + I(D) seconds, where I(D) is the **send interval**: 1/15 s for D ≤ 15 (metres), 1/8 s for
  D ≥ 30, and 1 / (15 − 7·(D − 15)/15) s in between (15 updates per second near, falling linearly with distance to 8
  per second). Tolerance: section 7.3.

A Q that is not due keeps its W; the due time of the other screen (Q + 0x5f0 + 4·(1 − SCR)) never changes.

**Sending.** Mask 0: nothing more. Otherwise, in this order:

1. the outcome of 5.3 with (`base`, `s`, `player`, mask);
2. when the pointer at `player` + 0x6c0 is not null and its method 0x58 gives an object: 0x6ae2a0(that object, mask)
   and ec[73] += 1. This also happens when step 1 sent nothing (final count 0).

This order is observable: both messages go to identical slots through the game's queue, and peers receive the
player's message before the mount's state.

### 5.5 `u3x_spotter(base, s, spotter)`

Called for a living player record `spotter` that may have the Spotter perk. ec[50] += 1 on every call.

**Guard.** Nothing more happens unless both game functions at image 0x689d20 and image 0x793280 match their
expected 12-byte signatures (they protect against a different game build). These are the read-only words
`value_fn_code` and `booster_fn_code` the helper already has in `r2_G48::g48a`; the new code has no copy of its own.

**Radius.** R = the perk value 0x01ca807a of `spotter` (3.1, 0x689d20 with `spotter` as the record). Nothing more
happens unless 0 < R as floats (zero, negative and NaN radius: no marks).

**Screens.** Screen 0 always; screen 1 too unless bit 0x80 of ec[0] is set ("one screen"). The mark of slot i for
screen 0 is the record's u8 +0x9b1; for screen 1 it is byte i of `u3h_spot_flags()`.

**Targets.** Slot record T (i = 0..9) is a **candidate** unless:

| Not a candidate when |
|---|
| T is down (last-death clock > last-spawn clock, signed) |
| T has the same team as `spotter` (s32 +0x21c equal), except while the net game is the no-teams type (`u3h_netgame` not null and its s32 +0xc is 0xe) |
| T is `spotter` itself |
| the multiplayer byte is 0 |

For each candidate and each screen n in use, the mark of (T, n) becomes 1 and ec[51 + n] += 1 when all hold:

| Condition |
|---|
| only when both screens are in use: the own record for screen n (4.1) is null or does not have the counter perk |
| T is **inside** the radius: its squared distance to `spotter` is below R² (section 7.4) |
| the mark is 0 now (a mark that is already set stays and is not counted) |
| T does not have the counter perk (0x793280 with 0x41479fa0) |

No other mark changes; marks are never cleared here.

## 6. Exactness for peers

The object fields of 4.4 are copies of game values (bit for bit, same width), results of the functions of section 3,
or small fixed codes given in 5.1 / 5.2 (lock mark 1, cover code (0, 1 or 2)), except three computed values:

- +0x14, the time: exact, as defined in 5.2 (examples 7.1);
- +0x144, the bit count: exact integer rules (5.2, 5.3; examples 7.2);
- +0x148, the flags: exact bit rules (5.2; examples 7.5).

The fields the fill leaves "unchanged" keep the start values of 4.4, which are themselves exact. The order in which
fields are written is free apart from the orders named in 5.2 and 5.3.

## 7. Examples

### 7.1 Message time +0x14 from net clock ticks

| Ticks | +0x14 | Value |
|---|---|---|
| 0 | 0x00000000 | 0 |
| 1 | 0x3b5a740e | 0.0033333334 |
| 3 | 0x3c23d70a | 0.01 |
| 300 | 0x3f800000 | 1 |
| 3000 | 0x41200000 | 10 |
| 12345 | 0x4224999a | 41.15 |
| 100000 | 0x43a6aaab | 333.33334 |
| 1000003 | 0x4550557f | 3333.3435 (dividing by 300.0 instead gives 0x4550557e: wrong) |
| 16777217 | 0x475a740e | 55924.055 |
| −1 | 0xbb5a740e | −0.0033333334 |
| −300 | 0xbf800000 | −1 |
| 2147483647 | 0x4ada740e | 7158279 |
| −2147483648 | 0xcada740e | −7158279 |

### 7.2 Bit count (5.2 and 5.3)

| Packer result | Overflow word | Loop-back hook | Fill returns | +0x144 at the end | Sent | ec[62] |
|---|---|---|---|---|---|---|
| 100 | 0 | - | 100 | 128 | yes | 128 |
| 31 | 0 | - | 31 | 32 | yes | 32 |
| 2400 | 0 | - | 2400 | 2400 | yes | 2400 |
| 100 | 0 | sets +0x144 to 33 | 33 | 64 | yes | 64 |
| 0 | 0 | - | 0 | 0 | no | 0 |
| 100 | set by the packer | - | 0 | 0 | no (ec[71] += 1) | 0 |

More rounding pairs (raw → final): 1 → 32, 32 → 32, 33 → 64, 0xffffffe0 → 0xffffffe0, 0xffffffe1 → 0 (not sent).

### 7.3 Send schedule

Tolerance: a stored due time may differ from the values below by at most 4 units in the last place; the clamped ends
(D ≤ 15 and D ≥ 30) give NOW + 1/15 and NOW + 1/8 within the same tolerance.

NOW = 3000 ticks (10 s, 0x41200000), one remote slot at distance D from `np`, W before = 0:

| D (m) | W after | W after (value) | updates per second |
|---|---|---|---|
| 0, 1, 10, 15 | 0x41211111 | 10.066667 | 15 |
| 16 | 0x412119d6 | 10.068808 | 14.53 |
| 20 | 0x4121435e | 10.078947 | 12.67 |
| 22.5 | 0x4121642d | 10.086957 | 11.5 |
| 25 | 0x41218c63 | 10.096774 | 10.33 |
| 30, 31, 50, 1e30 | 0x41220000 | 10.125 | 8 |
| position NaN (distance 0) | 0x41211111 | 10.066667 | 15 |
| position +infinity | 0x41220000 | 10.125 | 8 |

Other clocks (W before = −infinity):

| Ticks | D = 0 | D = 22.5 | D = 40 |
|---|---|---|---|
| 0 | 0x3d888889 | 0x3db21643 | 0x3e000000 |
| 1 | 0x3d8f5c29 | 0x3db8e9e3 | 0x3e0369d0 |
| 299 | 0x3f881b4f | 0x3f8ab42a | 0x3f8f92c6 |
| 300000 | 0x447a0444 | 0x447a0591 | 0x447a0800 |
| 9000000 | 0x46ea6022 | 0x46ea602d | 0x46ea6040 |
| −3000 | 0xc11eeeef | 0xc11e9bd3 | 0xc11e0000 |

Taking part and due (NOW = 0x41200000, all ten slots at distance 0, joined, +0x1e8 = 0, SCR = 0, W = 0 unless
listed):

| Slot | Setup | Due → W after |
|---|---|---|
| 0 | `np` itself | yes → 0x41211111 |
| 1 | - | yes → 0x41211111 |
| 2 | W = 0x41200200 (later than NOW) | no, W stays 0x41200200 |
| 3 | W = 0x41200000 (equal to NOW) | yes → 0x41211111 |
| 4 | W = NaN 0x7fc00000 | yes → 0x41211111 |
| 5 | screen-1 W = 0x41300000 (screen-0 W = 0) | yes → screen-0 W 0x41211111, screen-1 W stays 0x41300000 |
| 6 | not joined | no part |
| 7 | leaving | no part |
| 8 | +0x1e8 = 1 | no part |
| 9 | - | yes → 0x41211111 |

Mask 0x23b; one message sent with mask 0x23b; ec[60] = 1, ec[61] = 1, ec[64] = 1, ec[65] = 0x23b.

| Case | Outcome |
|---|---|
| plain world (the line above the slot table, without its setups), `np`'s +0x1e8 = 1 (SCR 1), every screen-0 W = +infinity | slot 0 (`np`, +0x1e8 = 1) has no part; slots 1..9 due by their screen-1 W; mask 0x3fe |
| SCR = 2 | no slot takes part; ec[60] = 1, nothing sent |
| multiplayer byte 0 | ec[60] = 1, nothing sent |
| ec[0] bit 0x100 set, or `player` null, or `player` + 0x138 null | nothing at all, ec[60] unchanged |

Pairs (slot 2: id word 0x25, +0x1e8 = 0, 30 m away, so its pair id is 0x1025; other slots not joined unless listed):

| Other records | Slot 2's W after |
|---|---|
| slot 7: id word 0x25, +0x1e8 = 1 (id 0x1025), at 5 m | 0x41211111 (distance 5) |
| slot 7 as above, at 40 m | 0x41220000 (distance 30) |
| slot 5 (id 0x1025) at 40 m and slot 7 (id 0x1025) at 1 m | 0x41220000 (slot 5 is the pair: lowest slot) |
| slot 7 with guest mark set (id 0x1825), at 1 m | 0x41220000 (no pair) |
| slot 2's id word 0x1000 (low part 0, pair id 0x1000); slot 7 id word 0, +0x1e8 = 1 (id 0x1000) at 1 m | 0x41211111 |
| slot 7 (id 0x1025) at a NaN position | 0x41211111 (its distance is 0) |

Mount (slots 0 and 1 due, mask 0x3):

| Mount object | Fill result | Effects in order |
|---|---|---|
| gives an object | 64 | player message sent (mask 0x3), released, context left; then 0x6ae2a0(object, 0x3); ec[73] = 1 |
| gives null | 64 | player message only; ec[73] = 0 |
| gives an object | 0 | no player message (allocated and released); then 0x6ae2a0(object, mask); ec[73] = 1 |

### 7.4 Spotting

Tolerance of "inside": when the squared distance and R² differ by less than one part in 10^6 the result may go
either way, except that equal values are never inside (exactly representable example below) and a NaN or infinite
squared distance is never inside.

Spotter = slot 0 at (0, 0, 0), team 0; other slots at (1000 + 100·i, 0, 0), team (i AND 1); R = 10.0; game type 3;
nobody has the counter perk; all marks 0; the own records of both screens null unless listed. "Marks" lists slots
0..9.

| Case | Screen-0 marks | Screen-1 marks | ec[50], ec[51], ec[52] |
|---|---|---|---|
| slot 1 at (3, 4, 0) | 0100000000 | 0100000000 | 1, 1, 1 |
| slot 1 at (6, 8, 0) (exactly 10 m), slot 3 at (6, 7.99, 0) | 0001000000 | 0001000000 | 1, 1, 1 |
| slot 2 (team mate) at (1, 0, 0), game type 3 | 0000000000 | 0000000000 | 1, 0, 0 |
| slot 2 (team mate) at (1, 0, 0), game type 0xe | 0010000000 | 0010000000 | 1, 1, 1 |
| slot 2 (team mate) at (1, 0, 0), no net game | 0000000000 | 0000000000 | 1, 0, 0 |
| slots 1 and 3 at (1, 0, 0); slot 1 down (10 > 5); slot 3 clocks 5 and 5 | 0001000000 | 0001000000 | 1, 1, 1 |
| slot 1 at (1, 0, 0) with the counter perk | 0000000000 | 0000000000 | 1, 0, 0 |
| slot 1 at (1, 0, 0); own record for screen 0 = slot 4 with the counter perk; of screen 1 = slot 6 | 0000000000 | 0100000000 | 1, 0, 1 |
| slot 1 at (1, 0, 0); own record for screen 0 null; of screen 1 = slot 6 with the counter perk | 0100000000 | 0000000000 | 1, 1, 0 |
| ec[0] bit 0x80 set; slot 1 at (1, 0, 0); own record for screen 0 = slot 4 with the counter perk | 0100000000 | 0000000000 | 1, 1, 0 |
| slots 1 and 3 at (1, 0, 0); screen-0 mark of slot 1 and screen-1 mark of slot 3 already 1 | 0101000000 | 0101000000 | 1, 1, 1 |
| multiplayer byte 0, slot 1 at (1, 0, 0) | 0000000000 | 0000000000 | 1, 0, 0 |
| R = 0, R = −5, R = NaN (slot 1 at 1 m) | 0000000000 | 0000000000 | 1, 0, 0 |
| R = +infinity; slot 1 at (1e30, 0, 0); the others as set up | 0001010101 | 0001010101 | 1, 4, 4 |
| slot 1 at (NaN, 0, 0) | 0000000000 | 0000000000 | 1, 0, 0 |
| either guard signature does not match | 0000000000 | 0000000000 | 1, 0, 0 (no game call at all) |

In the infinite-radius row slot 1's squared distance overflows to infinity and is therefore not inside.

### 7.5 Flags (+0x148, start value 0)

| Session word | State number | 0xa8 test low byte | No-move effect current | Move mode | Frozen / held | +0x148 |
|---|---|---|---|---|---|---|
| 1 | 3 | 0 | no | 1 | no | 0x0f |
| 0 | 3 | 0 | no | 1 | no | 0x03 |
| 1 | state object null | (not used) | no | 1 | no | 0x03 |
| 1 | 2 | (not used) | no | 1 | no | 0x03 |
| 1 | 3 | 0 | no | 2 | no | 0x2d |
| 1 | 3 | 1 | 0xe9be68ac | 1 | frozen byte 1 | 0x45 |
| 1 | 3 | 0 | no | 1 | held effect 0x3eaffc07 | 0x4f |

### 7.6 Whole messages as sent (input → bytes)

The allocation came back filled with 0xee, so "ee" marks bytes this group never writes. Bytes +0..+7 hold
`base` + 0x16d5b90.

**Example A.** Net clock 3000; session word 1; SCR 0; own record for screen 0 = slot 0 with id word 0x10, +0x1e8 = 0,
guest mark 1 (id 0x810), +0x430 = 0x43, +0x398 = 0x39839839, +0x5a4 = 0x3f400000. Character: +0x3c0 = 2, +0x3a8 =
0xa8a8a8a8, look direction 0x3f800000 0x3f800001 0x3f800002 0x3f800003, +0x39c = 3, state number 3, 0xa8 test gives
0x100, move mode 1, stance method gives 0x100000004, pose id method gives 0x12345, bound frame words 0xb0000000 +
offset (0, 4, .. 0x5c), no lock, blend value 0x3f000000, all weapon slots empty, weapon mode 5, WC 0x198 gives 0,
nothing carried, in cover with second test 0, no name text, aim marking value 0. Packer: 100 bits, writing bytes 0x10
.. 0x1c at +0x18 .. +0x24. Mask 0x6.

```
000: <base + 0x16d5b90>  10020101 0100eeee eeeeeeee 00002041 10111213 14151617
020: 18191a1b 1c000000 00000000 ... (zero up to +0x143)
140: 00000000 80000000 0f000000 10080000 02000000 a8a8a8a8 04000000 0000003f
160: 0000803f 0100803f 0200803f 0300803f 000000b0 040000b0 080000b0 0c0000b0
180: 100000b0 140000b0 180000b0 1c0000b0 200000b0 240000b0 280000b0 2c0000b0
1a0: 300000b0 340000b0 380000b0 3c0000b0 400000b0 440000b0 480000b0 4c0000b0
1c0: 500000b0 540000b0 580000b0 5c0000b0 03000000 39988339 0000403f 452343ee
1e0: 00eeeeee 00000000 00000000 00000000 00000000 00000000 00000000 00000000
200: 03000000 00000000 00000000 01000000 00000000 eeeeeeee eeeeeeee eeeeeeee
220: 00000000 00000000 00000000 00000000 0000ffff 0000eeee eeeeeeee eeeeeeee
```

Send call: (image 0x17cb060, message, 0x6) with +0x144 = 128; then release; ec[61..65] = 1, 128, 128, 1, 6.

**Example B.** As A, plus: slot 0 weapon id = fixed number 3's id, ammunition bytes A/B 0x30/0x32, state method gives
0x102; slot 1 weapon id 0x2daa4324, bytes 0x31/0x33, state 2; slot 2 weapon = extra list entry 2, count 1; slot 5
weapon id = fixed number 11's id; weapon mode 1; WC 0x198 gives 7; carried object of class 0x310f465e whose spawner
has name id 0x28282828 (own name id 0x44044044); second cover test 1; lock target with 0x98989898, 0x9ac9ac9a,
0x9b09b09b; name text "cam"; camera only in the second list; aimed at a networked character whose record is slot 3
(id 0x13); held effect 0x3eaffc07; packer 2400 bits (bytes 0x10, 0x11, .. counting up, wrapping after 0xff); clock
object time 5000.

```
140: 38393a3b 60090000 4f000000 10080000 02000000 a8a8a8a8 04000000 0000003f
1c0: 500000b0 540000b0 580000b0 5c0000b0 03000000 39988339 0000403f 452343ee
1e0: 01eeeeee 98989898 9aacc99a 9bb0099b 03000000 13000000 16000000 0b000000
200: 01000000 07000000 28282828 02000000 13000000 eeeeeeee eeeeeeee eeeeeeee
220: 00000000 00000000 00000000 00000000 31303332 0202eeee eeeeeeee eeeeeeee
```

(Rows +0x160 .. +0x1bf as in A.) Slot 3 afterwards: +0x9a8 = 5900, +0x9ac = 0x810. ec[72] = 1; ec[62] = 2400.

**Example C.** As A, but SCR 2 (no own record), no pose object, state number 2:

```
140: 00000000 80000000 03000000 00000000 02000000 a8a8a8a8 04000000 0000003f
160: 0000803f 0100803f 0200803f 0300803f cccccc7f cccccc7f 00000000 00000000
180: 00000000 eeeeeeee eeeeeeee eeeeeeee 00000000 00000000 00000000 00000000
1a0: 00000000 00000000 00000000 0000803f 00000000 00000000 00000000 00000000
1c0: 00000000 00000000 00000000 0000803f 03000000 00000000 00000000 452300ee
```

The perk value 0x974e6226 may be asked for a null record here (`u3x_char_np` of a local character with SCR 2 is null).

**Example D (5.1 alone).** On a block filled with 0xee: slots 0, 1, 5 empty; slot 2 weapon with count 0; A1 null;
carried object of class 0x310f465e without spawner, own name id 0x44044044; cover method 0x68 gives 0x100 (low byte 0);
weapon mode 5; WC 0x198 gives 0. Result: +0x15c = 0 (ec[69] += 1), +0x200 = 3, +0x204 = 0, +0x208 = 0x44044044,
+0x20c = 0; every other byte stays 0xee (+0x1f0 .. +0x1fc and +0x230 .. +0x235 included).

Weapon numbers used above (with fixed number 18 holding the same id as number 11): id 0 → 0, number 3's id → 3,
number 11's id → 11, 0x2daa4324 → 19 (0x13), extra entry 2 → 22 (0x16), unknown id without extra list → 0.

### 7.7 Other edges

| Input | Outcome |
|---|---|
| `u3x_send_player_state` with `player` null | no game call, no counter |
| allocation gives null | enter, allocate, leave; nothing else; no counter |
| aim object gives a local character whose screen is 1 (own record for screen 1 = slot 1), marking on by perk value 1.0 (0x3f800000), camera in the first list | +0x210 = slot 1's id; slot 1's +0x9a8 = clock object time + 900, +0x9ac = sender's id; ec[72] += 1 |
| marking perk value 0x3f7fffff (name text null) | no aim effect |
| game type 0xe (name text "x") | no aim effect |
| aim object gives null, or a character without a net player record | no aim effect |
| clock object time 0x7fffff00 | +0x9a8 = 0x80000284 (wraps) |

## 8. Helper build constraints

- The part is compiled with the flags at the top of `CONVENTIONS.h`: freestanding x86-64, no SSE in compiler output,
  no library. Float work only through the `f_*` tools on bit patterns; no float or double passed between
  non-inlined functions.
- No library calls may appear: clearing the 300 stream bytes and the 64-byte aim block, and copying the bound frame
  and look direction, must not compile into `memset` / `memcpy` calls (check the object file's undefined symbols:
  only the functions of section 3 and `u3h_ext`).
- The stream block and the aim block live on the stack, 16-byte aligned.
- No string literals; no static tables of game values (the two guard signatures of 5.5 are existing data).
- Each of the five functions is `extern "C"` and `U3X_FN`; their declarations elsewhere in the file and in the C
  part must keep matching section 2.

## 9. Kept functions

These functions of the group stayed as they were (`../reimpl2/G48/part_a.cpp`, `part_b.cpp`, `part_c.cpp`). Section 3 says
what `u3x_distance`, `u3x_weapon_item`, `u3x_weapon_mode_119`, `u3x_has_eff` and `u3x_char_np` answer. Details and the
other four:

- **`u3x_weapon_fixed_id(base, index)`**: the weapon id of a fixed weapon number: 0 to 18 from the game's own list (u32 at
  image 0x13a6170 + 4 x index), 19 = 0x2daa4324 (the one fixed weapon PS3 1.19 added), above that 0.
- **`u3x_weapon_item(base, id)`**: numbers from 20 on are places in the game's extra weapon list (script symbol 0x9e354807
  through game function 0x11f2e30: s32 count at +0, pointer to the ids at +8). The first fit counts, fixed numbers first.
- **`u3x_char_np(base, c)`**: by the class of the character (u32 at +0x30): a local player (0xa5a63e9b) by his screen
  number at +0x1c68 (0 or 1: pointer at image 0x17cb3d0 + 8 x screen), a character of another machine (0xf2c86c22) by
  the player id at +0x3f8 (`u3h_np_by_id`; id 0 = none), any other class none.
- **`u3x_has_eff(c, sid)`**: the running effect hangs on +0x80 of the character (pointer to a pointer to the entry, its
  definition at +0x10, the id there at +0x18).
- **`u3x_spot_flag(base, np)`**: the spotting mark of `np` for the screen that is being drawn: on screen 1 (s32 at +0x1d0 of
  the object the pointer at image 0x1806480 names) the helper's mark of the slot (`u3h_spot_flags`), otherwise the
  record's u8 +0x9b1. With "one screen" (bit 0x80 of ec[0]) it is always the record's. ec[53] counts the screen 1
  questions.
- **`u3x_spot_read(base, np)`**: puts that mark (0 without a player) into ec[54], where the hook stub picks it up.
- **`u3x_spot_clear(base, np)`**: clears the screen 1 mark of `np`; for null the marks of all slots whose player is not
  leaving (u8 +0x5e4 = 0).
