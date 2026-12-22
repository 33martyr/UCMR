# Spec: Uncharted 2 crossplay, PS3 1.10 (RPCS3, RPCN) <-> PC runtime

Gap index, 2026-11-27 (branch `u2-presence-ps3`), updated 2026-12-06 (sections 3 to 5 say what sections 9 to 12 closed).
Goal: a PS3 player (U2 GOTY NPUA80698 1.10 in RPCS3 on RPCN,
communication id NPWR00462) and a PC player of our runtime find each other, form a party, start a custom game or
a matchmaking match together, join one in progress, spawn, see each other, shoot, score and finish.

Sources: the PS3 1.10 EBOOT (read for this file where marked "EBOOT"), the existing U2 specs (`PORT-MATCHMAKING.md`,
`PORT-ONLINE.md`, `TRANSPORT-INTERFACE.md`, `SESSION-INTERFACE.md`, `spec/session.md`, `spec/events.md`,
`spec/netanim.md`, `parity-*.md`) and our code (`gow3_pc/src/u2mp`). Behaviour descriptions only; no game code.
Nothing here was run against a live PS3.

## 0. Result in one paragraph

Status 2026-12-06: sections 9 to 12 add the "PS3 peer" path for custom games (game link, session messages and
identity, match start, event layouts); none of it has run against a live PS3 yet. A fix pass the same day added the
animations of co-op enemies (12, `crossplay-ps3-events.md` section 3), the PS3 content flag encoding (11.2, 11.3),
the results flag (10.8), the PS3 connection bars (9.1), room member ids above 10 (10.2) and the placeholder record
key (10.9). Section 13 is the first live test and what boot.log must show. The rest of this paragraph is the state
before those sections.

Presence and invites now use the PS3 formats (done, section 1). Everything after "find each other" does not work
yet, and not because of a few values: the PC game link is a PC design. A PS3 puts its bit stream straight into each
UDP datagram (big-endian words, its own kinds for data, clock and ping), sends session messages as game events
(NetEventMessage type 46, codes 0x100..0x11a) and talks to every room member directly; the PC wraps everything in
its own transport (`net.h`: "U2MP" magic, hello / welcome, reliable channels, little-endian), uses its own session
messages (`session.cpp` kInfo, kRoster, kMode, kFollow, kClock, ...) and a star around one PC host. Each side drops
the other's datagrams at the first check. Making a PS3 and a PC play together needs a "PS3 peer" path in the game
link (section 3, items L1..L6), the PS3 join handshake, and a per-event layout check like the one done for
Uncharted 3. That is weeks of work and needs RPCS3 captures for the facts the EBOOT reading here did not settle.
The room-level fixes (section 2) are listed but **not applied**: alone they make PS3 and PC rooms visible to each
other without the link to play in them, and some of them change how PCs find each other.

## 1. Presence and invites (done)

| Step | PS3 | PC before | PC now |
|---|---|---|---|
| Presence | 88-byte big-endian block, title text in the title field, empty status (`parity-g-friends.md` 1.2) | own 80-byte "U2MP" data, descriptive status; PS3 block rejected | the PS3 block, read from everyone (commit "send and read the PS3 presence block") |
| Friends list / card / ticker on PS3 | reads the block | rejected ours | reads ours |
| Invite (EBOOT `0x43a164`) | message main type INVITE (3), 16 bytes {u32 key, 4 unused, u64 party room}, big-endian | 32/48/80-byte "U2MP" head; PS3 invites dropped | PS3 form to any friend not known as a PC, PC head to PCs; both read (`presence_block.h` `encode_ps3_invite` / `decode_ps3_invite`) |
| Join Party (EBOOT `0x43ff60`) | NP message 0x10b to the friend, the friend answers 0x10c with its party room | joins the room from the presence | the same; a PS3 friend's party room from block +0x28 unless +0x07 is set. A PS3 asking a PC with 0x10b gets no answer (gap R7) |

## 2. Rooms (Matching2): gaps, not applied

| # | Item | PS3 | PC | Fix |
|---|---|---|---|---|
| R1 | World | party and matchmaking: the first world of the first server; custom host: a world from DC `e5350103`; PORT-ONLINE says 0x2001 | the one world the online program picks (65537, "lowest server/world id"); `kWorldOverride` 0 | log the worlds RPCN lists for NPWR00462 and use the PS3's. Searches are per world: with different worlds nobody sees anybody. Check first in a test (T2). |
| R2 | 0x4C party room key | version \| 0x100000 (`parity-f` F11, `parity-h` H4) | the plain version | PS3 form; hide the party room (R5) at the same time, else PS3's custom game list shows PC parties |
| R3 | 0x4C / 0x4D map packs | the party's common pack mask (member data +19, AND over members) only when the career bit (PS4 NetPlayerData +0x1b0 bit 0, "Matchmaking: DLC") is set and the playlist has pack maps; 0x4D carries the packs | `session.cpp mm_pack_mask` | **Do not change on this branch**: the map-pack code comes from branch `u2-dlc-regions`. For PS3 <-> PC matchmaking the 0x4C key must be equal (EQ filter), so the PC must add the mask to 0x4C under exactly the PS3 condition and with the PS3 bit meaning; 0x4D must hold the PS3 value (the packs) because PS3 reads it, also under "Default" (where the key has no mask). Apply after the merge. |
| R4 | 0x50 region, 0x51 tier | region (country << 16) \| language, EQ in the criteria rows that ask; tier 1..4 (`0x4c54b0`), searched GE tier - pass and LE tier | region 0x4E; tier = our rank | PS3 formulas. A PC rank above 4 in 0x51 hides every PC matchmaking room from PS3 searches: a blocker for matchmaking once the link exists |
| R5 | Party room flags | hidden and closed from NetInit (`0x448ed4`) | open and listed | PS3 form, with R2. Note: the presence block +0x07 is this hidden flag; if PS3 parties are always hidden, PS3 never offers Join Party from presence, only through 0x10b / 0x10c (open question Q5) |
| R6 | Member data 0x59 (48 bytes, `0x4af240`) | +0 u64 party room **big-endian**, +8 rank, +9 team, +10..17 clan tag, +19 map packs, +20..35 skill words, +36..43 address words | +0 little-endian, the rest 0 | PS3 byte order and fields; old PCs read +0 little-endian, so switch together with the link work (a mixed PC party would lose its follow data) |
| R7 | Join handshake | link to the owner first, NetEventMessage 0x100 reserve, wait up to 10 s for 0x101, then JoinRoom (`PORT-MATCHMAKING.md` 3.2) | JoinRoom first, then our hello / Info / kReserve | **Partly (section 10):** a PC host answers a PS3's 0x100 with 0x101. A PC joining a PS3-hosted game from the list / an invite (0x100 from the PC) is still refused. |
| R8 | Party follow | NetEventMessage mailboxes over the game link: 0x102 / 0x113 {owner id, count, u64 room}, 0x10d {u8}, 0x10e {u8}, 0x107 / 0x114, 0x103 {u64}; member data +0 | session messages kOpFollowRoom {u64 LE, kind}, kOpPartyIn, kOpJoinResult | **Custom games done (section 10):** 0x102, 0x10d, 0x10e, 0x114, 0x103 both ways. Matchmaking follow (0x113 / 0x107) not carried. |
| R9 | Signaling | rooms with signaling NONE, own NP signaling by NpId | Matching2 mesh signaling | check in a capture whether the online program's signaling reaches RPCS3 (T3) |
| R10 | Playlist index (0x4C bits 20..) | position in the PS3 playlist table (`0x491a04`) | PS3 order 0..8 since PR #58 (Gold Rush 9, Survival 10 PC only) | only Deathmatch (key 0x19004e) checked live; check the others in T6 |

