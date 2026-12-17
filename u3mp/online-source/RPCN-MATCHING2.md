# RPCN NP Matching2 + Signaling: client protocol notes

Private reference for adding sceNpMatching2 rooms and sceNpSignaling to `u3_online.cpp`, so that the PC build of
Uncharted 2 (PS3 GOTY NPUA80698) can match through RPCN with RPCS3 players. Read-only research from source code; no
server was contacted. Server addresses and credentials are intentionally absent.

Sources (shallow clones, read 2026-11-09):

| Repo | Commit | Date | Files read |
|---|---|---|---|
| RipleyTom/rpcn (Rust server, v1.12.1) | 7a3c3c4 | 2026-10-20 | `src/server.rs`, `src/server/client.rs`, `client/cmd_room.rs`, `cmd_server.rs`, `cmd_misc.rs`, `cmd_session.rs`, `notifications.rs`, `room_manager.rs`, `game_infos.rs`, `udp_server.rs`, `stream_extractor*.rs`, `np2_structs.proto`, `servers.cfg`, `CHANGELOG.md` |
| RPCS3/rpcs3 (client) | 4759959 | 2026-11-08 | `Emu/NP/rpcn_client.cpp/.h`, `rpcn_types.h`, `np_handler.cpp`, `np_requests.cpp`, `np_notifications.cpp`, `signaling_handler.cpp/.h`, `vport0.h`, `generated/np2_structs.proto`, `Emu/Cell/Modules/sceNp2.cpp`, `sceNp.cpp`, `Emu/Cell/lv2/sys_net/nt_p2p_port.cpp`, `lv2_socket_p2p.cpp`, `lv2_socket_p2ps.h` |

The two `np2_structs.proto` files are byte-identical.

---

## 0. The most important corrections to the task brief

1. **RPCN no longer uses FlatBuffers.** RPCN 1.7.0 (2026-01-23) is a "Major migration from Flatbuffers to Protobuf
   (for a RPCS3 license issue)". Every structured payload is now a **proto3 message** from `np2_structs.proto`
   (package `np2_structs`). Section 4 is a hand-written protobuf recipe, not a FlatBuffers vtable recipe.
2. **Protocol version is still 34** on both sides (`PROTOCOL_VERSION: u32 = 34` in `server.rs`,
   `RPCN_PROTOCOL_VERSION = 34` in `rpcn_client.cpp`). `u3_online.cpp` already checks for 34, so the account and friend
   code is unaffected.
3. **No GrantRoomOwner or KickoutRoomMember command exists.** The CommandType enum has none. RPCS3's
   `sceNpMatching2GrantRoomOwner` and `sceNpMatching2KickoutRoomMember` are `todo` stubs that return CELL_OK and
   **never queue the request callback**. Uncharted 2 imports both (section 6).
4. **Uncharted 2 imports no Matching2 signaling callback.** It does not import
   `sceNpMatching2RegisterSignalingCallback`. It does import the v1 `sceNpSignaling*` API (ActivateConnection by NpId,
   extended handler, GetPeerNetInfo). On RPCS3, peer-to-peer setup for U2 therefore most likely runs through
   **RequestSignalingInfos (27) + SignalingHelper notification (12)**, not through the room-join signaling lists. Both
   paths are documented below.
5. **Some errors close the connection.** If a server handler returns `Err(e)` (not `Ok(e)`), the reply is sent with
   error byte `e` and then **the server closes the TCP session**. Through the launcher relay, one malformed game request
   would sign out the launcher. Section 2.0 lists which errors are fatal.

---

## 1. Packet framing (recap) and what Matching2 adds

TLS over TCP (default port 31313 in RPCN's public config). Every packet starts with a 15-byte little-endian header:

```
u8  type     0 Request, 1 Reply, 2 Notification, 3 ServerInfo
u16 command  CommandType (request/reply) or NotificationType (notification)
u32 size     whole packet including this header; server max 0x800000
u64 id       request id; the reply echoes it; notifications carry 0
```

- ServerInfo (type 3) is sent first: payload is `u32 protocol` (34).
- Reply payload: `u8 ErrorType` then the command-specific body. A body can follow a non-zero error: LeaveRoom always
  appends `u64 room_id`.
- The server only accepts type 0 packets from clients; anything else disconnects.
- Unauthenticated clients have 10 s to send each header and can only use Login/Create/Delete/SendToken/
  SendResetToken/ResetPassword (anything else gets `Invalid`, which is fatal).
- Notifications that are caused by the sender's own request (UpdatedRoomDataInternal, UpdatedRoomMemberDataInternal,
  RoomMessageReceived when the sender is a destination) are queued and sent **right after the reply** on the same
  connection.
- RPCS3 sends Matching2 requests with packet id = its own 32-bit request id (for example `0x3333xxxx` for internal
  "MISC" requests). Internal requests whose replies are not forwarded use ids ≥ `0x100000001`. Any id works; the
  server only echoes it.

### Body shapes used by Matching2

Three body shapes are used. All integers are little endian.

| Shape | Layout | Used by |
|---|---|---|
| A: com id + protobuf | `char com_id[12]` + `u32 pb_len` + `pb_len` bytes of a proto3 message | CreateRoom, JoinRoom, LeaveRoom, SearchRoom, GetRoomDataExternalList, SetRoomDataExternal, GetRoomDataInternal, SetRoomDataInternal, GetRoomMemberDataInternal, SetRoomMemberDataInternal, SetUserInfo, SendRoomMessage |
| B: com id + raw | `char com_id[12]` + fixed raw fields | GetServerList (nothing more), GetWorldList (`u16 server_id`), PingRoomOwner (`u64 room_id`), GetRoomMemberDataExternalList (`u64 room_id`) |
| C: no com id | NUL-terminated strings / raw | RequestSignalingInfos (`npid\0`), RequestTicket (`service_id\0` + `u32 len` + cookie) |

**Communication id format:** exactly 12 ASCII bytes, `NPWRxxxxx_yy`, no NUL. The server checks bytes 0..8 are
`[A-Z0-9]`, byte 9 is `_`, bytes 10..11 are digits; failure is `Malformed` (fatal). RPCS3 builds it from
`SceNpCommunicationId {char data[10]; u8 num; char dummy;}` as `data[0..9] + "_" + %02d(num)`. The server applies
`server_redirs.cfg` redirects (com id A => B) before using it; there are no Uncharted entries there.

Reply bodies with a protobuf use the same `u32 pb_len` + bytes framing (RPCS3 `vec_stream::get_protobuf`).

