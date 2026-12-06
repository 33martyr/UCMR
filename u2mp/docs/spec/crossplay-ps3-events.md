# Crossplay with a PS3: net events and the animation stream

What the PC runtime does with the net events whose PS3 (Uncharted 2 GOTY 1.10 on RPCS3) form differs from the PC
form. Code: `gow3_pc/src/u2mp/ps3_events.h`, `ps3_anim.h`, `ps3_anim_groups.h` (game-free rules), `ps3_convert.cpp`
(hooks), the type 8 / 9 branches in `events.cpp`. Tests: `gow3_pc/tests/test_u2mp_ps3_events.cpp`.
This is the event layer of `crossplay-ps3.md` (its section 12 points here). The link, session and handshake side is
`crossplay-ps3.md` sections 9 and 10; the net game index, content checks, skin and booster maps are its section 11;
the first live test (what boot.log must show) is its section 13.

## 1. The rule

- `u2mp::ps3_form::active` (`ps3_form.h`) is true only while the game packs or unpacks a record for a PS3 peer. Every
  wrapper below calls the game's own Read / Write / Apply and, only with the flag set, moves, inserts or translates
  bits around it. With the flag clear nothing else runs: PC <-> PC bytes and game state are as before.
- Type 43's 32-bit word is read before the game's Read only for a PS3's packet (below); a PC's Read is unchanged.
- A PS3's packet is checked before the game's Read of types 12, 16, 17 and 46: a value the event cannot hold refuses
  the event (section 5).
- Writes are post-processed in the stream after the game's Write; Reads are pre-processed in place before the game's
  Read (same length, bits only rotated) or post-processed in the event after it.
- A record that does not fit (stream too short or too full) is left as it is, with one log line per type.

## 2. Per event type

| type | name | toward a PS3 (Write) | from a PS3 (Read / Apply) |
|---|---|---|---|
| 2 | LoadLevel | unchanged: the game's own Write (net game i is the same game on both for i < 284, `crossplay-ps3.md` 11.1) | index through the one net game map; without a PC record: not applied, one line, `ps3_load_level_refused` tells the session code, which leaves the match (11.4) |
| 7 | EmitProjectileBullet | anim (slot, index) unchanged when the slot's group is proven (section 3), else sent without an anim | (slot, index) bounds-checked against the PC's table; out of range: applied without an anim |
| 8 | EmitGrenade | settings id moved in front of the 6-bit weapon number (no appended PC word) | weapon number moved back in front of the settings id (the word the PC appends); weapon > 45 reads as 0 |
| 9 | GrenadeExplode | attack word and settings id right after the opening id (no appended PC words) | both words moved behind the 11-bit time, where the PC reads them; the PC-only raw time word is absent; weapon clamped |
| 12 | CharacterMove | animation blob transcoded to the PS3 form (section 4) | blob count above 1376 bits refused (section 5); PS3 blob transcoded to the PC form in the event |
| 16, 17 | KillInfoClient, KillInfo | trailing 32-bit word added when flag bit 1 of the 7-bit flags is 0, taken from event +0x64 (16) / +0x68 (17) | entry count above 8 refused (section 5); that word read and stored at the same offsets |
| 18 | AssignTeam | both booster bytes of every 472-bit entry mapped PC -> PS3 by id | mapped PS3 -> PC |
| 24, 25 | AddDroppedPickup(Client) | spawner name id inserted in front of the last 1-bit flag | flag moved in front of the id; the id is read after the PC payload and stored |
| 43 | NpcChangeOwnership | unchanged | from a PS3 only: its u32 is read before the game's Read. The game's own Read misses that word, which its Write sends; no PC code sends type 43, only a PS3 does, so a PC's Read stays as it was (whether a PC should read it too is an open point for the owner) |
| 45 | PlayerInfo | hero, villain skin and both boosters mapped by id | mapped back |
| 46 | Message | unchanged | size 0x1fc or more, or more bytes than the packet has left, refused (section 5) |
| 62, >= 80 | | never sent to a PS3: no such event can be queued (see below) | |
| 64 | PlayerDeath | as type 7 | as type 7 |
| 69 | kick | the host's kick is `remaining.cpp` B7 (unchanged) | |

Skins: the PC's merged skin table and the PS3 order from net-patch9 are matched by name id at each use; a skin the
other side lacks becomes that side's default for the field's side (hero `b095d270`, villain `d563941a`). Boosters:
matched by id; an unknown one becomes -1 (none). Both tables are read at run time (`unlocks_index_tables`), nothing
ships.

