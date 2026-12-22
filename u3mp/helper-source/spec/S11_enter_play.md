# S11. Entering play: popup, stage fade, menu close, kit parts

Behaviour description: what the code must achieve, not how. The code: `../reimpl2/S11/part.cpp`. Three functions:

- `u3x_close_popup` closes the menu's open popup the way the game's own "close popup" does.
- `mm_play::enter_play` makes the effects of the game's match loading page when it switches the menu into play: it
  closes the popup, starts the fade over the stage logout and closes the menu. A guest whose loading-page step was
  skipped (it reached play through the host's StartGame) gets these effects from it, so it still gets its HUD and
  in-game sound.
- `mm_play::redress` puts a character's worn kit parts on again, so that parts whose packages were not loaded when
  the character was built are drawn once those packages are in. It uses the same game calls as the lobby re-dress.

Nothing in this group logs, allocates or keeps state between calls.

## 1. Conventions

- `base` is the load address of the game image. Every game address here (data or function) is an offset
  that is added to `base`.
- **Valid pointer**: its value is at least 0x10000, below 2^47 and a multiple of 8. A pointer that is not valid is
  never followed or called.
- **Usable name**: a `const char *` whose value is at least 0x10000 and below 2^47 (no alignment needed) and whose
  first character is not 0. Null, small, too high and empty names are not usable.
- **Virtual slot at byte X**: a game object starts with a pointer to its function table. "Slot at byte X" is the
  function pointer stored X bytes into that table. It is called with the object as the first argument, followed by
  the listed arguments.
- Integers are little-endian. "u32", "s32" and "u64/pointer" are 4, 4 and 8 bytes.
- Floats are given as their IEEE-754 single bit pattern. Where one is given, it is the exact value
  to write.

## 2. Interfaces the new code must provide

Every function carries the project's `U3X_FN` attribute, which puts it in section `.text.ext` and marks it noinline.

```
extern "C" U3X_FN void u3x_close_popup(uint8_t *menu,
                                       void (*sound)(int sound),
                                       void (*note)(void *menu, int kind, uint32_t id));
```
- C linkage. `u3_lan_profiles.cpp` declares it with hidden visibility and calls it with
  `menu = base + 0x17bd080`, `sound = base + 0x651fa0`, `note = base + 0x6531f0`.
- The two callback parameters must accept exactly these signatures: `sound` is `void (*)(int)` and `note` is
  `void (*)(void *, int, uint32_t)`.

```
namespace mm_play {
U3X_FN void enter_play(uintptr_t base);
U3X_FN void redress(uintptr_t base, uint8_t *ch);
}
```
- C++ linkage, in the named namespace `mm_play` at file scope (not inside an anonymous namespace). The rest of
  `mm_play` calls them: the per-frame tick calls `enter_play`, and the kit tick calls `redress`.
- The part comes after the rest of `mm_play`, which already has these constants (offsets from `base` unless they are
  ids): `MENU = 0x17bd080`, `EMPTY_TEXT = 0x13ac250`, `NAME_ID_FN = 0x1702720`, `FN_651FA0 = 0x651fa0`,
  `FN_6531F0 = 0x6531f0`, `FN_6534E0 = 0x6534e0`, `FN_F23970 = 0xf23970`, `FN_125FDB0 = 0x125fdb0`,
  `FN_1266080 = 0x1266080`, `FN_SET_PART = 0xbc8630`, `FN_SET_PART_REBUILD = 0xbcb7c0`, `FN_LOOK_COLOURS = 0xbc9e50`,
  `KEY = 0x6e51b48f`, `MODEL_CHANGED = 0x80e056d1`, `PARTS = 11`, `CH_PARTS = 0x1b80`.
- One existing function is used: `extern "C" void *u3x_dc_type_object(uintptr_t base, uint32_t key);` gives the game's
  type object of a key, or null (`G40_respawn.md`, section 10).

## 3. Game records

### 3.1 Menu object (`base + MENU`, the frontend menu)

| Offset | Size | Meaning |
|---|---|---|
| +0x8 | u32 | menu state: 0 = idle, 5 = closing, 6 = closed, other values = shown or in transition |
| +0x898 | pointer | the open popup (a page object). Null means no popup is open. |
| +0x8a0 | pointer | the popup closed last |
| +0x8b0 | pointer array, 160 entries of 8 bytes (up to +0xdb0) | the page stack |
| +0xdb0 | s32 | index of the top entry of the page stack |
| +0xdb4 | u32 | transition timer |
| +0xdb8 | u32 (float bit pattern) | transition speed |

### 3.2 Page / popup object

| Offset | Size | Meaning |
|---|---|---|
| +0x0 | pointer | function table. The virtual slot at byte 0x30 (the 7th function) is "set active": (page, int on), where 1 = active and 0 = inactive. |
| +0x10 | u32 | page id, used as the id in the close report |

### 3.3 Character object (the `ch` argument of `redress`)

| Offset | Size | Meaning |
|---|---|---|
| +0x0 | pointer | function table. The virtual slot at byte 0x1f8 takes no extra arguments and returns the character's sub-object (a pointer, may be null). |
| +0x1b80 (`CH_PARTS`) | 11 x pointer | worn part names, one per slot 0..10 (`const char *`) |

Sub-object: the virtual slot at byte 0x38 takes (sub, u32 message). Message 0x80e056d1 (`MODEL_CHANGED`) means
"the model changed".

### 3.4 Game data

`base + EMPTY_TEXT`: the game's own empty string. This exact address is what is passed to the game for a missing
part name; a different empty string is not equivalent.

## 4. Game functions

All of these are at `base + constant`, except where noted.

| Constant | Role | Arguments | Result |
|---|---|---|---|
| `FN_651FA0` | menu sound | (int sound id). 0xd = the close sound. | none |
| `FN_6531F0` | menu report | (menu, int kind, u32 id). Kind 3 = "popup closed", id = that popup's page id. | none |
| `FN_F23970` | event init | (event record, 0, 0) makes the record an empty event | none |
| `FN_6534E0` | menu notify | (menu, event record, int phase) tells the menu's listeners about a state change. Phase 3 = before the change, 0 = after it. | none |
| `FN_125FDB0` | DC object of a process | (process object or null, 0x9f2aeafb, 0xd3b86d60) returns that process's DC object, which is the fade target | pointer or null |
| `FN_1266080` | DC object command | (target, int command 2, pointer to s32 150, 0): command 2 with 150 ticks (300 Hz, half a second), the fade that covers the stage logout | none |
| `NAME_ID_FN` | name hash | NOT a function address: `base + NAME_ID_FN` holds a pointer to the game's name-hash function. It is called with (int 0, const char *name, int 1). | u32 name id (unused here) |
| `FN_SET_PART` | put on a part | (character, const char *name, int slot) for slots 0..9; no rebuild | none |
| `FN_SET_PART_REBUILD` | put on the last part and rebuild | (character, const char *name, int 10). Puts part 10 on, then rebuilds the model from all eleven parts. | none |
| `FN_LOOK_COLOURS` | apply look colours | (character) | none |

These are virtual slots, not addresses: page "set active" (byte 0x30), character "sub-object" (byte 0x1f8) and
sub-object "message" (byte 0x38). See section 3.

Menu state 5 is "closing" and the {150} command is the fade over the stage logout. The result of `FN_125FDB0` is used as
an object pointer: tested as a valid pointer, then passed to `FN_1266080`.

## 5. Closing the popup: `u3x_close_popup(menu, sound, note)`

Both popup closes of this group (this one and 6.1) are the same rule.

- When `menu +0x898` is null, there is no effect at all: no calls and no writes.
- Otherwise, with P the popup open on entry:
  - the close sound plays once: `sound(0xd)`;
  - P is set inactive (P's "set active" with 0);
  - the close is reported once: `note(menu, 3, P's +0x10)`;
  - the page at the top of the stack (`menu +0x8b0` entry number `menu +0xdb0`) is set active ("set active" with 1) when
    the number is 0 to 159 and the entry is a valid pointer; otherwise nothing is activated;
  - at the end `menu +0x8a0` is P and `menu +0x898` is null, whatever the game's callbacks wrote there meanwhile.
- The one order that counts: while the callbacks run, `+0x898` still holds the popup and `+0x8a0` its old value, because
  the game may read them. Both are written only after the last callback. Sound, deactivation, report and activation may
  come in any order.

Examples:

| Before | Calls (with their arguments) | After |
|---|---|---|
| +0x898 = 0 | none | unchanged |
| +0x898 = P (id 0x471007a1), +0xdb0 = 2, stack[2] = S | sound(0xd); P.setActive(0); note(menu, 3, 0x471007a1); S.setActive(1) | +0x8a0 = P, +0x898 = 0 |
| as above, but P's deactivation writes Q into +0x898 | the same | +0x8a0 = P, +0x898 = 0 |
| +0xdb0 = 160 or -1, or the entry null or not a multiple of 8 | sound(0xd); P.setActive(0); note(menu, 3, P's id) | +0x8a0 = P, +0x898 = 0 |

## 6. `mm_play::enter_play(base)`

Makes the play-entry effects of the match loading page, except its match-setup stage 3, which the game's start has
already made. Menu = `base + MENU`.

### 6.1 Popup close

As in section 5, with the game functions `FN_651FA0` (sound) and `FN_6531F0` (report). Without an open popup only this
part is skipped; the rest of `enter_play` still runs.

### 6.2 Fade over the stage logout

- The fade target is `FN_125FDB0(o, 0x9f2aeafb, 0xd3b86d60)`, where `o` is `u3x_dc_type_object(base, KEY)`. The call is
  made in every case, also when `o` is null: then the first argument is null.
- When the target is a valid pointer, `FN_1266080(target, 2, &v, 0)` is called, where `v` is an s32 equal to 150
  that is readable during the call. Otherwise no command is sent.

### 6.3 Menu close

- When the menu state (`+0x8`) is 0, 5 or 6, the menu is left alone: no event, no notify and no field writes.
- For any other state value (1..4 and 7 and above, the whole u32 range), the menu is switched to state 5 (closing):
  - one event record of at least 0x100 bytes, 16-byte aligned and writable, is made an empty event by
    `FN_F23970(record, 0, 0)`. The helper writes nothing else into it.
  - `FN_6534E0(menu, record, 3)` runs while the menu still shows its old state, timer and speed.
  - the menu gets state = 5, `+0xdb4` = 0, and `+0xdb8` = 0x3f800000 (1.0f).
  - `FN_6534E0(menu, record, 0)` runs after those three writes. It gets the same record, not made again, as the
    first notify left it.

### 6.4 Order between the three parts

The fade command comes after its target lookup. Everything else is free: the popup close, the menu close and the fade
may come in any order.

### 6.5 Not part of this function

The caller does the following, and `enter_play` must not repeat them:
- it decides when to run (the first frame of net state 0x1d after 0x30 in a match room, with the start gate below
  3);
- it writes start gate 3;
- it logs the "mm play" line.

`enter_play` writes no log lines and does not touch the net object.

When it returns: no popup is open (if one was open), the fade command was sent (when the target exists), and the
menu is in state 5 unless it was idle, closing or closed.

### 6.6 Examples

Notation: E = the event record; O = the type object for `KEY`; T = the returned fade target. "Close" = the calls of
section 5.

| Before | Calls (with their arguments) | After |
|---|---|---|
| popup P (id 0x471007a1), index 2, stack[2] = S (valid), state 0xc, key found as O, T valid | close: FN_651FA0(0xd), P.setActive(0), FN_6531F0(menu, 3, 0x471007a1), S.setActive(1); FN_F23970(E, 0, 0); FN_6534E0(menu, E, 3) [sees state 0xc]; FN_6534E0(menu, E, 0) [sees state 5, timer 0, speed 1.0]; FN_125FDB0(O, 0x9f2aeafb, 0xd3b86d60) -> T; FN_1266080(T, 2, ->150, 0) | +0x8a0 = P, +0x898 = 0, state 5, +0xdb4 = 0, +0xdb8 = 0x3f800000 |
| no popup, state 5, no object for the key, lookup returns 0 | FN_125FDB0(0, 0x9f2aeafb, 0xd3b86d60) -> 0 | nothing changed |
| no popup, state 0, T valid | FN_125FDB0(O, ...) -> T; FN_1266080(T, 2, ->150, 0) | nothing changed in the menu |
| no popup, state 7, T = 0x1234 (not valid) | FN_F23970; FN_6534E0(.., 3); FN_6534E0(.., 0); FN_125FDB0 | state 5, timer 0, speed 1.0; no fade command |
| popup P, index 160 (or -1, or stack entry null or not 8-aligned), state 6 | close without an activation; FN_125FDB0 ...; fade if T valid | +0x8a0 = P, +0x898 = 0, state 6 unchanged |
| popup P whose deactivation clears +0x898 or writes another popup there | the same calls as for the normal case, the report names P | +0x8a0 = P, +0x898 = 0 |

## 7. `mm_play::redress(base, ch)`

Puts the eleven parts the character wears on again with the game's part calls. Then it rebuilds the model, sends
"model changed" to its sub-object and applies the look colours.

Precondition: `ch` is a live character with a valid pointer. The caller checks this.

Rules:
- Part name for slot k (0..10): the name the character wore in slot k (`ch +0x1b80 + 8k`) when `redress` was
  called. This holds even if putting on an earlier slot changes that field. A name that is not usable is replaced
  by the pointer `base + EMPTY_TEXT`. The name pointer is passed as it is, never copied. This also applies to the
  game's "no part" name, which is usable and is passed unchanged.
- Name registration: for each slot 0..9 whose name is usable, the game's name hash (through the pointer stored at
  `base + NAME_ID_FN`) is called once with (0, name, 1). This happens before that slot's part is put on. It does not
  happen for slot 10, nor for a replaced empty name.
- Slots 0..9 each get `FN_SET_PART(ch, name_k, k)`, in any order.
- Slot 10 gets `FN_SET_PART_REBUILD(ch, name_10, 10)`. This comes after slots 0..9, because it rebuilds the model
  from all eleven parts.
- After the rebuild, the character's sub-object is read (its virtual slot at byte 0x1f8). When the sub-object is a
  valid pointer, its virtual slot at byte 0x38 is called with 0x80e056d1 (model changed). Otherwise no message is
  sent.
- After the message (or the skipped message), `FN_LOOK_COLOURS(ch)` is called. It is always called.
- Nothing else is written by `redress`.

Order of effects (the rebuild needs every part; in which order the ten plain slots go on is free):
1. the names registered, the parts of slots 0..9 put on;
2. the rebuild with part 10;
3. the model-changed message;
4. the look colours.

When it returns: all eleven parts are put on again, the model is rebuilt from them, the sub-object knows that the
model changed, and the colours are applied.

Examples:

Character state on entry:
- slot 0: "pt-body" at a valid address;
- slot 1: null;
- slot 2: points at "" (valid address, empty string);
- slots 3..9: usable names N3..N9;
- slot 10: N10;
- the sub-object is SO (valid).

Calls (the names may also be registered one by one, each before its part):
1. hash(0, "pt-body", 1) and hash(0, N_k, 1) for each k in 3..9;
2. SET_PART(ch, "pt-body", 0); SET_PART(ch, base+EMPTY_TEXT, 1); SET_PART(ch, base+EMPTY_TEXT, 2);
3. SET_PART(ch, N_k, k) for each k in 3..9;
4. SET_PART_REBUILD(ch, N10, 10);
5. sub = ch.slot[0x1f8]() -> SO, then SO.slot[0x38](0x80e056d1);
6. LOOK_COLOURS(ch).

Edge cases:

| Case | Result |
|---|---|
| slot 10 null | SET_PART_REBUILD(ch, base+EMPTY_TEXT, 10), no hash call for it |
| slot 10 usable | SET_PART_REBUILD(ch, N10, 10), still no hash call for it |
| all slots null | 10 x SET_PART with the empty text, rebuild with the empty text, no hash calls, message, colours |
| name pointer 0x8000 (below 0x10000) or at or above 2^47 | treated as not usable: the empty text is passed |
| name at an odd address with a non-empty string | usable (no alignment rule for names) |
| sub-object null, or 0x1004 (not 8-aligned) | no model-changed message; colours still applied |
| SET_PART for slot 3 writes a new name into slot 5 | slot 5 still gets the name it had on entry |