Equal already: custom game key (0x0009004e), slot counts (party 10, custom 10 or co-op 3, matchmaking the
playlist's), 0x53 state, 0x55 (8 bytes), 0x58 name ("%s.%lld"), owner succession, no room password, no room
messages. 0x52 (kind) is PC only and harmless.

## 3. Game link: gaps (L1, L2, L3, L5 applied in section 9; L4, L6 in section 10)

| # | Item | PS3 | PC | Fix |
|---|---|---|---|---|
| L1 | Datagram | the bit stream itself on vport 1: u8 kind (0 data, 2/3 clock request / answer, 4/5 ping / pong), kind 0: has-messages bit, seq 11, ack 10, ack bits 32, messages with relay blocks (`TRANSPORT-INTERFACE.md` 2) | `net.h` transport: 15-byte little-endian header, message frames {channel, reliable id, len}, the game packet inside channel tag 0 | a per-peer "PS3 form" in `net.cpp` / `gamenet.cpp`: send the bare bit stream, no U2MP header or frames; answer kinds 2..5 |
| L2 | Word order | big-endian 32-bit words, ceil(bits / 8) bytes (Q2, settled: section 9) | native little-endian words, whole words only, other sizes dropped (`gamenet.cpp` 177 / 188) | reverse every word for PS3 peers, pad received datagrams to whole words (U3: B1) |
| L3 | Topology | mesh: every member sends to every member it can reach, else through the owner with a relay list | star: clients talk only to the host (`net.cpp` accepts only the host's address) | accept PS3 packets from non-host peers, or confirm a PS3 relays through the host |
| L4 | Session messages | NetEventMessage (type 46) codes 0x100 reserve, 0x101 reserved, 0x103, 0x105 results done (client -> host), 0x10d, 0x10e, 0x110 mode, 0x117, 0x118..0x11a party up | our own session messages; the PC only injects mailbox entries locally | **Done for custom games (section 10):** sent on the PS3's record, taken from the mailbox by its key. Not carried: 0x107, 0x108, 0x113, 0x118..0x11a (matchmaking, party merge). |
| L5 | Clock | packet kinds 2 / 3 | session kClock / kClockSync | kinds 2 / 3 for PS3 peers |
| L6 | Net ids, trackers | net ids from the room (12-bit in events) | host slot + 1; trackers get the fake NpId "lan-player-%u" and preset ready flags (`session.cpp` 321..331) | **Done (section 10.2):** with a PS3 in the custom game room, room member ids and real NpIds; PS3 trackers start not connected and the host waits for ConnectionDone and PlayerInfo. |

## 4. Events and gameplay: gaps (now done: section 12 and `crossplay-ps3-events.md`)

- Type ids 0..79 are the same on both builds (factory switch). PS3 has no own case for type 62; no PS3-only ids
  above 79 are known.
- Bit layouts checked equal: 37, 38, 44, 47, 49, 51..55, 57, 61, 67, 76, and the empty 0, 60, 65.
- Known different: 8, 9, 11 (the PC adds 32-bit words after the game's fields) and 12 (the PC writes 10-bit anim
  phases and pads the snapshot bit count to words; PS3 uses 4/8/16 bits; the anim blob's byte order needs a second
  swap).
- Unknown: every other live type. Highest risk (by the U3 findings): 2 LoadLevel, 18 AssignTeam, 29 Respawn, 45
  PlayerInfo, 46 Message, 12 CharacterMove. Method: compare each PS3 Read/Write body with the PS4 one, field by
  field (as was done for Uncharted 3).
- Net game index: **settled (section 11.1)**: the PC's 284 records are the first 284 of every PS3 net-patch9 seen,
  in the same order; one map for every user, guarded at run time.
- **Done since (section 12 and `crossplay-ps3-events.md`):** the layouts of 2, 7, 8, 9, 12, 16, 17, 18, 24, 25, 43, 45
  and 64; every other type was found equal.
- Spawners, maps: PS3 spawner ids must exist in the PC's imported packages; the PC invents a fallback spawner when an
  id is missing.
- Join in progress does not exist on PS3 (the room is hidden during a match): nothing to sync.

## 5. Open questions (need an RPCS3 capture or more EBOOT reading)

Q1 the world a PS3 uses under RPCN; Q2 (length settled: ceil(bits / 8), section 9) the RPCS3 6-byte header byte order;
Q3 (settled and implemented in section 10) the payloads of 0x100 / 0x101 and the
other type 46 codes; Q4 the NP message main type and body of 0x10b / 0x10c;
Q5 whether PS3 party rooms are always hidden (then presence Join Party never shows on PS3); Q6 the tier source
(NetPlayerData +224 on PS3) and the region value under RPCS3; Q7 (settled: `crossplay-ps3-events.md`) every event
layout in section 4; Q8 (settled: section 11.1) the `*net-games*` order of PS3 net-patch9 vs PS4.

## 6. Test steps for the owner (RPCS3 + PC, both signed in to RPCN, friends)

Presence and invites (this branch):

- T1 Party Up, both in the multiplayer menu. Expected on PC: the PS3 friend shows the title line and "In lobby"
  (no longer "Playing Single-Player"); with a PS3 party of 2+: "2 players in party". On RPCS3: the PC friend shows the
  same. PC log: `online: presence: party: activity 0, party 1, room <id>, net game -1 (request N)` every change, at
  most every 5 s.
- T2 PC log when the party room is made: `online: creating the party room in world W: key 0x...`; RPCS3 log: the world its game creates or searches
  rooms in. Different numbers = R1 (nobody can see the other's rooms).
- T3 PS3 starts a match (with a time limit) with another player or bots if possible; PC Party Up card (View
  Profile): the match line with map / type and "Match ends in N minutes". PC log: none needed; the card shows it.
  PC in a match: RPCS3's card shows the same for the PC.
- T4 PC invites the PS3 friend (Invite To Party). PC log `online: invite to <ps3> (PS3 form): party room <id>`;
  RPCS3 shows the system invite. Accepting it will not get further than the room join (section 3).
- T5 PS3 invites the PC. PC log `online: invite from <ps3>: party room <id> (0/0)` and the "invited you" message.
- T6 (later, matchmaking) both search Deathmatch at the same time; compare the PC line `online: creating the matchmaking room in world W: key 0x...` (or `join list: searching world W for key 0x...`) with the key RPCS3 logs.

Everything after a room join (party forming, custom game, matchmaking match, spawning, playing) is expected to fail
until section 3 is done; a failure there is not a regression.

## 7. First step applied: a PS3 in a PC party (branch `u2-rpcs3-party`)

Goal: a PS3 accepts a PC party invite, joins, and the PC and the PS3 list each other in the party for 2 minutes; the PC
logs what the PS3 sends. No match yet.

- R6 +0 only: member data +0 is written big-endian; read big-endian, little-endian only when that alone names a known
  room (PCs of older versions). The other fields are unchanged.
- Peer kind (`peer_rules.h`): a datagram whose first byte is a packet kind 0..5 makes the sender a PS3; one with the
  "U2MP" magic makes it a PC for good. The party leader also takes a player who joined its party room while it led,
  whose link is up for 3 s without a PC transport datagram, for a PS3 (not a friend known as a PC, not during a
  migration); a later U2MP datagram makes it a PC again.
- L1 receive side: the transport hands every non-U2MP datagram to `on_foreign` (`net.h`); the PC logs them per kind
  (the first 8 with a hex dump, 40 with `UNCHARTED_U2MP_PS3TRACE=1`, then a summary every 10 s) and answers a PS3
  ping (kind 4) with a pong (kind 5, the f32 echoed). Kinds 0 and 2: section 9.
- The party leader lists a PS3 member with an active link (`session.cpp ps3_member_add`): a held transport slot, the
  net id of that slot, in the roster and the NpId list, so every PC's party list shows it; removed when it leaves the
  room or its link goes down. No game link (gamenet record) to it yet. A member taken for a PS3 by silence alone is
  listed the same way; its game link (section 9) waits for the first PS3 packet from it.
- Signaling (the online program): a link is active only when the CONNECT_ACK to our own CONNECT comes (RPCS3's rule;
  a CONFIRM only means "peer activated"), and game datagrams no longer keep a link alive (only signaling resets the
  60-s timer).

Test T7 (RPCS3 + PC, RPCN friends, both in the multiplayer menu): the PC invites the PS3 (Invite To Party), RPCS3
accepts. PC log, in this order: `online: invite to <ps3> (PS3 form)`, `online: party: <ps3> joined party (member data
48 bytes: ...)`, `online: peer <ps3>: active`, `online: peer <ps3> is a PS3 (...)`, `party: PS3 member <ps3> joined
the party (net id N, slot S)`, then `ps3 link: kind K (...) from <ps3>, N bytes: <hex>` and `ps3 link: pong to <ps3>`.
RPCS3: its party list shows the PC and no "Couldn't talk to the party host" after 5 s. Both still together after
2 minutes. The PC log then answers Q2 (sizes), Q9 (`online: PS3 member data of <ps3>`) and U1 (kinds seen in the
party menu).

## 8. Second step: a PC in a PS3's party, rooms (branch `u2-rpcs3-step2`)

- A party room owned by a PS3 (the PS3 invited the PC, or the PC joined a PS3 friend's party): the owner counts as a
  PS3 when its presence is the PS3 block without a PC's join hint, or its datagrams have the PS3 form, or, for a party
  the PC chose to join (invite, friend, list; not a follow or migration), it sends no Welcome within 3 s of the link
  coming up. Never a player a U2MP datagram came from. The PC then sends no Hello and has no 20-s owner limit: its
  transport closes, the online layer reads the link itself (PS3 packets logged, pings answered), and the party list
  comes from the room members (the owner first as host, net id 1, then the others by member id). The owner's link must
  come up within 20 s; an owner taken for a PS3 by silence alone must also send a PS3 packet by then (else it was a PC
  that turned us away: the join ends as before); until that packet it is listed but gets no game link (section 9.1).
  Owner leaves: the next owner is followed (a PS3 again, or the PC
  path); this PC as the new owner hosts the party. Owner link down 5 s: "Couldn't talk to the party host", as for PCs.
- Custom game or matchmaking room of a PS3 joined from the list, an invite or a friend: refused at once, logged as
  `ps3 session: refused: ...`. Since section 10 a PS3-hosted custom game IS reached by following the PS3 party leader
  (shape b); the refusal text says so.
- R2: an invite with the PS3 party key (version | 0x100000) is accepted. Not applied to PC rooms: that key equals the
  matchmaking key of playlist index 1 (Deathmatch, 0x0019004e), so a PS3 party room must be hidden (R5), and a hidden
  PC party would drop out of the PC join list (PC <-> PC change; owner decision).
- R1: the online program names the server's whole world list; the PC logs `online: world list of server S: ...`
  (a PS3 takes the first world, the PC the lowest; Q1).
- R5 / R9 / R6 (beyond +0): not needed for parties joined by id (a PC joins a PS3's hidden, signaling-NONE room by its
  id and asks for the owner's address when the room gives none) and not applied (they would change PC <-> PC rooms).
- R7: 0x10b / 0x10c are not known in NP message form (Q4); every message that is not an invite, and an invite of an
  unknown size, is logged with its type, length and first 32 bytes.

Test T8 (RPCS3 + PC, RPCN friends): RPCS3 invites the PC (or the PC uses Join Party on the PS3 friend), the PC
accepts in Invites. PC log: `online: invite from <ps3>: party room <id>`, `online: joining <ps3>'s party room`,
`online: party: the owner <ps3> of room <id> is a PS3 (...)`, `online: transport switch: the party owner is a PS3`,
`party: the PS3-led party lists N member(s) from the room (owner <ps3>), our net id M`, then `ps3 link: ...` lines.
Both list each other for 2 minutes; no `Couldn't talk to the party host`. Also note `online: world list of server ...`
and any `online: message from <ps3> (type T, N bytes: ...)`.

## 9. Game link to a PS3: packet form and topology

Every PS3 member of our party or match room gets a game connection record of its own on this PC (host, plain member,
member of a PS3-led party alike), and that record speaks the PS3 packet form. PC <-> PC is unchanged: PC records keep
the U2MP transport, the tag byte and little-endian words; nothing below runs without a PS3 in our rooms.
Code: `gamenet.cpp` (records, send / receive), `ps3_link.h` (the game-free rules, `tests/test_u2mp_ps3_link.cpp`),
`online.cpp` (`ps3_records_tick`, `on_foreign`), `session.cpp` (`step_net_clock`, match setup restart, teardown).

### 9.1 Behaviour

- **Records (topology, L3).** `online.cpp ps3_records_tick` runs every frame: a peer that is a PS3, whose link is
  active and that is in our party room or match room gets a record (`gamenet::attach_ps3`), direct (+6 = 0); it is
  removed when the member leaves our rooms, its link goes down, online play stops or Multiplayer is left. Only a PS3
  heard in the PS3 form (a PS3 datagram came from it) or named a PS3 by its presence gets a record and any other PS3
  effect (room ids, member flags, PS3-form packets): a player taken for a PS3 by silence alone (section 7) stays in the
  party list but gets no game link until a PS3 packet comes from it, so a slow PC is never sent PS3 packets. No
  PS3-form datagram ever goes to a peer known as a PC. Leaving Multiplayer (the session teardown) does not remove the
  records itself: it closes the transport, which leaves both rooms and stops online play, and the next
  `ps3_records_tick` removes every record (`online play stopped` / `not in our rooms`). A PS3 resets
  its own record at the same moments, so both sides restart their sequences together. Its handle is its peer index + 1
  (the number its link address carries). Kind-0 datagrams of **any** room member are taken, routed by where they came
  from to that member's record; a data packet from a PS3 without a record is dropped (logged once), a ping is still
  answered.
- **Packet form (L1, L2).** A kind-0 packet is the bare bit stream: kind 0, has messages, sequence 11, ack 10, ack bits
  32, the game's pack (unchanged), then one voice bit 0; each 32-bit word big-endian, ceil(bits / 8) bytes; no tag,
  no U2MP header. An empty first packet is `00 80 10 00 00 00 00 00 00` (9 bytes), an ack-only one 8 bytes.
- **Receive.** Any length a PS3 kind allows (kind 0 >= 8 bytes, 2 / 4 / 5 >= 5, 3 >= 9, at most 8191); kind 1 and
  6..255 are dropped. Kind 0 by the PS3 rules: last receive first; the 11-bit sequence extends upward only (older or
  more than 31 ahead: dropped); the ack extends upward from the highest acknowledged and above our last sequence the
  packet is ignored ("Ignoring Packet"); fresh bits; our in-flight packets up to the ack delivered / lost; the game's
  unpack only for a fresh packet with messages. Bits after the reliable section's end bit (the voice block) are never
  read.
- **Cadence (U1).** Per PS3 record from the moment it exists: a ping (kind 4, f32 link time) at once and every 10 s;
  a data packet on the 50 ms tick when something is pending, else every 2 s, in party, lobby and match alike. The
  timers run on gamenet's link clock (monotonic seconds), which no clock sync moves.
- **Pings.** A ping is answered at once with kind 5 and its f32 bit for bit; a pong gives the latency (now - echo) x 500
  (half the round trip, ms; a pong echoing a time in the future, not finite or of 1000 s or more is not a sample and
  the last latency stays), kept per record (`gamenet::ps3_latency_ms`). As on PS3 (record +0x170, read only by the
  lobby bars and a debug overlay) the bars of a PS3 player's row use this value with the PS3 thresholds (up to 49 ms
  5 bars, 79 4, 119 3, 199 2, else 1; no bars before the first pong). PS4 has no such field: nothing is written into
  the image. PC rows keep the online library's full round trip (`parity-i-connection.md` open point 6).
- **Clock (L5).** A clock request (kind 2) is answered at once with kind 3 {its value, our net clock} (the clock object
  +0xc, `session::net_ticks`), host and member alike. When the host of our game session is a PS3 (the owner of the
  match room, else of the party room), this PC asks it (kind 2 {our net clock}) every 0.02 + 0.1 x random s until 8
  answers came, keeps the 4 with the smallest half round trip and moves its net clock by their mean offset
  (`session::step_net_clock`: the game clock word and the clock object). Sampling starts again for a new host, a new
  host record and when this PC (a member) enters the match setup. An answer counts only when it comes from the
  sampled host and echoes a value between our first and our last request of this sampling (wrap-safe); any other
  answer is not a sample (logged once). The host's clock value itself is taken as it is: a large step is a real one.
- **Silence rule.** Only in a matchmaking room: a PS3 record with no kind-0 packet for more than 20 s is marked relayed
  (+6 = 1) on a member PC; a host PC drops it from the party list (the room service gives us no kick) and gives it no
  record until its link goes down or it leaves the room. Never in parties or custom games.
- **Relays.** A PS3's relay lists are re-queued by the game's own relay in the unpack; this needs the record keys to be
  the trackers' keys for the PS3's net ids (9.3). Relay lists toward a PS3 go out in its packet form like any message.
- **Event layouts.** The game's pack / unpack run unchanged; while they run for a PS3 record `ps3_form::active` is set
  (`ps3_form.h`) so the event code can pick PS3 layouts (section 12). A received PS3 packet is unpacked from a copy
  with 8192 zero bits after it (`crossplay-ps3-events.md` section 5); right after each such unpack the session takes
  the messages it filed under PS3 and placeholder keys (10.1).
- **No PS3, no work.** Without a PS3 record, the per-frame PS3 link work, the session's PS3 identity, mailbox and
  host steps return at once and log nothing: a PC-only session runs as before.

### 9.2 Log lines (boot.log), in order

A PS3 joins this PC's party (T7), or this PC joins a PS3's party (T8):

1. `online: peer <ps3> is a PS3 (...)` (and in T8 `online: party: the owner <ps3> of room ... is a PS3`).
2. `ps3 link: kind 4 (ping) from <ps3>, 5 bytes: 04 ...` (the trace of section 7).
3. `ps3 link: peer N: game record R attached, key K, direct (PS3 packet form)`, then
   `online: PS3 peer <ps3> is gamenet peer N (net id K)` (or `(net id 0: not known yet, placeholder key)`, followed by
   `ps3 link: peer N: record R key 32768+N -> K` once the session knows the net id).
4. T8 only: `ps3 link: the game session's host is PS3 peer N: net clock sampling starts`, then
   `ps3 link: net clock: asking the PS3 host (peer N) for its clock`.
5. `ps3 link: first data packet to peer N (record R): 9 bytes, 65 bits: 00 80 10 00 00 00 00 00 00`.
6. `ps3 link: first data packet from peer N accepted (record R): seq S, ack A, messages 1, B bytes`.
7. `ps3 link: peer N: first pong, latency L ms (half the round trip)`.
8. T8: `ps3 link: net clock: 8 samples from the PS3 host: clock moved by +D ticks (a -> b)`; T7 (a PS3 member asks
   us): `ps3 link: net clock: answered the first clock request of peer N (our clock C)` (only if the PS3 asks a party
   host; it asks the host of its game session).
9. `ps3 link: first message packet from peer N unpacked, seq S, B bytes` once the PS3 sends events.

Refusals (each once): `ps3 link: peer N: a packet with sequence ... dropped`, `ps3 link: peer N Ignoring Packet: ack
... > ...`, `ps3 link: peer N: a datagram of kind K, B bytes, is no PS3 packet: dropped`, `ps3 link: data from <ps3>,
which has no game record here ...`, `ps3 link: peer N: record key K is taken by another record ...`,
`ps3 link: peer N: ... no free connection record ...`, `online: PS3 peer <ps3> (<why>): no game link until a PS3
packet comes from it` (a PS3 by silence only), `ps3 link: net clock: an answer from peer N (sampling the host, peer H)
is not from the host / echoes no request of ours: not a sample (once)`. Removal (`<why>` includes `not heard as a
PS3`): `online: PS3 peer <ps3>: no game record any more
(<why>)`, `ps3 link: peer N: game record R removed`. Silence rule: `*************** PS3 peer N has left : timed out ...`.

### 9.3 What is left to the next layers

- **Identity: done in section 10.2.** The record key is now 0x1000 + the session's number for the PS3
  member, and its tracker carries the same key and the room member id as net id.
- Session messages as type 46 (layer 5) and the custom game join handshake: done in section 10. Event layouts
  (layer 8): section 12. Match start, maps and content (layer 7): section 11.
- Nothing to write (settled 2026-12-06): PS3 record +0x170 (the latency) has no PS4 field and no PS4 reader; its one
  use, the lobby bars, reads `gamenet::ps3_latency_ms` (9.1). PS3 tracker +0x22c, cleared at a clock sync, is never
  read (its PS4 twin +0x264 neither). Not done: a PC host setting its net clock to 0 at the match setup (on PS3 the
  host does; a PC host keeps its clock, as between PCs; 10.7).

### 9.4 Owner's first live test (T7 / T8 again; the whole test is section 13)

Run T7 and T8 of sections 7 and 8; both must still pass (party lists, 2 minutes together). Then read boot.log for the
lines of 9.2 in that order: the record attached, the first data packet out with 9 bytes `00 80 10 ...`, the first data
packet from the PS3 accepted, a first pong with a latency in the tens of ms, and in T8 the 8-sample clock line. No
refusal line for the PS3 except at most one "dropped" right after a (re)join. On RPCS3 (log level `sys_net` Notice):
no `[udpp2p] : recv from` line for the PC's address, and the PS3 stays in the party past 20 s. Note the sizes the trace
shows for the PS3's kind-0 packets (Q2: they should not be multiples of 4 in general).

## 10. Session messages, identity and handshake

A PC/PS3 custom game now goes from "in one party" to "LoadLevel received, ReadyToStart sent by everyone". PC <-> PC is
unchanged: every step below needs a PS3 member. Without one, the session's numbers stay the game's net ids and keys,
nothing is sent as type 46, no mailbox entry is taken, and EstablishConnection is never held.
Code:
- `ps3_session.h`: the game-free rules (payload encoders and decoders, options, net game index, identity, the 0x10d
  tally, the host handshake, the R10 / R11 tables). Tests: `tests/test_u2mp_ps3_session.cpp`, 146 checks against the
  spec vectors.
- `gamenet.cpp`: `send_ps3_message`, and connection +0x160 = record key on PS3 records.
- `online.cpp`: `match_room_view`, `send_ps3`, `join_ps3_match`, `drop_ps3_peer`, the 0x10d wait in `room_state`.
- `session.cpp`: identity, the mailbox reader, the messages, the EstablishConnection hold.

### 10.1 Messages (R1, R10, R11)

- **Send.** A message to a PS3 is the game's own NetEventMessage (type 46: code, size, payload bytes), queued reliable
  on that PS3's record only, with no relay list. The payload is big-endian, built field by field by `ps3_session.h`,
  at most 0x1fb bytes. It is allocated on the Network heap, so the event's own destructor frees it.
- **Receive.** The game unpacks a PS3's type 46 as usual. Its Apply files it in the mailbox under the record's
  connection +0x160, which is the record key (0x1000 + the session's number). Right after every PS3 unpack (gamenet
  calls back into the session) each entry with a key between 0x1001 and 0x1fff is taken out of the mailbox
  (`0x660e70`), before any game reader can see it, into the session's own inbox (at most 64 wait; above that the
  oldest are dropped, logged once); `ps3_mailbox_frame` acts on the inbox every frame. An entry filed while the PS3's record
  still had its placeholder key (0x8000 + its link handle, 9.2: the session did not know the member yet) is taken too,
  under the member's key if the session knows it by then (else it is logged and handled as from nobody), so no PS3
  payload (big-endian) is ever left for the game's own mailbox readers:

| code | PC action |
|---|---|
| 0x100 reserve | host: the slot manager reserves the NpIds for its room (`reserve_party`), answers 0x101 {granted, room} |
| 0x102 follow | member of a PS3-led party, from the leader only, while no match runs (NET_SM up to 18) and no follow of ours runs (else ignored, logged): answers 0x10d {link to the room owner up}; on 1 sets up the match session as `on_follow` does, JOINING, NET_SM 12 |
| 0x10e party in | that member: {1} JoinRoom into the room of the 0x102, then mailbox 0x10e {1} for JOINING; {0} back (as `online_party_in(false)`) |
| 0x10d link result | leader: its tally (F23); one 0 takes the party back (`abort_custom_lobby`) |
| 0x103 / 0x117 | member, room equal to ours: posted again with netInfo +0x60 (0x117 also sets "leave with the leader") |
| 0x104 lobby | member, from the leader only; values checked first, only what a PC lobby itself can hold (mode 0..3, score -1..65535, time -1.0 or 0..86400 s and finite, friendly fire 0 / 1, rounds -1..255, difficulty 0..4; anything else: logged, the message ignored): mode (posted as 0x110 if it differs); net game through the net game map (11.1; no PC record: logged, a notice, nothing applied: 11.4) and SetNetGame with the options converted field by field |
| 0x105 results done | host, results page up, room equal to netInfo +0x60: the tracker whose net id (+0x120) is the message's gets "finished the results" (+0x26d = 1), once per message (10.8) |
| 0x106 PlayerInfo request | our PlayerInfo (`0x6144b0`) at once, if a match session exists |
| 0x110 mode | member, from the leader, mode 0..3 only (else ignored, logged): posted little-endian for PAGE_LOBBY |
| 0x114 starting | member, from the leader: the "Starting in" popup (`frontend6::member_starting`) |
| 0x101, 0x107, 0x108, 0x109, 0x10a, 0x112, 0x113, 0x115 | matchmaking: section 14 |
| 0x118..0x11a, others | logged and dropped (not carried) |

- **Sent by a PC.**
  - Host:
    - 0x110 mode to each PS3 member, on a change and once to a newcomer.
    - 0x104 lobby state in mode 2 at NET_SM 16 / 18, on a change. Fields: mode, net game, profile word 0, the page on
      top, NET_SM, and the options from ngm +0x21b4.
    - 0x114 together with kStartingMessage.
    - 0x102 {our NpId, room} at "Start Match goes on" (mode 2).
    - 0x10e together with kOpPartyIn.
    - 0x106 and StartConnection in the handshake (10.3).
    - 0x117 {room} when the leader leaves its custom game voluntarily.
    - 0x101 in answer to 0x100.
  - Member: 0x10d to a PS3 leader's 0x102. With a PS3 host, 0x105 {our net id, 0, room} at Leave::Enter.

### 10.2 Identity (R6)

- While a PS3 other than us is in our custom game room, the game's net ids are the room's member ids (12 bits) for
  everyone, ourselves included. That covers trackers (+0x120), the match session's member records (+0x10) and own /
  host ids (+0xb00 / +0xb04), and so every event. Every PC computes the same ids from the room, so no message is
  needed (open point O1: assumed equal on PS3 and PC).
- Keys stay the session's numbers. A PS3 member's key is 0x1000 + its number: on its tracker (+0x23c), its record
  (+0 and +0x34) and the match session record (+0x18). The game's relay through the host therefore finds the PS3's
  record, and a PS3's mailbox sender is never taken for a PC's.
- Trackers then carry the real NpIds. A PS3 tracker starts not connected (+0x275 = 0), without PlayerInfo (+0x148 = 0)
  and unable to talk to all (+0x27c = 0).
- A player the room does not list gets no tracker. A PS3 that is not in our custom game room gets none either.
- When to rewrite:
  - When the room or its PS3 set changes and no match runs (NET_SM up to 21), trackers and the match session are
    rewritten. A member's tracker is found by what never moves: the local pointer for us, else the tracker with the
    member's key; only then by the id last written for it, never on the local tracker for another member, never on a
    tracker whose key another member has, and never by the id about to be written (another member may still hold
    it, e.g. when the room numbers the members in another order than the session, or two PCs swap ids). Without a
    PS3 the tracker is found by its net id as always. Trackers of nobody in the room are cleared.
  - During a match, ids never move: newcomers are added, leavers keep theirs.
  - The match session's ids are written again whenever other code put the session's numbers back.
- The party UI and kick, mute and promote use the same game ids. A PS3 member's kick drops its record and party row
  (there is no room kick for us; `drop_ps3_peer`, logged).
- Room member ids can be above 10 (players joined and left). Nothing uses them as a slot then
  (`session::room_ids()`): a player's slot art record is its tracker's position instead of id - 1, and a co-op
  character is given to any room id (`unlocks.cpp`). Voice keys every player by the session's number, as its packets
  and the connection records do; the game ids its callers pass (mute toggles, the roster and scoreboard icons, the
  in-match gating from tracker +0x120) are converted first (`session::session_number`), and its own player is
  `session::local_number()`. A host migration names the new host by the session's number and the old one, in
  PlayerLeft, by its game id. Without a PS3 every id is the session's number and all of this is the identity.

### 10.3 Handshake (R7, R8)

- Host, EstablishConnection with PS3 members in the room: the state's update is held (LoadLevel waits) while
  `HostHandshake` runs:
  - On entry, 0x106 goes to each PS3 member, again every 10 s while its PlayerInfo is missing.
  - An empty StartConnection (type 0) goes to one PS3 at a time whose record is up, through SendNetEvent with that
    tracker's bit. It is repeated every 10 s until its ConnectionDone (gameplay2.cpp) sets +0x275.
  - Done when every PS3 that counts is connected and its PlayerInfo set +0x148. The state then goes on.
  - Give-up: a PS3 not done 30 s after it appeared, or never in the room 25 s after the start, is dropped (record,
    party row, `player_left`) and logged, so the PCs' match can start.
- Member of a PS3 host: StartConnection is answered by gameplay2.cpp (ConnectionDone to the host's net id, which is now
  its room member id), and 0x106 at once.

### 10.4 The three shapes

- **(a) PC leads and hosts, PS3 members.**
  1. The PS3s get 0x110 {2}, then 0x114, then 0x102.
  2. They join the room and answer 0x10d {1}.
  3. `room_state` waits for every PC in the room and every 0x10d. Then 0x53 = 1, kOpPartyIn and 0x10e {1}.
  4. Lobby: 0x104 on changes.
  5. Start in the lobby: the handshake (10.3), then LoadLevel and ReadyToStart with room ids.
- **(b) PS3 leads and hosts, PC members (transport closed, section 8).**
  1. 0x110 and 0x104 set our lobby, and 0x114 shows the popup.
  2. 0x102: we answer 0x10d {1}, JOINING. Then 0x10e {1}: JoinRoom.
  3. Once in the room, mailbox 0x10e {1}: JOINING 12 -> 14 -> 17, the wait page.
  4. The PS3 host's StartConnection and 0x106 are answered; its LoadLevel loads the map.
  5. PC <-> PC traffic has no record and goes through the PS3 host's relay.
- **(c) Mixed, more PCs.** As (a) for the PS3s. The PCs follow over kFollow / kOpPartyIn as before. Every PC uses the
  room ids once a PS3 is in the room.
- **Leaving and match end (R12).**
  - The PC leader leaving its custom game sends 0x117 to the PS3s (kLeaderLeave to the PCs).
  - A PC client of a PS3 host sends 0x105 at Leave::Enter.
  - A PS3's 0x117 / 0x103 for our room make us leave as a PC's do.
  - Shape b: if the PS3 host disappears from the room during the match: `ps3 session: HOST <ps3> LEFT`,
    `player_left`, netInfo +0x1c = 1 (the game's error path). The host's NpId is remembered (and "not left") only
    while the room lists it, so its leaving fires once even when the session already names another host; it is
    forgotten in the lobby (NET_SM up to 21) when this PC hosts or the host is no PS3, so a later PC-hosted match
    never ends because of it.

### 10.5 Log lines (boot.log), in order

(a), on the PC host:
1. `ps3 session: 0x110 sent to <ps3> (4 bytes)`.
2. `ps3 session: 0x114 sent to <ps3> (0 bytes)`, if the popup is on.
3. `online: Start Match goes on (match room R)`, then `ps3 session: Start Match: N PS3 member(s) follow into room R
   (0x102)` and `ps3 session: 0x102 sent to <ps3> (48 bytes)`. The first send also logs
   `ps3 session: first message 0x... to peer P queued on record K (... event references 1 -> 2)`.
4. `ps3 session: a PS3 is in the custom game room R: the game's net ids are the room's member ids (R6)`,
   `ps3 session: match session: our net id A, host net id A`, then
   `player <name>: net id I (room member id), key K, slot S ... (PS3: not connected yet)`.
5. `ps3 session: 0x10d {1} from <ps3>: it reached the room`.
6. `online: custom game room R: the whole party is in`, then `ps3 session: 0x10e sent to <ps3> (1 bytes)`.
7. `ps3 session: 0x104 sent to <ps3> (40 bytes)` (on lobby changes).
8. `ps3 session: EstablishConnection: handshake with N PS3 member(s); LoadLevel waits for it (R8)`, then
   `ps3 session: 0x106 sent to <ps3> (16 bytes)` and `ps3 session: StartConnection to <ps3> (net id I, tracker T)`.
9. `************** Connection established for <name> (net id I) ...`, then
   `ps3 session: handshake done: every PS3 member is connected and sent its PlayerInfo; LoadLevel goes on`.

(b), on the PC member:
1. `ps3 session: 0x110 {2} from the PS3 leader: posted for the lobby`, `ps3 session: 0x104: the leader's net game G
   applied (...)` (or `... has no PC record (map not on PC): not applied`), `ps3 session: 0x114 from the PS3 leader:
   the starting popup`.
2. `ps3 session: 0x102 from the PS3 leader <ps3>: room R, owner <ps3>: answering 0x10d {1}`, then
   `ps3 session: 0x10d sent to <ps3> (1 bytes)` and `ps3 session: JOINING (NET_SM 12): waiting for the PS3 leader's
   0x10e`.
3. `ps3 session: 0x10e {1} from the PS3 leader: joining its room R`, then `ps3 session: joining the PS3 leader's match
   room R (0x10e {1}): request Q`.
4. `ps3 session: in the PS3 leader's room R: JOINING goes on (0x10e {1})`, then `party: JOINING gets 0x10e {1}`.
5. `ps3 session: a PS3 is in the custom game room R: ...`, then `ps3 session: match session: our net id A, host net id
   H`.
6. `************** Asked to start Connection`, then `************** Connections done sending to host H`.
7. `ps3 session: 0x106 from <ps3>: our PlayerInfo sent`.

Refusals and give-ups:
- `ps3 session: 0x... from ... ignored: <why>`; new reasons: 0x102 `a match runs`, `a follow of ours already runs`;
  0x104 `a value no PC lobby has` (after `ps3 session: 0x104 values out of range (mode ..., score ..., time bits ...,
  friendly fire ..., rounds ..., difficulty ...)`); 0x110 `not a mode a PC lobby has`.
- `ps3 session: 64 PS3 messages wait unhandled: the oldest are dropped (once)`.
- `ps3 session: refused: the custom room ... is hosted by a PS3 ...` (list / invite join).
- `ps3 session: <ps3> did not finish the handshake in time ...: dropped`, then
  `ps3 session: dropping PS3 peer <ps3> (...): game record and party row removed, no room kick`.
- `ps3 session: no 0x10e from the PS3 leader in 25 s: JOINING gives up`.

### 10.6 What the owner checks (the ordered boot.log checklist is section 13)

1. T7 / T8 still pass, and a PC-only custom game shows none of the lines above.
2. Shape a (PC host, RPCS3 member, custom game):
   - The PS3 follows into the lobby.
   - The PC log has lines 1-9 of (a) in that order.
   - The map loads on both. On RPCS3 the PC appears in the lobby and the match.
3. Shape b (RPCS3 leads, PC member):
   - The PC shows JOINING, then the wait page, then the PS3's map.
   - The PC log has lines 1-7 of (b).
   - Compare the room member ids the PC logs with the ids RPCS3 uses (open point O1).
4. Shape c (two PCs, one RPCS3):
   - Both PCs log the same `net id I (room member id)` for every player.
5. Note any `ignored` line and any refusal.

### 10.7 Not done, assumptions

- Not carried:
  - The party merge after a match (0x118..0x11a). Matchmaking with a PS3 is in section 14.
  - Joining a PS3-hosted game from the list, an invite or a friend: refused, with its own log line.
- 0x105 (10.8): PS3 tracker +0x235 is PS4 tracker +0x26d. A PS3 client's 0x105 sets it as the game's results page
  would. Owner decision: our host keeps its 10 s safety timer (`session.cpp results_hold`, then every other player is
  marked done). The PS3 has none: with two or more players a PS3 host waits until every other player sent 0x105.
- A PS3 host sets its net clock to 0 at the match setup; a PC host does not (not done). With PCs and PS3s in one match the
  PC clients already follow our clock, and a jump at the match setup on the host alone would move every PC client's
  correction. A PS3 client samples our clock (kind 2) anyway.
- Voice: no PS3 voice is carried yet. PC voice in a room with a PS3 keys players by the session's numbers and
  converts the game ids (10.2), so mutes, talking icons and gating name the right PC.
- Assumptions:
  - Connection +0x160 is the mailbox sender field for type 46 (SESSION-INTERFACE 1.5); the Apply gets M
    (gameplay2.cpp).
  - SetNetGame's third argument is the 20-byte override block (ngm +0x21b4 layout).
  - `0x6144b0` may be called without arguments (the wait page does).
  - The profile word is sent as 0. NpId bytes after the 16-character online id are zeros.

### 10.8 Results screen (0x105)

- Direction: a client sends 0x105 {own net id, 4 pad, room} (16 bytes big-endian toward a PS3) to the host at
  Leave::Enter, once per Leave. A PC client of a PS3 host does (10.4).
- The host's results page (ShowResults::Update, PS3 and PS4 alike) reads it: room equal to netInfo +0x60 -> the
  tracker whose net id (+0x120) is the message's gets "finished the results" (+0x26d, PS3 +0x235). The page then
  counts players in use and not left: one or none, its timer decides; two or more, it leaves when every other one has
  the flag, with no timer.
- PC host, PS3 client: our mailbox reader takes the PS3's 0x105 (the game's own reader would read its big-endian
  payload wrong) and, while this PC's match is in ShowResults, sets that tracker's +0x26d itself (`ps3_session.h
  mark_results_done`). Outside the results page it is logged and dropped: the flag lives until the next tracker reset,
  and a late 0x105 must not finish the next match's results.
- Owner decision (kept): our host holds ShowResults 10 s and then marks every other player done
  (`session.cpp results_hold` / `mark_others_done`), so a PS3 client that never sends 0x105 cannot keep it waiting.
  This is not PS3 behaviour (a PS3 host with two or more players waits without a timer).
- Log: `ps3 session: 0x105 from <ps3>: net id I finished the results (room R): tracker T marked (+0x26d)`, or
  `... ignored: the results page is not up` / `not our room` / `no tracker has its net id`.

### 10.9 A PS3 record before its key is final (PC plain member)

- Until the session knows a PS3 member, its record has the key 0x8000 + its link handle, which no tracker carries.
- Send: the game's SendEventAll (`0x644ab0`, TRANSPORT-INTERFACE 1.3) queues an event on a record only when the
  record's key equals a target tracker's +0x23c. So nothing the game sends is queued on a placeholder record. A
  tracker of that PS3 that already has its final key (0x1000 + n) finds no record: as a client its net id goes on the
  relay list through the host's record (the host relays it); only a PS3 that is our host would miss events in that
  window, and its tracker and its record key come from the same session data in the same frames. Session messages
  (`send_ps3_message`) go to the record by handle, which is intended. Nothing is misrouted to another player.
- Receive: a type 46 the PS3 sends in that window is filed under the placeholder key; it is taken and handled under
  the member's key once known (10.1). Before the fix it stayed in the mailbox for the game's own readers.

## 11. Match start, maps and content

What a custom game with a PS3 player starts with: which game an index names, who may start which game, what a PC
publishes about its content, and what a PC does with a PS3 host's game it lacks. PC <-> PC is unchanged: every rule
below needs a PS3 in the party or the room (the presence index is the identity for every index a PC can have).
Code:
- `ps3_match.h`: the game-free rules (net game map, content flags, the Start Match content check). Tests:
  `tests/test_u2mp_ps3_match.cpp` (target `u2mp-ps3-match-test`).
- `ps3_convert.cpp`: the one net game map over the bound tables (`net_game_from_ps3`, `net_game_to_ps3` in
  `u2mp_internal.h`) and the LoadLevel Apply guard.
- `session.cpp`: `ps3_content_ok` (Start Match), the 0x104 reader and writer, `ps3_refused_frame`.
- `online.cpp`: member data +19, `member_content`, the presence index. `unlocks.cpp`: a PS3 player's skin art.

### 11.1 Net game index: one map

- The PC binds the PS4 `*net-games*` (records of 0x90 bytes). It is, record for record and in the same order, the first
  284 records of every PS3 net-patch9 seen (server download 403 records, RPCS3 GOTY copy 350, disc versions 289 /
  284): same record id, level, game type, limits, rounds, flags. So PS3 index i and PC index i are the same game for
  i < 284; the PS3 records from 284 on are on ten levels no PC (and no PS3 package here) has. Since NETPATCH_VERSION
  u2dc3 a PC binds the server's own `*net-games*` instead when it fits (PORT-NETPATCH.md): it lists the server's games
  from 284 on too, but they stay unshared here (to_ps3 -1), so Start Match with a PS3 in the party refuses them (11.3).
- One map serves every user: the LoadLevel Apply (11.4), the 0x104 reader and writer (section 10.1), the Start Match
  check (11.3) and the presence index (section 1; a PS3 friend's unmapped game shows no map line).
- The presence block's net game index is the raw index, as before: PC -> PS3 is the identity for every shared index,
  so the presence needs no map call.
- It is built over the bound table at first use and again when the table moves, only on the game's net thread (the
  frame that runs the session), with checked reads of the table head, each record and each level id; a call from any
  other thread gets the last map built, or the identity over the 284 shared indexes before the first. Run-time check: count, then per
  record (read with the 0x90 stride, up to 284) a non-zero record id that no other record repeats, a level id the
  level table has, a game type 0..12. Passed: indexes 0..min(count, 284) - 1 are shared. Failed (for example the
  import's own `*net-games*` conversion, whose records have variable size and read as garbage from record 1 on with
  the 0x90 stride): the same identity as a fallback, and one log line naming the first bad record.
- PC -> PS3 is the identity as well; the PC lists only shared records, so a PC host never names a game a PS3 with any
  net-patch9 (build key 0x0009004e) lacks. A PS3 whose last net-patch9 was another version only differs from 284 on.

### 11.2 Content flags in the member data

- The PS3 content flags: bit 0 map pack 1 (Facility, the map pack Ruins), bit 1 map pack 2 (Highrise, Museum); the
  base game has no bit (a GOTY copy without packs: 0). Our `dlc_packs()` has bit 0 = base (always), bit 1 = pack 1,
  bit 2 = pack 2 (a pack counts when its converted files and registry lines exist), so toward the PS3 rules every PC
  value is `dlc_packs() >> 1` (`ps3_match::ps3_flags`), this PC's and the PCs' kInfo `packs` alike.
- A PS3 publishes its flags in its room member data at +19; a PS3 host's Start Match ANDs every member's. The PC
  writes `dlc_packs() >> 1` there too, only while a PS3 is in that room (party or custom game room; `member_blob` is
  the only writer of +19, so the party phase and the custom game room agree); `ps3_records_tick` publishes the member
  data again when a PS3 comes in or leaves. Without a PS3 the byte stays 0 as before.
- Ruins: a PC with map pack 1 imported plays the map pack Ruins (its import has it), a PC without it the base Ruins.
  A PS3 host that saw bit 0 in our flags therefore loads the same Ruins as we do; without it it refuses the game.

### 11.3 Start Match with a PS3 in the party (PC host)

Before the countdown (`custom_start_ok`), when a PS3 is in the party, in the PS3 order and with its texts, all in the
PS3 flags (11.2):
1. The record's content value v (PS4 record +0x8c; 2 in every co-op arena record, 0 elsewhere) is a mask: v != 0 and
   no bit of v in this PC's flags -> this PC lacks it; no bit of v in the party's common flags (this PC's ANDed with
   each PC's kInfo packs >> 1 and each PS3's member data +19) -> a member lacks it. So the co-op arena's 2 needs map
   pack 2.
2. The map's pack p (level table +0x10: 0, 1, 2) as the mask itself, the same way. No base-Ruins exception: a Ruins
   game needs map pack 1 on every player.
3. Then too many, too few, one team, as without a PS3.

Boxes: this PC lacks it -> 0x0e39fdf3 when the value is 1 (map pack 1), else 0x2341ea7b (so the co-op arena's 2 and
map pack 2 maps), a member lacks it -> 0x58d7fbb3, each with 0x13cabc15. A PS3 whose member data has no +19 yet counts
as 0 (no pack; a GOTY copy has none). A game index the PS3 would not share is refused with 0x58d7fbb3 (cannot happen
with today's data). Matchmaking with a PS3: section 14.

### 11.4 A PS3 host's game this PC lacks (shape b)

- 0x104 in the lobby naming a game without a PC record: not applied (the lobby keeps the last game this PC could
  set), one log line, and a notice: "The party leader chose a map this PC does not have ...". Once per new game.
- LoadLevel naming such a game (the last guard): the Apply is not run (match +0xb54 stays clear, no SetNetGame); the
  session code logs it, shows "The host started a map this PC does not have. Leaving the match." and leaves through
  the game's own error path (netInfo +0x1c = 1, as when the PS3 host leaves the room).
- A mapped index that differs from the PS3's (none today) is written into the event before the game's Apply.

### 11.5 Settings, skins, boosters

- LoadLevel (type 2) has the same 137-bit body on both builds: index s32, score s32, time f32 bits, friendly fire 1,
  rounds s32, co-op difficulty 8. The game's own Write and Read are used unchanged; the receiver's SetNetGame
  re-derives the co-op difficulty and friendly fire from the game type, and the type numbers are equal on both sides.
- 0x104's five option words are built field by field (section 10.1; the two byte fields in the top byte of their
  big-endian words), never by swapping the memory words.
- Skins (PlayerInfo type 45): positions mapped by skin id between the PC's merged table and the PS3's net-patch9
  order; a skin the other side lacks becomes that side's default of the field's side (hero Drake `b095d270`, villain
  `d563941a`). Today's import: PS3 18 -> PC 1, PS3 75 -> PC 0, PS3 41 -> PC 35, PC 2 -> PS3 1, PC 40 -> PS3 52, PC 65
  and later (PC-only) -> PS3 0 / 18. A PS3 player has no package names (no kInfo): its slot art comes from its
  PlayerInfo positions (`unlocks_apply_slot_skins`).
- Boosters (types 18, 45): identity while the bound booster table is net-patch9's (logged "same order"), else by
  booster id; an unknown one is -1 (none). Details: `crossplay-ps3-events.md` section 2.

### 11.6 Log lines (boot.log)

- At first use: `ps3 match: net game map: PS3 and PC indexes 0..283 name the same games (284 PC records, fixed 0x90
  records checked: ids, levels, game types)`; a problem: `... fails the fixed-record check at record N ...: identity
  for 0..283 as a fallback` or `ps3 match: no *net-games* table bound yet ...`.
- With a PS3 in a room: `online: member data 0x59 to <kind> room R: ..., content flags 0xF (a PS3 is in the room)`
  (PS3 encoding: 0x3 both packs, 0x1 map pack 1, 0x2 map pack 2, 0x0 none).
- PC host, Start Match: `Start Match with a PS3: net game G, content bits 0xC, map pack P, this PC 0xM, party 0xA`
  (this PC and party in the PS3 encoding), then nothing (allowed) or `Start Match: a party member lacks the game's
  content (PS3 rules, no base Ruins)` / `Start Match: this PC lacks the game's content (PS3 rules)`; `Start Match: PS3
  member <ps3> published no content flags (member data +19): taken as no map pack` when its +19 is missing.
- PC member of a PS3 host: `ps3 session: 0x104: the leader's net game G applied (...)` or `... has no PC record (map
  not on PC): not applied`; at the start `ps3 events: LoadLevel from a PS3 host: net game G (PC net game G)`, or
  `LoadLevel index G -> none (map not on PC)` and `ps3 session: the PS3 host's LoadLevel names net game G, which has
  no PC record (map not on PC): leaving the match`.

### 11.7 Assumptions and open points

- The member data byte +19 is assumed to use the same encoding as the PS3 flags word (bit 0 map pack 1, bit 1 map
  pack 2; spec open point, safest assumption). The record's content value and the level's pack are masks against it,
  so the co-op arena value 2 asks for map pack 2. If the live PS3 data shows another bit order, only `ps3_match.h`
  changes.
- Which net-patch9 a PS3 runs is not known; only indexes from 284 on differ between versions, and a PC never names one.
- What a PS3 member does with a LoadLevel it cannot load is not known; the PC host refuses such starts (11.3).
- Without a PS3 the PC does not check the record's content bits (as before): a PC host can still start a co-op arena
  game with a PC member that lacks the content those bits name.

## 12. Events and animation

The event layer is `crossplay-ps3-events.md`: the net event types whose PS3 form differs (2, 7, 8, 9, 12, 16, 17, 18,
24, 25, 43, 45, 64), the guards on a PS3's packets (types 12, 16, 17, 46), the animation groups and the CharacterMove
animation blob, with its own log lines. How it fits
the layers above (checked statically, 2026-12-06):
- Every event the PC sends to a PS3 is queued through the game's own senders and packed by `gamenet.cpp` under
  `ps3_form::active`: PlayerInfo (`0x6144b0`), StartConnection (the event factory and SendEventAll with the PS3's
  tracker bit), ConnectionDone (the game's sender, `gameplay2.cpp`), ReadyToStart, LoadLevel and AssignTeam (the game's
  EstablishConnection), type 46 (`send_ps3_message`, one record). The wrappers convert each exactly once per record
  (`crossplay-ps3-events.md` section 2); no path writes the PC form into a PS3 record.
- Types 62 and >= 80 cannot be queued: the game's factory refuses them on both builds (`crossplay-ps3-events.md`).
- Animation rows: a CharacterMove crosses by the groups of the character it names, players and object characters
  (co-op enemies) alike: an object by its 32-bit handle through the net manager's handle map, then its net pose
  generator's 8 groups; a player by its tracker, then its own list (`crossplay-ps3-events.md` section 3). A character
  that cannot be found crosses as the bind pose, never by another row.
- Ids: with a PS3 in the room every tracker carries the room member id (10.2), so type 12 and every 12-bit id are the
  ids the PS3 uses; relays through the PC host resolve by the same ids on every PC. The life byte of type 12 is the
  game's own on both sides and nothing here rewrites it (unverified: section 13 checks it).
- Clock: type 12 stamps and snapshot expiry both read the game clock that the net clock object mirrors; a sync with a
  PS3 host moves both (`step_net_clock`), and a PC host answers a PS3's clock request with that same clock.
- Mixed rooms: a PC member's PS3 record is direct, so its events go to the PS3 once (not on the relay list to the PC
  host); a PS3 sends to every member directly and only lists the ones it cannot reach for the host to relay.

## 13. First live test (RPCS3): steps and what boot.log must show

Setup: one PC with this build, RPCS3 with Uncharted 2 GOTY NPUA80698 1.10 (net-patch9 loaded, so its build key is
0x0009004e), both on RPCN, friends, RPCS3 log level `sys_net` Notice. First run T7 and T8 (sections 7 and 8): both
must still pass. Then shape (a) and shape (b) below, a base map first (for example a Team Deathmatch on a base map),
then a Ruins game, then a co-op game. Read the PC's boot.log top to bottom; every line below must come in this order
("N", "R", "K", "I" stand for numbers). A missing line names the layer that failed.

### 13.1 Shape (a): the PC leads and hosts, the PS3 is a member

| # | boot.log line (PC host) | if it is missing |
|---|---|---|
| 1 | `ps3 events: 12 of 12 event types wrapped for PS3 peers`, `ps3 events: NpcChangeOwnership from a PS3: its u32 is read before the game's Read`, `ps3 events: guards on PS3 packets: CharacterMove blob <= 1376 bits, KillInfo entries <= 8, Message size < 0x1fc and within the packet` and `ps3 anim: player and object (co-op enemy) anims cross ...; PC anim form 10-bit phases` | a vtable moved (another executable): those events reach the PS3 in the PC form and it drops the rest of the packet |
| 2 | `online: invite to <ps3> (PS3 form)`, `online: party: <ps3> joined party (member data 48 bytes: ...)` | the invite or the room join failed (sections 1, 7) |
| 3 | `online: peer <ps3> is a PS3 (...)`, `party: PS3 member <ps3> joined the party (net id N, slot S)` | the PS3 was not recognised: no record, nothing below happens |
| 4 | `ps3 link: peer N: game record R attached, key K, direct (PS3 packet form)`, `online: PS3 peer <ps3> is gamenet peer N (net id K)` | no free connection record, or the link is not active (signaling) |
| 5 | `online: member data 0x59 to party room R: ..., content flags 0xF (a PS3 is in the room)` | the PS3 host side of 11.2 is not reached; the PS3 cannot check us (matters in shape b) |
| 6 | `online: PS3 member data of <ps3> (48 bytes): ...` (note byte +19: its content flags, 0x1 map pack 1, 0x2 map pack 2) | no member data from the PS3: its flags count as 0 (no pack) at Start Match |
| 7 | `ps3 link: first data packet to peer N (record R): 9 bytes, 65 bits: 00 80 10 00 00 00 00 00 00` | the record has no cadence: the link layer did not start |
| 8 | `ps3 link: first data packet from peer N accepted (record R): seq S, ack A, ...` and `ps3 link: peer N: first pong, latency L ms` | the PS3 does not take our packets (packet form, byte order) or does not send to us |
| 9 | `ps3 session: 0x110 sent to <ps3> (4 bytes)` | the session layer does not see the PS3 member |
| 10 | `ps3 match: net game map: PS3 and PC indexes 0..283 name the same games (...)` (at the first lobby state at the latest) | `fails the fixed-record check`: the bound table is not the PS4 one; report it |
| 11 | Start Match: `Start Match with a PS3: net game G, content bits 0x0, map pack 0, this PC 0x.., party 0x..` | the PS3 was not counted as a party member (`member_is_ps3`) |
| 12 | `ps3 session: 0x114 sent to <ps3> (0 bytes)` (popup on), `online: Start Match goes on (match room R)`, `ps3 session: Start Match: 1 PS3 member(s) follow into room R (0x102)`, `ps3 session: 0x102 sent to <ps3> (48 bytes)` | the start was refused (a `Start Match: ...` line says why) |
| 13 | `ps3 session: a PS3 is in the custom game room R: the game's net ids are the room's member ids (R6)`, `ps3 session: match session: our net id A, host net id A`, `player <name>: net id I (room member id), key K, slot S ... (PS3: not connected yet)` | the PS3 did not join the custom game room (see RPCS3's log for the 0x102) |
| 14 | `ps3 session: 0x10d {1} from <ps3>: it reached the room`, `online: custom game room R: the whole party is in`, `ps3 session: 0x10e sent to <ps3> (1 bytes)` | the PS3 did not answer the follow: its lobby waits, ours goes back after the time-out |
| 15 | `ps3 session: 0x104 sent to <ps3> (40 bytes)` on each lobby change | the PS3's lobby shows other settings than ours |
| 16 | `ps3 session: EstablishConnection: handshake with 1 PS3 member(s); LoadLevel waits for it (R8)`, `ps3 session: 0x106 sent to <ps3> (16 bytes)`, `ps3 session: StartConnection to <ps3> (net id I, tracker T)` | EstablishConnection did not see the PS3 tracker (ids, 10.2) |
| 17 | `ps3 link: net clock: answered the first clock request of peer N (our clock C)` | the PS3 asks another clock source: its snapshots of us expire or jump |
| 18 | `************** Connection established for <name> (net id I)`, `ps3 events: skin map A PC / B PS3 records (...)`, `ps3 events: PlayerInfo from a PS3: net id I hero x -> y, ...` | ConnectionDone or PlayerInfo from the PS3 is not read: after 30 s `... did not finish the handshake in time ...: dropped` |
| 19 | `ps3 session: handshake done: every PS3 member is connected and sent its PlayerInfo; LoadLevel goes on` | as 18 |
| 20 | `ps3 events: PlayerInfo to a PS3: ...`, `ps3 events: type 18 written in the PS3 form`, `online: NetEventLoadLevel applied (match+0xb54), host` | the PS3 gets our player setup in the PC form or not at all |
| 21 | In the match: `ps3 anim: run-time table counts: proto 1548, npc-normal-base 4 ...`, `ps3 anim: group <name> (row R, slot S): ... same as the PS3` (row 0 players; in a co-op game also rows 1..6 and `ps3 anim: first object character found by its handle (row R) ...`), `ps3 anim: first CharacterMove to a PS3 with same tree ...`, `ps3 anim: first CharacterMove from a PS3 with same tree ...` | `not proven` / `bind pose`: that group's animations show the bind pose on the other side; no line from a PS3: the PS3 sends no snapshots or we drop them (check `ps3 link: first message packet from peer N unpacked`) |
| 22 | `ps3 events: type T written in the PS3 form` / `read in the PS3 form` for each converted type that crosses (7, 16/17, 24/25, 45, 64 ...) | a `payload does not fit the stream` line names the type whose layout is wrong |
| 23 | Match end: back in the lobby, `ps3 session: 0x105 from <ps3>: net id I finished the results (room R): tracker T marked (+0x26d)` (while our results page is up; our host still leaves after its 10 s, 10.8), `ps3 session: 0x104 sent to <ps3>` on the next change | the PS3 stays on its results or leaves: note what RPCS3 shows |

On RPCS3: the PS3 follows into the lobby, shows the PC's game and settings, loads the same map, sees the PC move
with animations (not a T-pose) and in the PC's skin. If the PC is invisible or frozen on the PS3 while every line
above is there, check the type 12 life byte (section 12) and the RPCS3 log for dropped snapshots. In the co-op game
the enemies the PC host owns must move with animations on the PS3 (and the PS3's on the PC): a T-pose there with
many `... or its group list not found: bind pose only` lines means the handle map or generator layout differs.

### 13.2 Shape (b): the PS3 leads and hosts, the PC is a member

| # | boot.log line (PC member) | if it is missing |
|---|---|---|
| 1 | as (a) 1 | as (a) 1 |
| 2 | `online: invite from <ps3>: party room <id>`, `online: party: the owner <ps3> of room ... is a PS3 (...)`, `online: transport switch: the party owner is a PS3`, `party: the PS3-led party lists N member(s) from the room (owner <ps3>), our net id M` | the PS3 owner was not recognised (section 8) |
| 3 | `ps3 link: peer N: game record R attached, ...`, `ps3 link: the game session's host is PS3 peer N: net clock sampling starts`, `ps3 link: net clock: asking the PS3 host (peer N) for its clock` (an owner taken for a PS3 by silence alone first logs `online: PS3 peer <ps3> (...): no game link until a PS3 packet comes from it`; its record follows its first PS3 packet) | no record: nothing of the match can work |
| 4 | `online: member data 0x59 to party room R: ..., content flags 0xF (a PS3 is in the room)` | the PS3 host sees no content flags of ours and may refuse every game (11.2) |
| 5 | `ps3 link: first data packet ...` (both ways), `ps3 link: peer N: first pong ...`, `ps3 link: net clock: 8 samples from the PS3 host: clock moved by +D ticks (a -> b)` | as (a) 8; no clock line: our snapshots carry another time than the PS3 expects |
| 6 | `ps3 session: 0x110 {2} from the PS3 leader: posted for the lobby`, `ps3 session: 0x104: the leader's net game G applied (score ..., rounds ..., friendly fire ..., difficulty ...)` | the PS3's type 46 is not unpacked or not taken from the mailbox (section 10.1) |
| 6a | or `ps3 session: 0x104: the leader's net game G has no PC record (map not on PC): not applied` and the notice on screen | the leader chose a PS3-only game (G >= 284): expected, choose another |
| 7 | `ps3 session: 0x114 from the PS3 leader: the starting popup` (popup on) | the PS3 started without the popup, or 0x114 was not read |
| 8 | `ps3 session: 0x102 from the PS3 leader <ps3>: room R, owner <ps3>: answering 0x10d {1}`, `ps3 session: 0x10d sent to <ps3> (1 bytes)`, `ps3 session: JOINING (NET_SM 12): waiting for the PS3 leader's 0x10e` | the follow did not come or the PS3 refused our content flags (its box on RPCS3) |
| 9 | `ps3 session: 0x10e {1} from the PS3 leader: joining its room R`, `ps3 session: joining the PS3 leader's match room R (0x10e {1}): request Q`, `ps3 session: in the PS3 leader's room R: JOINING goes on (0x10e {1})`, `party: JOINING gets 0x10e {1}` | `no 0x10e from the PS3 leader in 25 s: JOINING gives up`: the PS3 never saw the whole party in its room |
| 10 | `online: member data 0x59 to custom room R: ..., content flags 0xF (a PS3 is in the room)`, `ps3 session: a PS3 is in the custom game room R: ...`, `ps3 session: match session: our net id A, host net id H` | the ids stay the session's: the PS3 cannot match our events to us |
| 11 | `************** Asked to start Connection`, `************** Connections done sending to host H`, `ps3 session: 0x106 from <ps3>: our PlayerInfo sent`, `ps3 events: PlayerInfo to a PS3: ...` | the PS3 host's handshake does not reach us: it drops us after its time-out |
| 12 | `ps3 events: PlayerInfo from a PS3: ...`, `ps3 events: type 18 read in the PS3 form` | the PS3's player setup is not read: wrong skins or boosters |
| 13 | `ps3 events: LoadLevel from a PS3 host: net game G (PC net game G)`, then `online: NetEventLoadLevel applied (match+0xb54), client` | `LoadLevel index G -> none (map not on PC)` and `ps3 session: the PS3 host's LoadLevel names net game G ...: leaving the match`: the PS3 started a PS3-only game; no line at all: LoadLevel did not arrive (handshake) |
| 14 | In the match: as (a) 21 and 22 | as (a) 21 and 22 |
| 15 | Leaving: `ps3 session: 0x105 sent to <ps3> (16 bytes)`; the PS3 host leaving the room: `ps3 session: HOST <ps3> LEFT: ...` | the PS3 host waits for us at the results |

Shape (c), two PCs and one PS3 (as (a) on the PC host): both PCs log the same `player <name>: net id I (room member
id)` for every player, and the PC member logs (a) 4, 7, 8 for its own record to the PS3 (`direct`).

Refusals that point at a problem: any `ps3 link: ... dropped` after the first second, `ps3 session: 0x... from ...
ignored: ...`, `ps3 session: 0x104 values out of range ...`, `ps3 events: type T ...: payload does not fit the
stream`, `ps3 events: type T from a PS3 refused: ...`, `ps3 anim: ... not as expected ...: bind pose`,
`ps3 link: net clock: an answer from peer N ...: not a sample`, `ps3 session: 64 PS3 messages wait unhandled ...`,
and `ps3 match: ... fails the fixed-record check`.

## 14. Matchmaking with PS3 players

Written from a behaviour description of the PS3 game. The rules without game access are in `ps3_matchmaking.h` (test
`test_u2mp_ps3_matchmaking`), the message codes in `ps3_session.h` (test `test_u2mp_ps3_session`). Not yet tried in a
live match with RPCS3.

### 14.1 Finding each other

- Room key, content bits, skill value and search filters come from the playlist and criteria tables of the server's own
  data, combined as on PS3, so a PC and a PS3 with the same content put the same values on a room and ask for them.
- A PC room also writes attribute 0x52, which a PS3 never does. That tells the two apart.
- The minimum number of players stays 2 on the PC in every competitive playlist (owner rule); a PS3 host waits for more.

### 14.2 A PS3 joins a PC's room

1. While the PC gathers (NET_SM 16) it answers the link of a player that is in none of its rooms yet.
2. The PS3 sends 0x100 with its whole party. The slot manager reserves all or none and answers 0x101.
3. The PS3 joins the room and is listed as a player. A PS3 party member of ours counts once it is in the match room.
4. The room is closed and hidden during the vote and the match.

### 14.3 A PC joins a PS3's room

1. The link to the owner comes first, then the ping check of the search pass, then 0x100 for the whole party. No 0x101
   within 6 s, a refusal or a failed link: next room.
2. On 0x101 the PC joins the room. There is no PC transport to a PS3: the room lists the players and the PS3's messages run
   the rest (`ps3_match_enter`, `ps3_match_tick`).
3. 0x109 sets up the match session. When its countdown ends the PC shows the wait page and waits for the LoadLevel.
4. After the match the PC stays in the room (PS3: 30 s until the next gathering ends).
5. When the host leaves or its link is gone, a player alone or a party leader searches again; a party member goes back to
   its leader.

### 14.4 The vote

| Code | From, to | Content |
|---|---|---|
| 0x112 | host to all | the two net games (PS3 indexes), the deadline on the host's net clock |
| 0x10a | voter to all | the choice, 0 or 1 |
| 0x109 | host to all | the net game (PS3 index), the start as seconds since 1970 |

- A PC host offers only games every member can play while a PS3 is in the room: known to the PS3, with content all have.
- A PC in a PC's room ignores 0x10a from a PS3: its host counts it and passes it on.
- In a PS3's room other PCs' votes are not in a PC's shown counts. The PS3 host counts them.
- The start time in 0x109 uses each machine's own clock. The wait is never longer than the 15 s countdown.

### 14.5 Mixed parties

| Code | Meaning | When a PC sends it to its PS3 members | When its PS3 leader sends it |
|---|---|---|---|
| 0x114 | "Starting in" | Start Match | popup |
| 0x115 | cancelled | the leader goes back | popup closes |
| 0x107 | into matchmaking | the countdown ran out | matchmaking page |
| 0x113 | this room | after creating or joining a room | link, then join (the leader holds the slot) |
| 0x103 | that room is over | the room was left | out of the room |
| 0x108 | matchmaking is over | the leader left | back to the lobby |

A member that cannot reach the room sends 0x103 to its leader; a gathering leader then leaves the room and searches again.