Types 62 and >= 80: a PS3 drops the rest of a packet at a type it does not know. Every event the PC queues comes
from the game's own event factory (`0x6180f0`: the game's senders, `session.cpp create_event`, `gamenet.cpp
send_ps3_message`), and that factory refuses 62 and every type from 80 on, as the PS3's does. So no such event can be
queued for any record, and the pack (the game's own, called by `gamenet.cpp`) needs no filter. `ps3_events::may_send`
states the rule for the tests; enforcing it in the pack would need a hook inside the game's message writer.

Every conversion runs exactly once per record: Write wrappers post-process the stream after the game's Write and put
back any event field they changed, so one event queued for a PC and a PS3 record is written in each form from the
same event; Read wrappers turn the PS3 form into the PC form before (stream) or right after (event) the game's Read,
so an event the PC host relays on (the game's Relay re-queues the event object) leaves in the form of the record it is
written to. The Applies run inside the unpack (`0x60a110`), still under `ps3_form::active`.

## 3. Animation groups (types 7, 12, 64)

The PS3 1.10 and PC net anim group rows, slot order and all 13 groups those rows name are equal: same count, same
name id at every index, same frame count. So a (slot, index) means the same animation on both, and nothing ships.
What runs is a guard per group:

- Whose groups: a CharacterMove's (slot, index) points into the 8 groups of that character's net anim row, in slot
  order, as the game resolved them for it. Writer and receiver read one list, so the conversion takes the same list
  (`ps3_anim_groups.h` `GroupList`, `ListGroups`; every read checked, nothing in the game called):
  - Object form (flags bit 0 clear; co-op enemies and other NPCs): the event's id (+0xc4) is the character's 32-bit
    handle. It is looked up in the net manager's handle map (manager `0x113b760`: bucket array +0x1ba0, bucket count
    +0x1bdc; FNV-1a 32 over the id's 4 bytes, bucket = hash mod count; node +0 next, +0x10 key, +0x18 {slot pointer,
    pid}; the walk ends at the bucket array's entry at index count). The value counts only when the slot holds a
    process whose pid (+0x44) is the stored one. The character's net pose generator (+0x2a8) must exist, have the
    generator vtable (image + `0x103fab0`) and a row (+0x20) of 0..6; its 8 group pointers (+0x28) are the list. The
    group of slot s is the group of row `row`, slot s (`kNetAnimRows`; rows 1..6 name the 13 groups below or none).
    The owner registers every replicated NPC in the map while it lives, so the lookup works on owner and receiver, at
    Read (PS3 -> PC) and at Write (PC -> PS3).
  - Player form: the tracker whose net id (+0x120) is the event's id, its player (tracker +0x10 slot, +0x18 pid).
    Written by this PC's own player: the 8-pointer block its writer used (player +0x2730). Received, or relayed by this
    host for another player: the row-0 list the receiver reads (player +0x338).
  - Not found (the character is gone between queueing and sending, an unknown id, a generator that fails a check):
    no list, so no group: the PS3 gets the header only and the PC the bind pose; one log line per id. Never another
    row's groups.
  - Types 7 and 64 name a player's (slot, index) without the character: the row-0 groups of the game's own resolver
    (`0x66b070`, read-only), which the player's list equals.
- When a group is first used under a name (its address, the name its row and slot give it, its count), the PC's own
  table is read (name id and clip frame count per index) and its count and FNV-1 fingerprint are compared with the
  PS3's values (`kPs3Groups`). Equal: the group is proven. Not equal (a mod, another build, a list entry that is not the
  group its row names): its entries go to a PS3 as the bind pose, and entries a PS3 sends for it cannot be read (bind
  pose on the PC).
- Phase widths come from the PC's frame count: 1..8 frames 4 bits, 9..64 8 bits, more 16 bits.
- Received (slot, index): no group, a group not proven, or index >= count: no table read, the bind pose (type 12) or
  no animation (types 7, 64).
- npc-normal-base: only indices 0..2 go to a PS3; null-base (3) goes as the bind pose until the table building rule is
  confirmed on both sides.
- The object bind pose (`bindpose`, `0x1a1c52d3`) is taken from the lowest proven slot of the character's list that
  holds it: npc-normal-base index 0 (slot 1) in rows 1, 2 and 4. A character whose groups hold none sends an unproven
  entry as header only.

## 4. CharacterMove animation blob (type 12)

The PC keeps its own form between PCs: 10-bit phases, blob bits in the order of little-endian memory words, the count
padded to 32. The PS3 form has logical bit order, phases of 4 / 8 / 16 bits by frame count, the exact count.

- Write to a PS3: the game writes the PC form; the blob is parsed (root locator, player extras, list, codes, nodes),
  every leaf's phase requantised to the PS3 width (`q * K + 511) / 1023`, K = 15 / 255 / 65535), the count rewritten.
- Read from a PS3: the game reads the PS3 bytes into the event; when the count and bytes in the event are as on the
  wire, the blob is rewritten there in the PC form (`(q * 1023 + K / 2) / K`).
- Phases: 4- and 8-bit PS3 phases survive PS3 -> PC -> PS3 exactly; a PC phase survives the round trip only through
  16 bits.