---

## 2. Commands

### 2.0 Id tables

CommandType (u16, sequential from 0; admin commands start at 0x100 and are irrelevant):

| Id | Command | Id | Command | Id | Command |
|---|---|---|---|---|---|
| 0 | Login | 23 | SetRoomMemberDataInternal | 46 | TusGetData |
| 1 | Terminate | 24 | SetUserInfo | 47 | TusGetMultiSlotDataStatus |
| 2 | Create | 25 | PingRoomOwner | 48 | TusGetMultiUserDataStatus |
| 3 | Delete | 26 | SendRoomMessage | 49 | TusGetFriendsDataStatus |
| 4 | SendToken | 27 | RequestSignalingInfos | 50 | TusDeleteMultiSlotData |
| 5 | SendResetToken | 28 | RequestTicket | 51 | SetPresence |
| 6 | ResetPassword | 29 | SendMessage | 52 | CreateRoomGUI |
| 7 | ResetState | 30 | GetBoardInfos | 53 | JoinRoomGUI |
| 8 | AddFriend | 31 | RecordScore | 54 | LeaveRoomGUI |
| 9 | RemoveFriend | 32 | RecordScoreData | 55 | GetRoomListGUI |
| 10 | AddBlock | 33 | GetScoreData | 56 | SetRoomSearchFlagGUI |
| 11 | RemoveBlock | 34 | GetScoreRange | 57 | GetRoomSearchFlagGUI |
| 12 | GetServerList | 35 | GetScoreFriends | 58 | SetRoomInfoGUI |
| 13 | GetWorldList | 36 | GetScoreNpid | 59 | GetRoomInfoGUI |
| 14 | CreateRoom | 37 | GetNetworkTime | 60 | QuickMatchGUI |
| 15 | JoinRoom | 38 | TusSetMultiSlotVariable | 61 | SearchJoinRoomGUI |
| 16 | LeaveRoom | 39 | TusGetMultiSlotVariable | 62 | GetRoomMemberDataExternalList |
| 17 | SearchRoom | 40 | TusGetMultiUserVariable | 63 | UnlockTrophy |
| 18 | GetRoomDataExternalList | 41 | TusGetFriendsVariable | 64 | SyncTrophies |
| 19 | SetRoomDataExternal | 42 | TusAddAndGetVariable | 65 | DeleteTrophies |
| 20 | GetRoomDataInternal | 43 | TusTryAndSetVariable | 66 | GetTss |
| 21 | SetRoomDataInternal | 44 | TusDeleteMultiSlotVariable | | |
| 22 | GetRoomMemberDataInternal | 45 | TusSetData | | |

("GUI" commands are the old sceNpMatching (v1) GUI API, not Matching2.)

ErrorType (u8):

| Id | Name | Id | Name | Id | Name |
|---|---|---|---|---|---|
| 0 | NoError | 12 | CreationBannedEmailProvider | 24 | DbFail |
| 1 | Malformed | 13 | CreationExistingEmail | 25 | EmailFail |
| 2 | Invalid | 14 | RoomMissing | 26 | NotFound |
| 3 | InvalidInput | 15 | RoomAlreadyJoined | 27 | Blocked |
| 4 | TooSoon | 16 | RoomFull | 28 | AlreadyFriend |
| 5 | LoginError | 17 | RoomPasswordMismatch | 29 | ScoreNotBest |
| 6 | LoginAlreadyLoggedIn | 18 | RoomPasswordMissing | 30 | ScoreInvalid |
| 7 | LoginInvalidUsername | 19 | RoomGroupNoJoinLabel | 31 | ScoreHasData |
| 8 | LoginInvalidPassword | 20 | RoomGroupFull | 32 | CondFail |
| 9 | LoginInvalidToken | 21 | RoomGroupJoinLabelNotFound | 33 | Unsupported |
| 10 | CreationError | 22 | RoomGroupMaxSlotMismatch | | |
| 11 | CreationExistingUsername | 23 | Unauthorized | | |

**Fatal vs. non-fatal.** In `client.rs::interpret_command`, `Ok(err)` replies and keeps the session; `Err(err)` replies
with `err` and **closes the connection**. "Fatal" in the tables below means `Err`. A truncated or undecodable body is
always fatal `Malformed`.

RPCS3 maps the non-fatal errors to these SCE codes (from `np_requests.cpp`):

| RPCN error | SCE code |
|---|---|
| RoomMissing (14) | SCE_NP_MATCHING2_SERVER_ERROR_NO_SUCH_ROOM 0x80022b13 |
| RoomAlreadyJoined (15) | ..._ALREADY_JOINED 0x80022b30 |
| RoomFull (16) | ..._ROOM_FULL 0x80022b19 |
| RoomPasswordMismatch (17) | ..._PASSWORD_MISMATCH 0x80022b17 |
| RoomPasswordMissing (18) | ..._NO_PASSWORD 0x80022b2b |
| RoomGroupNoJoinLabel (19) | ..._NO_JOIN_GROUP_LABEL 0x80022b29 |
| RoomGroupFull (20) | ..._GROUP_FULL 0x80022b1b |
| RoomGroupJoinLabelNotFound (21) | ..._NO_SUCH_GROUP 0x80022b2a |
| RoomGroupMaxSlotMismatch (22) | ..._MAX_OVER_SLOT_GROUP 0x80022b2c |
| Unauthorized (23) | ..._FORBIDDEN 0x80022b07 |
| NotFound (26) | ..._NO_SUCH_USER 0x80022b1c (member data); ..._NO_SUCH_ROOM for LeaveRoom |

### 2.1 GetServerList (12)

- Request: shape B, `com_id[12]` only.
- Reply: `u8 err` + `u16 count` + `count × u16 server_id`.
- With `CreateMissing=true` (the shipped `rpcn.cfg` default) an unknown com id gets **server 1** created on first
  query. With it off, an unknown com id returns count 0.
- RPCS3 sends this synchronously when the game calls `sceNpMatching2GetServerIdListLocal`.
- RPCS3 fakes `sceNpMatching2GetServerInfo` (status AVAILABLE), `CreateServerContext` and `DeleteServerContext`
  locally. No packet is sent for them.

### 2.2 GetWorldList (13)

- Request: shape B, `com_id[12]` + `u16 server_id`.
- Reply: `u8 err` + `u32 count` + `count × u32 world_id`.
- With CreateMissing, an existing server with no worlds gets world **65537** (then max+1 for later ones).
- **Fatal `DbFail`** if the server id does not exist for that com id. Always call GetServerList first and use an id
  it returned.