- Fallbacks: an entry not proven becomes the bind-pose entry with phase 0; no bind pose at all: header only (no list,
  no leaf). A PC tree that cannot be parsed goes as header + one bind-pose leaf. A PS3 tree that cannot be parsed, or
  names an entry of unknown frame count, becomes header + one leaf with index 0x7ff (the PC shows the bind pose). A
  list entry the tables do not know that no leaf names becomes index 0x7ff too: no PS3 index ever reaches the PC blob.
  A blob that cannot be converted in place (the event is shorter than its blob, or its memory is not as expected)
  is replaced by the same header + bind-pose leaf (the PS3 header when it can be read, else the origin), never left
  in the PS3 form.
- A group's table is read once per load: address, name, count and a stamp of the group's entries; a group loaded anew
  at the same address with the same count is read again.

## 5. Guards on a PS3's packets

The game's unpack has no end-of-stream test of its own, and some Reads trust a count from the wire. Before the game's
Read of a PS3's event, only with `ps3_form::active`:

| type | refused when | why |
|---|---|---|
| 12 CharacterMove | the 11-bit blob count is above 1376 bits | the event's blob room is 172 bytes (game senders use at most 1360 bits) |
| 16, 17 KillInfo(Client) | the 7-bit entry count is above 8 | the event holds 8 entries |
| 46 Message | the size is 0x1fc or more, or more bytes than the packet has left after the size | a PS3 mailbox refuses size + 4 >= 0x200 |

A refused event is not read: the stream's cursor moves to the packet's end, the game's Apply of that event (which the
unpack still calls) is skipped, and the rest of the packet is dropped (the unpack then reads only zero bits, which end
its lists). One line per type: `ps3 events: type T from a PS3 refused: <what> V: the event is not applied and the rest
of the packet is dropped (once per type)`. A PC's packet is never checked.

Spare words: every received PS3 packet is unpacked from a copy with 8192 zero bits (256 words, 1 KiB) after its last
byte. The largest read one event can do with bounded counts is type 18 (4-bit count, up to 15 entries of 472 bits:
7084 bits); with the relay bit and a relay list (1 + 4 + 15 x 16 bits) and the list bits, 8192 covers it, so no Read
of a short or cut packet reaches memory past the copy. The PC receive path is unchanged.

## 6. Log lines (boot.log), in the order a test sees them

At start:
1. `ps3 events: N of 12 event types wrapped for PS3 peers` (expect 12).
2. `ps3 events: NpcChangeOwnership from a PS3: its u32 is read before the game's Read`.
2a. `ps3 events: guards on PS3 packets: CharacterMove blob <= 1376 bits, KillInfo entries <= 8, Message size < 0x1fc
   and within the packet` (or `... not all of types 12, 16, 17, 46 wrapped ...`: report it).
3. `ps3 anim: player and object (co-op enemy) anims cross as the same (slot, index) of the character's own groups where
   the group matches the PS3's tables; PC anim form 10-bit phases`.

In a match with a PS3 (each once):
4. `ps3 events: skin map A PC / B PS3 records (C PC-only, sent as the side's default); boosters ...`.
5. `ps3 events: PlayerInfo to a PS3: ...` / `from a PS3: ...` (at most 20 lines): skin and booster positions before
   and after.
6. `ps3 events: LoadLevel from a PS3 host: net game I (same on the PC, R records)`, or `LoadLevel index I -> none (map
   not on PC)`.
7. `ps3 anim: run-time table counts: proto P, npc-normal-base Q (PS3 data: 1548 / 4 animations; -1 = not resident)`.
   P = 1548 and Q = 4 (or -1) confirm the table rule; anything else: report it.
8. `ps3 anim: group <name> (row R, slot S): N anims, fingerprint F, same as the PS3` per group first used (row 0 the
   players, 1..6 object characters); a `not proven` line instead means that group's animations show the bind pose on
   the other side. In a co-op game: `ps3 anim: first object character found by its handle (row R): its anims cross by
   its own groups`.
   `ps3 anim: CharacterMove to / from a PS3: object handle H (object form) or its group list not found: bind pose
   only` (once per id, at most 32): that character crosses as the bind pose (it was gone, or a check failed); a few
   right after a death are normal, many for one id are not.
9. `ps3 anim: first CharacterMove to a PS3 with same tree (blob X -> Y bits)` and `... from a PS3 ...`; then every
   512 events `ps3 anim: 512 CharacterMove ...: same tree a, bind-pose leaves b, bind pose only c, no leaves d`.
   Mostly "same tree" is the good case.
10. `ps3 events: type T written in the PS3 form` / `read in the PS3 form` the first time each type crosses.

Lines that point at a problem: `payload does not fit the stream`, `CharacterMove event memory not as expected ...:
bind pose`, `CharacterMove from a PS3 shorter than its blob: bind pose`, `type T from a PS3 refused`, `not proven`, `type T anim (slot S, index I) not proven on the PS3`,
many `... or its group list not found: bind pose only` lines (a layout of section 3 differs on this build).