### 2.3 CreateRoom (14), used for sceNpMatching2CreateJoinRoom

- Request: shape A with `CreateJoinRoomRequest`:

| # | Field | Proto type | Notes |
|---|---|---|---|
| 1 | worldId | uint32 | Must map to a server via servers.cfg or a world created by GetWorldList |
| 2 | lobbyId | uint64 | 0 for world rooms |
| 3 | maxSlot | uint32 | 1..64, else fatal Malformed |
| 4 | flagAttr | uint32 | FULL (0x20000000) is masked off |
| 5 | roomBinAttrInternal | repeated BinAttr | ids 0x57/0x58 only, ≤256 bytes each |
| 6 | roomSearchableIntAttrExternal | repeated IntAttr | ids 0x4C..0x53 |
| 7 | roomSearchableBinAttrExternal | repeated BinAttr | id 0x54, ≤64 bytes |
| 8 | roomBinAttrExternal | repeated BinAttr | ids 0x55/0x56, ≤256 bytes |
| 9 | roomPassword | bytes | exactly 8 bytes, or empty |
| 10 | groupConfig | repeated GroupConfig | |
| 11 | passwordSlotMask | uint64 | bit (63 − (slot−1)) marks a private slot |
| 12 | allowedUser | repeated string | |
| 13 | blockedUser | repeated string | |
| 14 | joinRoomGroupLabel | bytes | 8 bytes, required when groups are used |
| 15 | roomMemberBinAttrInternal | repeated BinAttr | 0 or 1 entry; id must be 0x59 (else fatal) |
| 16 | teamId | uint8 wrapper | **required**: send an empty submessage for 0 |
| 17 | sigOptParam | OptParam | optional; enables server-side signaling hints |

- Reply: `u8 err` + `u32 len` + `CreateRoomResponse { 1: RoomDataInternal internal; 2: OptParam opt_param; }`.
- Non-fatal errors: 18 RoomPasswordMissing (private slots or password groups without a password),
  19 RoomGroupNoJoinLabel, 22 RoomGroupMaxSlotMismatch.
- Fatal errors: **InvalidInput** (world/lobby not known for this com id, or both 0) and Malformed.
- The creator always gets slot 1 and becomes owner (member flagAttr `0x80000000`).
- The server does not check whether the creator is already in another room.

### 2.4 JoinRoom (15)

- Request: shape A with `JoinRoomRequest`:
  `1 roomId uint64, 2 roomPassword bytes(8 or empty), 3 joinRoomGroupLabel bytes(8 or empty),
  4 roomMemberBinAttrInternal repeated BinAttr, 5 optData PresenceOptionData, 6 teamId uint8 wrapper (required)`.
- RPCS3 always sends `optData { data = 16 bytes, len = optData.length }`.
- Reply: `u8 err` + `u32 len` + `JoinRoomResponse { 1: RoomDataInternal room_data; 2: repeated Matching2SignalingInfo
  signaling_data; 3: OptParam opt_param; }`.
- Non-fatal errors: 14 RoomMissing, 15 RoomAlreadyJoined, 16 RoomFull (when FULL is set),
  17 RoomPasswordMismatch, 20 RoomGroupFull, 21 RoomGroupJoinLabelNotFound, 19 RoomGroupNoJoinLabel.
- Fatal: Malformed (label/password length not 8, missing teamId).
- Slot choice: with a correct password, a private slot first and then a public one; otherwise the lowest free public
  slot.
- `signaling_data` is filled only if the room's OptParam has type Mesh (1) or Star (2) **and** `(flag & 1) == 0`:
  - Mesh: one entry per other member.
  - Star: only the hub, which is `hubMemberId`, or the owner if that is 0.
  - Each entry gives the peer's address as described in section 5.4.
- Every previous member receives **UserJoinedRoom (0)**, with a `signaling` address only when signaling applies.

### 2.5 LeaveRoom (16)

- Request: shape A, `LeaveRoomRequest { 1 roomId uint64; 2 optData PresenceOptionData }`.
- Reply: `u8 err` + **`u64 room_id` (always present)**. Errors: 14 RoomMissing, 26 NotFound (not a member).
- Effects:
  - Other members get **UserLeftRoom (1)** with event cause 1 (LeaveAction).
  - If the leaver owned the room, ownership passes silently to the first present id in the `ownerPrivilegeRank` list
    (set through SetRoomDataInternal field 7), otherwise to a random member.
  - If nobody is left, the room is deleted. **RoomDestroyed (2)** is only built when the owner leaves and nobody can
    take over. That only happens when the room is already empty, so in practice nobody ever receives RoomDestroyed
    from RPCN. A game waiting for "room destroyed" after the host quits sees MemberLeft plus a silent owner change.
- RPCS3 also stops all signaling connections tied to that room id (`disconnect_sig2_users`).
- On TCP disconnect, the server leaves every room with cause 5 (MemberDisappeared). **ResetState (7)** does the same
  without disconnecting; RPCS3 sends it when the game ends (`np_handler` terminate). The launcher relay should send
  ResetState when a game link closes, because the launcher session stays up.

### 2.6 SearchRoom (17)

- Request: shape A, `SearchRoomRequest`:

| # | Field | Type | Notes |
|---|---|---|---|
| 1 | option | int32 | bits: 1 owner NpId, 2 + online name, 4 + avatar URL |
| 2 | worldId | uint32 | searched if non-zero |
| 3 | lobbyId | uint64 | searched if worldId is 0 |
| 4 | rangeFilter_startIndex | uint32 | 1-based; 0 is treated as 1 |
| 5 | rangeFilter_max | uint32 | 1..20; 0 or >20 means 20 |
| 6 | flagFilter | uint32 | match when `(room.flagAttr & flagFilter) == flagAttr`; the NAT_TYPE_RESTRICTION bit 0x04000000 is ignored |
| 7 | flagAttr | uint32 | |
| 8 | intFilter | repeated IntSearchFilter `{1 searchOperator uint8w, 2 attr IntAttr}` | ops 1 EQ, 2 NE, 3 LT, 4 LE, 5 GT, 6 GE |
| 9 | binFilter | repeated BinSearchFilter `{1 searchOperator uint8w, 2 attr BinAttr}` | EQ/NE only (other ops panic the server task) |
| 10 | attrId | repeated uint16 wrapper | attrs to include: 0x4C..0x53 int, 0x54 searchable bin, 0x55/0x56 bin external |

- Reply: `u8 err` + `u32 len` + `SearchRoomResponse { 1 startIndex uint32; 2 total uint32; 3 repeated
  RoomDataExternal rooms; }`.
- Hidden rooms (flag 0x10000000) never match. Full rooms still match unless filtered with the FULL flag.
- Errors: fatal only (Malformed).

### 2.7 GetRoomDataExternalList (18)

- Request: shape A, `GetRoomDataExternalListRequest { 1 repeated uint64 roomIds (packed); 2 repeated uint16w attrIds }`.
- Reply: `u32 len` + `GetRoomDataExternalListResponse { 1 repeated RoomDataExternal rooms }`. Missing rooms are
  silently skipped. The owner info is always the full set (option 7).
- U2 does not import this.

### 2.8 SetRoomDataExternal (19)

- Request: shape A, `SetRoomDataExternalRequest { 1 roomId; 2 repeated IntAttr searchable int; 3 repeated BinAttr
  searchable bin (0x54); 4 repeated BinAttr bin external (0x55/0x56) }`. Unknown ids are skipped with a warning.
- Reply: `u8 err`, no body. Errors: 14 RoomMissing, 26 NotFound (not a member), **23 Unauthorized (only the owner may
  set it)**.
- No notification is sent.

### 2.9 GetRoomDataInternal (20)

- Request: shape A, `GetRoomDataInternalRequest { 1 roomId; 2 repeated uint16w attrId }`. attrId is ignored and both
  internal bin attrs are always returned.
- Reply: `u32 len` + `RoomDataInternal`. Errors: 14.
- The room id is not checked against membership.

### 2.10 SetRoomDataInternal (21)

- Request: shape A, `SetRoomDataInternalRequest`:
  `1 roomId uint64; 2 flagFilter uint32; 3 flagAttr uint32; 4 repeated BinAttr roomBinAttrInternal (0x57/0x58);
  5 repeated RoomGroupPasswordConfig {1 groupId uint8w; 2 withPassword bool}; 6 repeated uint64 passwordSlotMask
  (0 or 1 entry; packed); 7 repeated uint16w ownerPrivilegeRank`.
- Only the owner may change flags, password config, slot mask or succession; those fields are ignored for others.
  Any member may set bin attrs, and `updateMemberId` records who set them.
- Reply: `u8 err`, no body. Errors: 14, 26.
- If anything changed, **UpdatedRoomDataInternal (3)** goes to the other members and to the sender, after the reply.

### 2.11 GetRoomMemberDataInternal (22)

- Request: shape A, `{ 1 roomId; 2 memberId uint16w (required); 3 repeated uint16w attrId }`.
- Reply: `u32 len` + `RoomMemberDataInternal`. Errors: 14, 26 (no such member).

### 2.12 SetRoomMemberDataInternal (23)

- Request: shape A, `{ 1 roomId; 2 memberId uint16w (required, 0 = self); 3 teamId uint8w (required, 0 = unchanged);
  4 repeated BinAttr roomMemberBinAttrInternal (exactly one with id 0x59, ≤128 bytes) }`.
- Reply: `u8 err`. Errors: 14, 26, 23 (changing another member while not the owner).
- If anything changed, **UpdatedRoomMemberDataInternal (4)** goes to the other members and to the sender.

### 2.13 SetUserInfo (24)

- Request: shape A, `SetUserInfo { 1 serverId uint16w; 2 repeated BinAttr userBinAttr }`.
- An empty list returns NoError. More than one entry, or an entry with an id other than USER_BIN_ATTR_1, is fatal
  Malformed.
- U2 does not import this.

### 2.14 PingRoomOwner (25), used for sceNpMatching2SignalingGetPingInfo

- Request: shape B, `com_id[12]` + `u64 room_id`.
- Reply: `u32 len` + `GetPingInfoResponse { 1 serverId uint16w; 2 worldId uint32; 3 roomId uint64; 4 rtt uint32 }`.
  **rtt is always 20000 (µs).** Errors: 14.

### 2.15 SendRoomMessage (26)

- Request: shape A, `SendRoomMessageRequest { 1 roomId; 2 castType uint8w (required); 3 repeated uint16w dst;
  4 msg bytes; 5 option uint8w (required) }`.
  - castType: 1 broadcast (dst empty), 2 unicast (1 dst), 3 multicast (member ids), 4 team (not supported; returns
    non-fatal 33 Unsupported). Any other value is **fatal InvalidInput**.
  - option bits fill the source UserInfo: 1 NpId, 2 online name, 4 avatar URL.
- Reply: `u8 err`. Errors: 14, 23 (sender not in the room).
- Receivers get **RoomMessageReceived (9)**. A broadcast also echoes to the sender; unicast and multicast echo only if
  the sender is in `dst`.
- U2 does not import this.

### 2.16 RequestSignalingInfos (27), used for sceNpSignalingActivateConnection

- Request: shape C, `npid` as a C string (no com id). More than 16 characters, or empty, is fatal Malformed.
- Reply: `u8 err` + `u32 len` + `SignalingAddr { 1 ip bytes(4 or 16); 2 port uint16w }`.
  Errors: 26 NotFound (no such user, or the user is not online).
- Address choice:
  - Caller and target have the same public IPv4: the reply is the target's **LAN IPv4 with port 3658 (hard-coded)**,
    and no notification is sent.
  - Both have IPv6: the target's IPv6 address and port.
  - Otherwise: the target's public IPv4 and port as seen by the UDP server.
- In the last two cases the target receives **SignalingHelper (12)** with the caller's NpId and address, and starts
  sending INFO packets to open its NAT (section 5.3).

### 2.17 RequestTicket (28), used for sceNpManagerRequestTicket2

- Request: shape C, `service_id\0` + `u32 cookie_len` + cookie bytes.
- Reply: `u8 err` + `u32 len` + ticket blob (PSN ticket format, signed with the server key; `ticket_public.pem` is in
  the rpcn repo).
- U2 imports `sceNpManagerRequestTicket2` / `GetTicket` / `GetTicketParam`.

### 2.18 GetRoomMemberDataExternalList (62)

- Request: shape B, `com_id[12]` + `u64 room_id`.
- Reply: `u32 len` + `GetRoomMemberDataExternalListResponse { 1 repeated RoomMemberDataExternal { 1 UserInfo; 2 joinDate
  uint64; 3 role uint8w (1 member, 2 owner) } }`. Errors: 14.
- U2 imports `sceNpMatching2GetRoomMemberDataExternalList`.

### 2.19 GrantRoomOwner / KickoutRoomMember

Neither has an RPCN command. RPCS3 returns CELL_OK and never fires the request event, so a game waiting on that
callback stalls on RPCS3 as well.

- Owner changes can only happen through LeaveRoom succession (ownerPrivilegeRank or random).
- If the PC build needs these, emulate them locally: answer the game's request event yourself.
  - Kick: the PC game can only tell the victim through game traffic or SendRoomMessage.
  - Grant: no server state changes, so other clients still see the old `ownerId`.

---

## 3. Notifications

Header: type 2, `command` = NotificationType, id 0. Body layouts (all LE):

| Id | Name | Body | Sent to |
|---|---|---|---|
| 0 | UserJoinedRoom | `u32 len` + `NotificationUserJoinedRoom { 1 room_id uint64; 2 update_info RoomMemberUpdateInfo; 3 signaling SignalingAddr (optional) }` | all previous members |
| 1 | UserLeftRoom | `u64 room_id` + `u32 len` + `RoomMemberUpdateInfo` (the leaver's data) | remaining members |
| 2 | RoomDestroyed | `u64 room_id` + `u32 len` + `RoomUpdateInfo { 1 eventCause uint8w; 2 errorCode int32; 3 optData }` | remaining members |
| 3 | UpdatedRoomDataInternal | `u64 room_id` + `u32 len` + `RoomDataInternalUpdateInfo { 1 newRoomDataInternal; 2 prevFlagAttr uint32; 3 prevRoomPasswordSlotMask uint64; 4 newRoomGroup bytes (list of changed group ids, 1 byte each); 5 repeated uint16w newRoomBinAttrInternal (changed ids) }` | other members + sender |
| 4 | UpdatedRoomMemberDataInternal | `u64 room_id` + `u32 len` + `RoomMemberDataInternalUpdateInfo { 1 newRoomMemberDataInternal; 2 prevFlagAttr uint32; 3 prevTeamId uint8w; 4 repeated uint16w newRoomMemberBinAttrInternal }` | other members + sender |
| 5..8 | FriendQuery/New/Lost/Status | already handled in u3_online.cpp | |
| 9 | RoomMessageReceived | `u64 room_id` + `u16 src_member_id` + `u32 len` + `RoomMessageInfo { 1 filtered bool; 2 castType uint8w; 3 repeated uint16w dst; 4 srcMember UserInfo; 5 msg bytes }` | see 2.15 |
| 10 | MessageReceived | sceNpBasic message (not Matching2) | |
| 11 | FriendPresenceChanged | presence | |
| 12 | SignalingHelper | `u32 len` + `MatchingSignalingInfo { 1 npid string; 2 addr SignalingAddr }` | target of RequestSignalingInfos |
| 13..18 | MemberJoinedRoomGUI, MemberLeftRoomGUI, RoomDisappearedGUI, RoomOwnerChangedGUI, UserKickedGUI, QuickMatchCompleteGUI | `u32 len` + `MatchingRoomStatus` (old Matching v1 GUI API only) | |

**Notifications that do not exist:** owner-changed for Matching2, kicked-out, and signaling-info for Matching2 (the
address rides inside UserJoinedRoom field 3). The current owner can be found from `RoomDataInternal.ownerId` or member
`flagAttr & 0x80000000` the next time room data arrives.

EventCause (uint8 in RoomMemberUpdateInfo / RoomUpdateInfo): 0 None, 1 LeaveAction, 2 KickoutAction,
3 GrantOwnerAction, 4 ServerOperation, 5 MemberDisappeared, 6 ServerInternal, 7 ConnectionError, 8 NpSignedOut,
9 SystemError, 10 ContextError, 11 ContextAction. RPCN emits only 0, 1 and 5.

RPCS3's handling, which a PC client should mirror:

- **UserJoinedRoom**: add the member to the room cache. If `signaling` is present, call `init_sig2(npid, room, member)`
  and `start_sig(addr, port)`, then fire SCE_NP_MATCHING2_ROOM_EVENT_MemberJoined.
- **UserLeftRoom**: fire MemberLeft. The room cache drops the member.
- **RoomDestroyed**: stop signaling for that room and fire RoomDestroyed.
- **SignalingHelper**: `send_information_packets` (section 5.3).

---

## 4. Encoding the payloads without a library (proto3)

### 4.1 Why hand-written

The schema is small, every message is proto3, and only two wire types appear. Libraries are heavier than needed:

- The protobuf runtime (`libprotobuf-lite`) is not header-only.
- `nanopb` (zlib license) needs a code generator.
- `protozero` (BSD-2, header-only, by Mapbox) would also work.

A 150-line encoder/decoder in `u3_online.cpp` is the smallest option. Recommendation: hand-roll it.

### 4.2 Wire format

Each field is `key` then `value`, with `key = (field_number << 3) | wire_type` encoded as a varint.

| Wire type | Meaning | Used for |
|---|---|---|
| 0 | varint | `uint32`, `uint64`, `int32`, `bool` |
| 2 | length-delimited: varint length + bytes | `string`, `bytes`, sub-messages, packed repeated scalars |
| 1 / 5 | 64-bit / 32-bit fixed | **never used here**; skip if seen |

Rules:

- **Varint:** 7 bits per byte, low group first, high bit set on every byte except the last. A negative `int32` is
  sign-extended to 64 bits, giving 10 bytes. In practice `option` / `pcId` are non-negative.
- **Defaults are omitted (proto3).** A zero number, `false`, an empty string/bytes or an empty repeated field is not
  written, and the decoder must treat a missing field as 0/empty.
- **Sub-message presence matters.** The `uint8` / `uint16` wrapper types are messages `{ uint32 value = 1; }`, and the
  server rejects a *missing* wrapper with fatal Malformed when it calls `get_verified()` on it. Required wrappers:
  - CreateJoinRoomRequest.teamId, JoinRoomRequest.teamId
  - SendRoomMessageRequest.castType and .option
  - GetRoomMemberDataInternalRequest.memberId
  - SetRoomMemberDataInternalRequest.memberId and .teamId
  - every BinAttr.id and IntAttr.id
  - OptParam.type / .flag / .hubMemberId when OptParam is sent
  - IntSearchFilter/BinSearchFilter.searchOperator
  - RoomGroupPasswordConfig.groupId

  To send a wrapper whose value is 0, write the key with **length 0** (an empty sub-message); the decoder yields
  `Some(value = 0)`. For a non-zero value write `key, len, 0x08, varint(value)`. A value above 255 (uint8) or 65535
  (uint16) is fatal Malformed.
- **Repeated scalars** (`repeated uint64 roomIds`, `repeated uint64 passwordSlotMask`) are **packed** in proto3: one
  wire-type-2 field whose bytes are the concatenated varints. Encode packed, and decode both packed and unpacked forms.
  Repeated messages are written as one field occurrence per element.
- **Unknown fields:** skip them by wire type (0: read a varint; 2: read the length and skip it; 1: 8 bytes;
  5: 4 bytes). Field order on decode is arbitrary, and a non-repeated field that appears twice keeps the last value
  (for messages, merge).
- Strings are UTF-8 without a NUL. NpIds are plain ASCII.

### 4.3 Minimal C++ sketch

```cpp
struct PbOut { std::vector<uint8_t> b;
  void varint(uint64_t v){ while(v>=0x80){ b.push_back(uint8_t(v)|0x80); v>>=7; } b.push_back(uint8_t(v)); }
  void key(uint32_t f,uint32_t wt){ varint((uint64_t(f)<<3)|wt); }
  void u(uint32_t f,uint64_t v){ if(v){ key(f,0); varint(v);} }            // uint32/uint64/bool
  void i32(uint32_t f,int32_t v){ if(v){ key(f,0); varint(uint64_t(int64_t(v)));} }
  void bytes(uint32_t f,const void*p,size_t n){ if(n){ key(f,2); varint(n); auto c=(const uint8_t*)p; b.insert(b.end(),c,c+n);} }
  void msg(uint32_t f,const PbOut&m){ key(f,2); varint(m.b.size()); b.insert(b.end(),m.b.begin(),m.b.end()); } // always emitted
  void wrap(uint32_t f,uint32_t v){ PbOut m; m.u(1,v); msg(f,m); }        // uint8/uint16 wrapper (empty when 0)
  void packed_u64(uint32_t f,const std::vector<uint64_t>&v){ if(v.empty())return; PbOut m; for(auto x:v)m.varint(x); key(f,2); varint(m.b.size()); b.insert(b.end(),m.b.begin(),m.b.end()); }
};
struct PbIn { const uint8_t*p,*e; bool err=false;
  uint64_t varint(){ uint64_t r=0; for(int s=0;s<64;s+=7){ if(p>=e){err=true;return 0;} uint8_t c=*p++; r|=uint64_t(c&0x7f)<<s; if(!(c&0x80))return r; } err=true; return 0; }
  // next(): returns false at end; sets field, wt and either val (wt 0) or sub=[p,p+len) (wt 2); skips wt 1/5
};
```

Decoding loop: `while (p < e) { k = varint(); f = k >> 3; wt = k & 7; ... }`. Recurse into sub-messages with a new
`PbIn` over the length-delimited range. A wrapper's value is field 1 of its sub-message (default 0).

### 4.4 Worked example: a minimal mesh room

`CreateJoinRoomRequest { worldId=65537, maxSlot=10, teamId=0, sigOptParam{type=1, flag=0, hub=0} }`:

```
08 81 80 04        field 1 (worldId) varint 65537
18 0A              field 3 (maxSlot) varint 10
82 01 00           field 16 (teamId) len 0  -> uint8{value=0}
8A 01 08           field 17 (sigOptParam) len 8
   0A 02 08 01     .type        = uint8{1}
   12 00           .flag        = uint8{0}
   1A 00           .hubMemberId = uint16{0}
```

The packet body is `"NPWR00462_00"` + `u32 len=0x14` + those 20 bytes. Header: type 0, command 14, size 15+12+4+20.

### 4.5 Message reference (field number: name type)

Reply-side messages; request messages are in section 2. `u8w` / `u16w` mean the wrapper messages.

```
SignalingAddr            1 ip bytes(4|16)  2 port u16w
Matching2SignalingInfo   1 member_id u16w  2 addr SignalingAddr
MatchingSignalingInfo    1 npid string     2 addr SignalingAddr
BinAttr                  1 id u16w         2 data bytes
IntAttr                  1 id u16w         2 num uint32
BinAttrInternal          1 updateDate uint64  2 updateMemberId u16w  3 data BinAttr
RoomMemberBinAttrInternal 1 updateDate uint64 2 data BinAttr
OptParam                 1 type u8w (0 none,1 mesh,2 star)  2 flag u8w  3 hubMemberId u16w
GroupConfig              1 slotNum uint32  2 label bytes(8)  3 withPassword bool
RoomGroup                1 groupId u8w  2 withPassword bool  3 label bytes  4 slotNum uint32  5 curGroupMemberNum uint32
UserInfo                 1 npId string  2 onlineName string  3 avatarUrl string
RoomMemberDataInternal   1 userInfo  2 joinDate uint64  3 memberId uint32 (NOT a wrapper)  4 teamId u8w
                         5 roomGroup  6 natType u8w (always 2)  7 flagAttr uint32 (0x80000000 = owner)
                         8 repeated RoomMemberBinAttrInternal
RoomDataInternal         1 serverId u16w  2 worldId uint32  3 lobbyId uint64  4 roomId uint64  5 passwordSlotMask uint64
                         6 maxSlot uint32  7 repeated RoomMemberDataInternal memberList  8 ownerId u16w
                         9 repeated RoomGroup  10 flagAttr uint32  11 repeated BinAttrInternal roomBinAttrInternal
RoomDataExternal         1 serverId u16w  2 worldId uint32  3 publicSlotNum u16w  4 privateSlotNum u16w  5 lobbyId uint64
                         6 roomId uint64  7 openPublicSlotNum u16w  8 maxSlot u16w  9 openPrivateSlotNum u16w
                         10 curMemberNum u16w  11 passwordSlotMask uint64  12 owner UserInfo  13 repeated RoomGroup
                         14 flagAttr uint32  15 repeated IntAttr  16 repeated BinAttr searchable  17 repeated BinAttr external
RoomMemberUpdateInfo     1 roomMemberDataInternal  2 eventCause u8w  3 optData PresenceOptionData
PresenceOptionData       1 data bytes(16)  2 len uint32
```

Timestamps (`joinDate`, `updateDate`, GetNetworkTime) are PSN/CellRtcTick microseconds since 0001-01-01
(Unix µs + 62135596800×10^6).

---

## 5. RPCS3 P2P/signaling over UDP (crossplay with RPCS3)

### 5.1 One UDP socket, port 3658, demultiplexed by "vport"

RPCS3 binds a single UDP socket on **3658** (SCE_NP_PORT). It is dual-stack when IPv6 is available, and UPnP-maps it.
Signaling, the RPCN UDP pings and all game DGRAM_P2P / STREAM_P2P traffic use this socket. Each datagram starts with a
**little-endian u16 destination vport**:

| Prefix | Meaning |
|---|---|
| `u16 vport=0, u8 subset=0` + data | message from the RPCN UDP server (address discovery) |
| `u16 vport=0, u8 subset=1` + 72-byte signaling packet | signaling (5.3) |
| `u16 dst_vport, u16 src_vport, u16 flags` + payload, flags = 1 (P2P) | game datagram for a `SYS_NET_SOCK_DGRAM_P2P` socket bound to dst_vport |
| same 6 bytes with flags = 2 (P2PS) + `p2ps_encapsulated_tcp` header (big endian: `u32 sig, u32 len, u64 seq, u64 ack, u16 src_port, u16 dst_port, u16 checksum, u8 flags`; 31 bytes of fields, sizeof 32 with alignment padding; verify against `lv2_socket_p2ps.cpp` before use) + data | RPCS3's emulated stream P2P sockets (see `lv2_socket_p2ps.*`) |

A native PC peer must use the **same framing** toward RPCS3, and must send its game packets from the same socket and
port that it advertised via RPCN. Otherwise the NAT mapping RPCN reported will not match.

Another trap: when two peers share a public IPv4 address, RPCN hands out `LAN IPv4:3658` with the port hard-coded
(2.16 and 2.4). **The PC client must therefore bind UDP 3658 on the LAN interface.** Otherwise LAN/same-NAT
crossplay breaks.

### 5.2 Telling RPCN the public address (UDP server on port 3657, same host as RPCN)

- Ping (client → server, 13 bytes, sent **from the 3658 socket**, no vport prefix):
  `u8 1` + `s64 user_id (LE, from the Login reply)` + `u8 local_ipv4[4]` (LAN address in network order, from
  `getsockname()` on the RPCN TCP socket).
- Pong (server → client, to the ping's source, with the vport-0/subset-0 prefix):
  - IPv4: `00 00 00` + `ip[4]` + `u16 port (BE)` (9 bytes total).
  - IPv6: `00 00 00` + `ip[16]` + `u16 port (BE)` (21 bytes total).
- RPCS3 pings every 5 s once a pong has arrived, and every 500 ms until the first pong. This runs on IPv4, and also
  on IPv6 when supported. It is the only keepalive for the NAT mapping toward RPCN.
- The server records the packet's source address and port as the user's `addr_p2p` (IPv4 and/or IPv6) plus the
  `local_addr`. Rooms copy this at create/join time. **Ping before CreateRoom/JoinRoom**, otherwise the server logs
  "with no signaling info" and peers get 0.0.0.0:0.
- The user id is the `u64` already parsed from the Login reply in `u3_online.cpp`. Through the relay, the game process
  needs it too, or the launcher can do the pinging.

### 5.3 Signaling packet (subset 1)

The datagram is `00 00 01` + this 72-byte struct (`signaling_handler.h`, SIGNALING_VERSION 3):

| Off | Size | Field | Encoding |
|---|---|---|---|
| 0 | 4 | signature | `"SIGN"` (big endian 0x5349474E) |
| 4 | 4 | version | LE u32 = 3 (other versions are rejected) |
| 8 | 8 | timestamp_sender | LE u64, sender's steady-clock µs |
| 16 | 8 | timestamp_receiver | LE u64 |
| 24 | 4 | command | LE u32: 0 PING, 1 PONG, 2 CONNECT, 3 CONNECT_ACK, 4 CONFIRM, 5 FINISHED, 6 FINISHED_ACK, 7 INFO |
| 28 | 4 | sent_addr | IPv4 the packet was sent **to**, network-order bytes |
| 32 | 2 | sent_port | LE u16, port it was sent to |
| 34 | 36 | npid | **sender's** SceNpId: `char handle[16]` + `u8 term=0` + `u8 dummy[3]=0` + `opt[8]` + `reserved[8]` |
| 70 | 2 | padding | 0 (struct alignment 8; receivers require exactly 72 bytes) |

The NpId handle may contain only `[A-Za-z0-9_-]` or NUL, and term and dummy must be 0. Otherwise the packet is dropped.

State machine (per peer, keyed by NpId):

| Received | Response | Effect |
|---|---|---|
| CONNECT | send CONNECT_ACK (echo ts_sender, set ts_receiver = now), repeat every 200 ms until CONFIRM | unknown peers are created on the fly; peer address = packet source |
| CONNECT_ACK | send CONFIRM (echo ts_receiver), once | RTT from ts_sender; mapped address = `sent_addr/sent_port` (how the peer sees us); status → ACTIVE (`SCE_NP_SIGNALING_EVENT_ESTABLISHED` / Matching2 `Established`); start pinging |
| CONFIRM | none | RTT from ts_receiver; mapped address set; extended "peer activated" (`EXT_PEER_ACTIVATED`, plus `EXT_MUTUAL_ACTIVATED` if we are ACTIVE); start pinging |
| PING | PONG (echo ts_sender) | |
| PONG | none | RTT update; next PING in 10 s |
| INFO | none | updates the peer address only (hole-punch helper) |
| FINISHED | FINISHED_ACK | status INACTIVE (`DEAD`, `TERMINATED_BY_PEER`) |
| FINISHED_ACK | none | INACTIVE (`TERMINATED_BY_MYSELF`) |

Timers:

- CONNECT repeats every 200 ms until CONNECT_ACK.
- PING repeats every 500 ms until a PONG, then every 10 s.
- FINISHED repeats every 500 ms.
- INFO is sent 10 extra times, 200 ms apart.
- If nothing is received from a peer for 60 s, the connection is DEAD with `SCE_NP_SIGNALING_ERROR_TIMEOUT`.

Packets from an unknown NpId are ignored unless they are CONNECT or INFO (or FINISHED, which is acknowledged).

### 5.4 How two peers find each other

**Matching2 room path** (only when the room's OptParam requests mesh or star signaling and flag bit 0 is clear):

1. The joiner gets `JoinRoomResponse.signaling_data`, which lists each existing member's address for the joiner
   (LAN:3658 when both share a public IPv4, IPv6 when both have it, else public IPv4:port).
2. Each existing member gets UserJoinedRoom with `signaling` = the joiner's address, chosen the same way.
3. **Both sides send CONNECT at the same time.** The simultaneous outbound packets open both NATs (UDP hole punching).

**sceNpSignaling v1 path (NpId)**, which U2 most likely uses:

1. A calls ActivateConnection(npid B) → RequestSignalingInfos(B).
2. The reply gives B's address, and A starts sending CONNECT.
3. Meanwhile RPCN sends SignalingHelper(A's address) to B. B sends 10 INFO packets to A to open B's NAT, and answers
   A's CONNECT with CONNECT_ACK. Only A's side is "activated" until B also activates (the extended events report
   mutual activation).

`sceNpSignalingGetConnectionInfo` on RPCS3 returns PEER_ADDRESS = the address packets come from and MAPPED_ADDRESS =
`sent_addr/port` from the peer's ACK/CONFIRM. RTT is averaged over the last 6 samples.

**IPv6 note.** RPCS3 represents IPv6 peers as fake IPv4 values from a translator (`register_ip`). A PC client that
supports only IPv4 can ignore 16-byte addresses, but then it must not ping RPCN over IPv6: RPCN only returns IPv6 when
*both* sides registered IPv6.

---

## 6. Game-specific notes for Uncharted 2 (NPUA80698)

**Imports.** NIDs were read from `NPUA80698/USRDIR/EBOOT.elf` (`.lib.stub` table) and named by hashing RPCS3's
function names. The full sceNp2 list:

- Context and setup: `sceNp2Init`, `sceNp2Term`, `sceNpMatching2Init2`, `sceNpMatching2Term2`,
  `sceNpMatching2CreateContext`, `sceNpMatching2DestroyContext`, `sceNpMatching2ContextStartAsync`,
  `sceNpMatching2ContextStop`, `sceNpMatching2AbortContextStart`, `sceNpMatching2SetDefaultRequestOptParam`,
  `sceNpMatching2RegisterContextCallback`, `sceNpMatching2RegisterRoomEventCallback`,
  `sceNpMatching2RegisterRoomMessageCallback`, `sceNpMatching2GetEventData`, `sceNpMatching2ClearEventData`
- Server and world: `sceNpMatching2GetServerIdListLocal` (12), `sceNpMatching2GetServerInfo` (local),
  `sceNpMatching2CreateServerContext` / `DeleteServerContext` (local), `sceNpMatching2GetWorldInfoList` (13)
- Rooms: `sceNpMatching2CreateJoinRoom` (14), `sceNpMatching2JoinRoom` (15), `sceNpMatching2LeaveRoom` (16),
  `sceNpMatching2SearchRoom` (17), `sceNpMatching2SetRoomDataExternal` (19), `sceNpMatching2SetRoomDataInternal` (21),
  `sceNpMatching2SetRoomMemberDataInternal` (23), `sceNpMatching2GetRoomMemberDataExternalList` (62),
  `sceNpMatching2SignalingGetPingInfo` (25)
- No RPCN command: `sceNpMatching2GrantRoomOwner`, `sceNpMatching2KickoutRoomMember`

Also imported:

- **sceNp signaling v1:** CreateCtx, DestroyCtx, AddExtendedHandler, ActivateConnection (27),
  TerminateConnection, GetConnectionStatus, GetConnectionInfo, GetConnectionFromNpId, GetPeerNetInfo,
  GetPeerNetInfoResult.
- **Other sceNp:** sceNpBasic (friends, presence, messages/invites, players history), sceNpManagerRequestTicket2
  (28), sceNpScore, sceNpLookup, cellNetCtlGetNatInfo, sceNpUtilBandwidthTest*.

**Not imported:** GetRoomDataInternal, GetRoomDataExternalList, GetRoomMemberDataInternal, SendRoomMessage,
SetUserInfo, RegisterSignalingCallback, GetLobbyInfoList.

**Communication id.** The EBOOT holds three ids, each written as `SceNpCommunicationId` (`"NPWRxxxxx\0"` + num 0 +
pad), so the string form is `..._00`:

| Id | Notes |
|---|---|
| `NPWR00462` | Same as `TROPDIR/NPWR00462_00` (trophies). Followed by passphrase/signature-sized blobs. |
| `NPWR00795` | Starts exactly 300 bytes later (= 12 + 128 + 160: id + passphrase + signature). |
| `NPWR00449` | In a different data area. |

Which one U2 passes to `sceNpMatching2CreateContext` is **not verified**. RPCS3 logs it as
`sceNpMatching2CreateContext(... commId=*0x...(NPWRxxxxx) ...)` at warning level, so one U2 boot to the online menu on
RPCS3 settles it. Disassembling the CreateContext call site also works. All RPCN Matching2 state (servers, worlds,
rooms, room-id counter) is keyed by this com id, so the PC build must use exactly the same one to see RPCS3 rooms.

Server and world ids:

- Worlds **are per communication id**. `servers.cfg` (public repo) has no Uncharted entries, so with CreateMissing
  the first GetServerList creates **server 1** and the first GetWorldList(1) creates **world 65537**. These are
  in-memory (`GameInfos`, since 1.12.0) and stable for the server process's lifetime.
- Lobbies only exist if configured. Use worldId 65537, lobbyId 0.

Room ids:

- `u64`, from a **per-com-id counter starting at 1** that only increments (not reset when rooms die; reset on server
  restart).
- Room ids are not unique across com ids, so always pair them with the com id.

Member ids:

- `u16 = (slot << 4) | counter`. Slot is 1-based (1..maxSlot) and the counter is a per-room 4-bit value that
  increments on each join.
- The creator is slot 1, so the first creator is **0x10 (16)**.
- On the wire, `RoomMemberDataInternal.memberId` is a plain uint32; elsewhere member ids are uint16 wrappers.

Other server-side behaviour:

- `natType` is always reported as 2.
- PingRoomOwner rtt is always 20 ms.
- Search returns at most 20 rooms per page.

**Relay impact (u3_online.cpp abi 4).** Matching2 traffic from the game through the relay just works with the existing
id remap. Notifications 0..4, 9 and 12 must reach the game, which the relay already forwards. Watch three things:

1. Fatal errors (InvalidInput/Malformed/DbFail) **close the launcher's session**. Validate in the relay or the game:
   world from GetWorldList, wrappers present, 8-byte passwords and labels, cast type 1..3.
2. Send **ResetState (7)** when the game link closes, so stale rooms are left.
3. The **UDP ping (5.2)** must come from the game's 3658 socket, so the game side needs the Login `user_id`. The relay
   already replays the Login reply to the game, which carries it.
