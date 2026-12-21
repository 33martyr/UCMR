// np_matching2.h - sceNpMatching2 (rooms) over RPCN's Matching2 commands, for Uncharted 2 GOTY (NPUA80698): the SDK
// values and structure layouts the module writes, and the pure parts (request bodies, reply / notification parsers,
// event data) that the host tests check byte by byte.
//
// Sources (ours): online-source/RPCN-MATCHING2.md (commands 12..26 and 62, notifications 0..4 and 9, proto3 bodies),
// online-source/u2_online.cpp (our PC client of the same commands), u2mp/docs/PORT-MATCHMAKING.md (what U2 asks for
// and reads: events, request structures, the callbacks). SDK structure layouts and values are from the public
// interface (sceNp2.h of the PS3 SDK): every game structure is big-endian with 32-bit pointers, written byte by byte.
#pragma once
#include "rt.h"

namespace m2 {

// ------------------------------------------------------------------------------------------ SDK values
enum : uint16_t {
    // context events (SceNpMatching2ContextCallback)
    CTX_EV_START_OVER = 0x6f01, CTX_EV_START = 0x6f02, CTX_EV_STOP = 0x6f03,
    // request events (SceNpMatching2RequestCallback); U2 checks 1, 2, 4, 9, 0xa, 0x101..0x106, 0x109, 0xe01
    REQ_GET_SERVER_INFO = 0x0001, REQ_GET_WORLD_INFO_LIST = 0x0002, REQ_GET_ROOM_MEMBER_DATA_EXTERNAL_LIST = 0x0003,
    REQ_SET_ROOM_DATA_EXTERNAL = 0x0004, REQ_CREATE_SERVER_CONTEXT = 0x0009, REQ_DELETE_SERVER_CONTEXT = 0x000a,
    REQ_CREATE_JOIN_ROOM = 0x0101, REQ_JOIN_ROOM = 0x0102, REQ_LEAVE_ROOM = 0x0103, REQ_GRANT_ROOM_OWNER = 0x0104,
    REQ_KICKOUT_ROOM_MEMBER = 0x0105, REQ_SEARCH_ROOM = 0x0106, REQ_SET_ROOM_DATA_INTERNAL = 0x0109,
    REQ_SET_ROOM_MEMBER_DATA_INTERNAL = 0x010b, REQ_SIGNALING_GET_PING_INFO = 0x0e01,
    // room events (SceNpMatching2RoomEventCallback)
    ROOM_EV_MEMBER_JOINED = 0x1101, ROOM_EV_MEMBER_LEFT = 0x1102, ROOM_EV_KICKEDOUT = 0x1103,
    ROOM_EV_ROOM_DESTROYED = 0x1104, ROOM_EV_ROOM_OWNER_CHANGED = 0x1105, ROOM_EV_UPDATED_ROOM_DATA_INTERNAL = 0x1106,
    ROOM_EV_UPDATED_ROOM_MEMBER_DATA_INTERNAL = 0x1107,
    // room message events (SceNpMatching2RoomMessageCallback)
    ROOM_MSG_EV_MESSAGE = 0x2102,
};
// SceNpMatching2EventCause
enum : uint8_t { CAUSE_LEAVE_ACTION = 1, CAUSE_GRANT_OWNER_ACTION = 3, CAUSE_CONTEXT_ERROR = 10, CAUSE_CONTEXT_ACTION = 11 };
// CreateContext option bits; server status
enum : uint32_t { OPT_ONLINE_NAME = 1, OPT_AVATAR_URL = 2, SERVER_STATUS_AVAILABLE = 1 };
// Results. Client errors 0x800223xx, server errors 0x80022bxx (the RPCN -> SCE pairs of RPCN-MATCHING2.md 2.0).
enum : uint32_t {
    ERR_ALREADY_INITIALIZED = 0x80022302, ERR_NOT_INITIALIZED = 0x80022303, ERR_CONTEXT_MAX = 0x80022304,
    ERR_CONTEXT_NOT_FOUND = 0x80022306, ERR_CONTEXT_ALREADY_STARTED = 0x80022307, ERR_CONTEXT_NOT_STARTED = 0x80022308,
    ERR_SERVER_NOT_FOUND = 0x80022309, ERR_INVALID_ARGUMENT = 0x8002230a, ERR_INVALID_ATTRIBUTE_ID = 0x80022311,
    ERR_INVALID_MAX_SLOT = 0x80022314, ERR_INSUFFICIENT_BUFFER = 0x8002231b, ERR_REQUEST_QUEUE_FULL = 0x8002231f,
    ERR_ABORTED = 0x8002232f, ERR_ROOM_NOT_FOUND = 0x80022335, ERR_EVENT_DATA_NOT_FOUND = 0x80022339,
    ERR_KEEPALIVE_TIMEOUT = 0x8002233a, ERR_TIMEDOUT = 0x8002233c, ERR_INVALID_ATTRIBUTE_SIZE = 0x8002233e,
    SRV_SERVICE_UNAVAILABLE = 0x80022b02, SRV_FORBIDDEN = 0x80022b07, SRV_NO_SUCH_ROOM = 0x80022b13,
    SRV_PASSWORD_MISMATCH = 0x80022b17, SRV_ROOM_FULL = 0x80022b19, SRV_GROUP_FULL = 0x80022b1b,
    SRV_NO_SUCH_USER = 0x80022b1c, SRV_NO_JOIN_GROUP_LABEL = 0x80022b29, SRV_NO_SUCH_GROUP = 0x80022b2a,
    SRV_NO_PASSWORD = 0x80022b2b, SRV_MAX_OVER_SLOT_GROUP = 0x80022b2c, SRV_ALREADY_JOINED = 0x80022b30,
};
// Attribute ids (SCE_NP_MATCHING2_*_ATTR_*)
enum : uint16_t {
    ATTR_SEARCHABLE_INT_FIRST = 0x4c, ATTR_SEARCHABLE_INT_LAST = 0x53, ATTR_SEARCHABLE_BIN = 0x54,
    ATTR_BIN_EXTERNAL_1 = 0x55, ATTR_BIN_EXTERNAL_2 = 0x56, ATTR_BIN_INTERNAL_1 = 0x57, ATTR_BIN_INTERNAL_2 = 0x58,
    ATTR_MEMBER_BIN_INTERNAL = 0x59,
};

// ------------------------------------------------------------------------------------------ SDK structure layouts
// Byte offsets; "*" = a 32-bit pointer, u64 fields are 8-aligned.
enum : uint32_t {
    // SceNpCommunicationId (12): char data[9] ("NPWR00462"), char term, u8 num, char dummy
    COMID_NUM = 10,
    // SceNpMatching2RequestOptParam (16): +0 cbFunc*, +4 cbFuncArg*, +8 u32 timeout (us), +12 u16 appReqId
    OPT_CB = 0, OPT_ARG = 4, OPT_TIMEOUT = 8,
    // SceNpMatching2BinAttr (12): +0 u16 id, +4 u8 *ptr, +8 u32 size;  SceNpMatching2IntAttr (8): +0 u16 id, +4 u32 num
    BIN_ID = 0, BIN_PTR = 4, BIN_SIZE_ = 8, BIN_SIZE = 12, INT_ID = 0, INT_NUM = 4, INT_SIZE = 8,
    // SceNpMatching2PresenceOptionData (20): u8 data[16], +16 u32 len
    PRESENCE_LEN = 16, PRESENCE_SIZE = 20,
    // SceNpUserInfo2 (44): +0 SceNpId npId (36), +36 SceNpOnlineName *onlineName, +40 SceNpAvatarUrl *avatarUrl
    UI2_NPID = 0, UI2_ONLINE_NAME = 36, UI2_AVATAR_URL = 40, UI2_SIZE = 44,
    ONLINE_NAME_BYTES = 52,   // SceNpOnlineName: char data[48], char term, char padding[3]
    AVATAR_URL_BYTES = 128,   // SceNpAvatarUrl: char data[127], char term
    // SceNpMatching2RoomGroup (20): +0 u8 groupId, +1 bool withPassword, +2 bool withLabel, +4 u8 label[8],
    // +12 u32 slotNum, +16 u32 curGroupMemberNum
    GRP_ID = 0, GRP_WITH_PASSWORD = 1, GRP_WITH_LABEL = 2, GRP_LABEL = 4, GRP_SLOT_NUM = 12, GRP_CUR = 16, GRP_SIZE = 20,
    // SceNpMatching2RoomBinAttrInternal (24): +0 u64 updateDate, +8 u16 updateMemberId, +12 BinAttr data
    RBI_DATE = 0, RBI_MEMBER = 8, RBI_DATA = 12, RBI_SIZE = 24,
    // SceNpMatching2RoomMemberBinAttrInternal (24): +0 u64 updateDate, +8 BinAttr data, 4 bytes padding
    MBI_DATE = 0, MBI_DATA = 8, MBI_SIZE = 24,
    // SceNpMatching2RoomMemberDataInternal (80): +0 next*, +4 SceNpUserInfo2 userInfo, +48 u64 joinDate,
    // +56 u16 memberId, +58 u8 teamId, +60 roomGroup*, +64 u8 natType, +68 u32 flagAttr,
    // +72 roomMemberBinAttrInternal*, +76 u32 roomMemberBinAttrInternalNum
    MDI_NEXT = 0, MDI_USER = 4, MDI_JOIN_DATE = 48, MDI_MEMBER_ID = 56, MDI_TEAM_ID = 58, MDI_GROUP = 60,
    MDI_NAT_TYPE = 64, MDI_FLAG_ATTR = 68, MDI_BIN = 72, MDI_BIN_NUM = 76, MDI_SIZE = 80,
    // SceNpMatching2RoomDataInternal (72): +0 u16 serverId, +4 u32 worldId, +8 u64 lobbyId, +16 u64 roomId,
    // +24 u64 passwordSlotMask, +32 u32 maxSlot, +36 memberList {members*, u32 membersNum, me*, owner*},
    // +52 roomGroup*, +56 u32 roomGroupNum, +60 u32 flagAttr, +64 roomBinAttrInternal*, +68 u32 num
    RDI_SERVER_ID = 0, RDI_WORLD_ID = 4, RDI_LOBBY_ID = 8, RDI_ROOM_ID = 16, RDI_PASSWORD_SLOT_MASK = 24,
    RDI_MAX_SLOT = 32, RDI_MEMBERS = 36, RDI_MEMBERS_NUM = 40, RDI_ME = 44, RDI_OWNER = 48, RDI_GROUP = 52,
    RDI_GROUP_NUM = 56, RDI_FLAG_ATTR = 60, RDI_BIN = 64, RDI_BIN_NUM = 68, RDI_SIZE = 72,
    // SceNpMatching2RoomDataExternal (88): +0 next*, +4 u16 serverId, +8 u32 worldId, +12 u16 publicSlotNum,
    // +14 u16 privateSlotNum, +16 u64 lobbyId, +24 u64 roomId, +32 u16 openPublicSlotNum, +34 u16 maxSlot,
    // +36 u16 openPrivateSlotNum, +38 u16 curMemberNum, +40 u64 passwordSlotMask, +48 owner (SceNpUserInfo2*),
    // +52 roomGroup*, +56 u32 roomGroupNum, +60 u32 flagAttr, +64 searchable IntAttr*, +68 num,
    // +72 searchable BinAttr*, +76 num, +80 BinAttr external*, +84 num
    RDE_NEXT = 0, RDE_SERVER_ID = 4, RDE_WORLD_ID = 8, RDE_PUBLIC_SLOTS = 12, RDE_PRIVATE_SLOTS = 14,
    RDE_LOBBY_ID = 16, RDE_ROOM_ID = 24, RDE_OPEN_PUBLIC_SLOTS = 32, RDE_MAX_SLOT = 34, RDE_OPEN_PRIVATE_SLOTS = 36,
    RDE_CUR_MEMBERS = 38, RDE_PASSWORD_SLOT_MASK = 40, RDE_OWNER = 48, RDE_GROUP = 52, RDE_GROUP_NUM = 56,
    RDE_FLAG_ATTR = 60, RDE_INT = 64, RDE_INT_NUM = 68, RDE_SBIN = 72, RDE_SBIN_NUM = 76, RDE_BIN = 80,
    RDE_BIN_NUM = 84, RDE_SIZE = 88,
    // SceNpMatching2RoomMemberDataExternal (64): +0 next*, +4 SceNpUserInfo2, +48 u64 joinDate, +56 u8 role
    MDE_NEXT = 0, MDE_USER = 4, MDE_JOIN_DATE = 48, MDE_ROLE = 56, MDE_SIZE = 64,
    // SceNpMatching2World (60): +0 worldId, +4 numOfLobby, +8 maxNumOfTotalLobbyMember, +12 curNumOfTotalLobbyMember,
    // +16 curNumOfRoom, +20 curNumOfTotalRoomMember, +24 bool withEntitlementId, +25 SceNpEntitlementId (32), pad 3
    WORLD_ID = 0, WORLD_SIZE = 60,
    // responses
    SERVER_INFO_SIZE = 4,         // GetServerInfoResponse {SceNpMatching2Server {u16 serverId, u8 status, pad}}
    WORLD_LIST_SIZE = 8,          // GetWorldInfoListResponse {world*, u32 worldNum}
    JOIN_ROOM_SIZE = 4,           // CreateJoinRoomResponse / JoinRoomResponse {roomDataInternal*}
    LEAVE_ROOM_SIZE = 8,          // LeaveRoomResponse {u64 roomId}
    SEARCH_ROOM_SIZE = 16,        // SearchRoomResponse {Range {u32 startIndex, u32 total, u32 size}, roomDataExternal*}
    MEMBER_EXT_LIST_SIZE = 8,     // GetRoomMemberDataExternalListResponse {first*, u32 num}
    PING_INFO_SIZE = 40,          // SignalingGetPingInfoResponse {u16 serverId, +4 worldId, +8 u64 roomId, +16 rtt, 20 reserved}
    // room events
    MUI_MEMBER = 0, MUI_CAUSE = 4, MUI_OPT = 8, MUI_SIZE = 28,   // RoomMemberUpdateInfo {member*, cause, optData}
    RUI_CAUSE = 0, RUI_ERROR = 4, RUI_OPT = 8, RUI_SIZE = 28,    // RoomUpdateInfo {cause, s32 errorCode, optData}
    // RoomOwnerUpdateInfo (32): +0 u16 prevOwner, +2 u16 newOwner, +4 cause, +8 roomPassword*, +12 optData
    OUI_PREV = 0, OUI_NEW = 2, OUI_CAUSE = 4, OUI_SIZE = 32,
    // RoomDataInternalUpdateInfo (36): +0 newRoomDataInternal*, +4 newFlagAttr*, +8 prevFlagAttr*,
    // +12 newRoomPasswordSlotMask*, +16 prevRoomPasswordSlotMask*, +20 newRoomGroup**, +24 u32 num,
    // +28 newRoomBinAttrInternal** (pointers to the changed entries), +32 u32 num
    RDU_ROOM = 0, RDU_NEW_FLAG = 4, RDU_PREV_FLAG = 8, RDU_NEW_MASK = 12, RDU_PREV_MASK = 16, RDU_GROUP = 20,
    RDU_GROUP_NUM = 24, RDU_BIN = 28, RDU_BIN_NUM = 32, RDU_SIZE = 36,
    // RoomMemberDataInternalUpdateInfo (24): +0 newRoomMemberDataInternal*, +4 newFlagAttr*, +8 prevFlagAttr*,
    // +12 newTeamId*, +16 newRoomMemberBinAttrInternal** (changed entries), +20 u32 num
    MDU_MEMBER = 0, MDU_NEW_FLAG = 4, MDU_PREV_FLAG = 8, MDU_NEW_TEAM = 12, MDU_BIN = 16, MDU_BIN_NUM = 20, MDU_SIZE = 24,
    // RoomMessageInfo (20): +0 bool filtered, +1 u8 castType, +4 dst*, +8 srcMember (SceNpUserInfo2*), +12 msg*,
    // +16 u32 msgLen. dst: RoomMessageDestination (8), a union: u16 unicastTarget / {u16 *memberId, u32 memberIdNum} /
    // u8 multicastTargetTeamId; no dst for a broadcast
    MSG_FILTERED = 0, MSG_CAST = 1, MSG_DST = 4, MSG_SRC = 8, MSG_DATA = 12, MSG_LEN = 16, MSG_SIZE = 20,
    DST_TARGET = 0, DST_NUM = 4, DST_SIZE = 8,
};
// Request structures the game passes (offsets of the fields we read)
enum : uint32_t {
    // SceNpMatching2CreateJoinRoomRequest (112)
    CJR_WORLD_ID = 0, CJR_LOBBY_ID = 8, CJR_MAX_SLOT = 16, CJR_FLAG_ATTR = 20, CJR_BIN_INTERNAL = 24,
    CJR_BIN_INTERNAL_NUM = 28, CJR_SINT = 32, CJR_SINT_NUM = 36, CJR_SBIN = 40, CJR_SBIN_NUM = 44, CJR_BIN_EXTERNAL = 48,
    CJR_BIN_EXTERNAL_NUM = 52, CJR_PASSWORD = 56, CJR_GROUP_CONFIG = 60, CJR_GROUP_CONFIG_NUM = 64,
    CJR_PASSWORD_SLOT_MASK = 68, CJR_ALLOWED = 72, CJR_ALLOWED_NUM = 76, CJR_BLOCKED = 80, CJR_BLOCKED_NUM = 84,
    CJR_GROUP_LABEL = 88, CJR_MEMBER_BIN = 92, CJR_MEMBER_BIN_NUM = 96, CJR_TEAM_ID = 100, CJR_SIG_OPT = 104,
    // SceNpMatching2RoomGroupConfig (16): +0 u32 slotNum, +4 bool withLabel, +5 label[8], +13 bool withPassword
    GCF_SLOT_NUM = 0, GCF_WITH_LABEL = 4, GCF_LABEL = 5, GCF_WITH_PASSWORD = 13, GCF_SIZE = 16,
    // SceNpMatching2SignalingOptParam (8): +0 u8 type, +1 u8 flag, +2 u16 hubMemberId
    SOP_TYPE = 0, SOP_FLAG = 1, SOP_HUB = 2,
    // SceNpMatching2JoinRoomRequest (48): +0 u64 roomId, +8 password*, +12 groupLabel*, +16 memberBin*, +20 num,
    // +24 optData (20), +44 u8 teamId
    JR_ROOM_ID = 0, JR_PASSWORD = 8, JR_GROUP_LABEL = 12, JR_MEMBER_BIN = 16, JR_MEMBER_BIN_NUM = 20, JR_OPT = 24,
    JR_TEAM_ID = 44,
    // SceNpMatching2LeaveRoomRequest (32): +0 u64 roomId, +8 optData
    LR_ROOM_ID = 0, LR_OPT = 8,
    // SceNpMatching2SearchRoomRequest (56): +0 s32 option, +4 worldId, +8 u64 lobbyId, +16 rangeFilter {u32
    // startIndex, u32 max}, +24 flagFilter, +28 flagAttr, +32 intFilter*, +36 num, +40 binFilter*, +44 num,
    // +48 attrId (u16 array)*, +52 num
    SR_OPTION = 0, SR_WORLD_ID = 4, SR_LOBBY_ID = 8, SR_START = 16, SR_MAX = 20, SR_FLAG_FILTER = 24, SR_FLAG_ATTR = 28,
    SR_INT_FILTER = 32, SR_INT_FILTER_NUM = 36, SR_BIN_FILTER = 40, SR_BIN_FILTER_NUM = 44, SR_ATTR = 48, SR_ATTR_NUM = 52,
    // SceNpMatching2IntSearchFilter (12): +0 u8 op, +4 IntAttr;  SceNpMatching2BinSearchFilter (16): +0 u8 op, +4 BinAttr
    ISF_OP = 0, ISF_ATTR = 4, ISF_SIZE = 12, BSF_OP = 0, BSF_ATTR = 4, BSF_SIZE = 16,
    // SceNpMatching2SetRoomDataExternalRequest (32): +0 u64 roomId, +8 sint*, +12 num, +16 sbin*, +20 num, +24 bin*, +28 num
    SRE_ROOM_ID = 0, SRE_SINT = 8, SRE_SINT_NUM = 12, SRE_SBIN = 16, SRE_SBIN_NUM = 20, SRE_BIN = 24, SRE_BIN_NUM = 28,
    // SceNpMatching2SetRoomDataInternalRequest (48): +0 u64 roomId, +8 flagFilter, +12 flagAttr, +16 bin*, +20 num,
    // +24 passwordConfig*, +28 num, +32 passwordSlotMask (u64*), +36 ownerPrivilegeRank (u16 array)*, +40 num
    SRI_ROOM_ID = 0, SRI_FLAG_FILTER = 8, SRI_FLAG_ATTR = 12, SRI_BIN = 16, SRI_BIN_NUM = 20, SRI_PW_CONFIG = 24,
    SRI_PW_CONFIG_NUM = 28, SRI_PASSWORD_SLOT_MASK = 32, SRI_OWNER_RANK = 36, SRI_OWNER_RANK_NUM = 40,
    // SceNpMatching2SetRoomMemberDataInternalRequest (32): +0 u64 roomId, +8 u16 memberId, +10 u8 teamId,
    // +16 flagFilter, +20 flagAttr, +24 bin*, +28 num
    SMI_ROOM_ID = 0, SMI_MEMBER_ID = 8, SMI_TEAM_ID = 10, SMI_BIN = 24, SMI_BIN_NUM = 28,
    // Grant / Kickout (32): +0 u64 roomId, +8 u16 member; GetRoomMemberDataExternalList / GetPingInfo: +0 u64 roomId
    ROOM_REQ_ROOM_ID = 0, ROOM_REQ_MEMBER = 8,
    // Get/CreateServerContext / DeleteServerContext / GetServerInfo / GetWorldInfoList: +0 u16 serverId
    SERVER_REQ_ID = 0,
};

// ------------------------------------------------------------------------------------------ pure parts (tests)
// "NPWR00462_00" from a SceNpCommunicationId; false if it is not [A-Z0-9]{9} + num 0..99 (RPCN closes the session on
// anything else).
bool com_id_text(const uint8_t *sdk, char out[13]);

// Request bodies from the game's request structure (a game address). The result comes from rt::alloc (*len set), or
// nullptr with *err = the SDK error for a refused argument. Shape A = com id + u32 LE length + proto3.
uint8_t *body_create_join_room(const char com[12], uint32_t req, uint32_t *len, int32_t *err);
uint8_t *body_join_room(const char com[12], uint32_t req, uint32_t *len, int32_t *err);
uint8_t *body_leave_room(const char com[12], uint64_t room, uint32_t opt_data, uint32_t *len);   // opt_data: game addr or 0
uint8_t *body_search_room(const char com[12], uint32_t req, uint32_t *len, int32_t *err);
uint8_t *body_set_room_data_external(const char com[12], uint32_t req, uint32_t *len, int32_t *err);
uint8_t *body_set_room_data_internal(const char com[12], uint32_t req, uint32_t *len, int32_t *err);
uint8_t *body_set_room_member_data_internal(const char com[12], uint32_t req, uint32_t *len, int32_t *err);
uint8_t *body_get_room_data_internal(const char com[12], uint64_t room, uint32_t *len);
// Shape B: com id + raw little-endian fields (GetServerList: none, GetWorldList: u16, PingRoomOwner /
// GetRoomMemberDataExternalList: u64)
uint8_t *body_raw(const char com[12], uint64_t value, uint32_t value_bytes, uint32_t *len);

// Event data: a block holding offsets where the SDK structures hold pointers, plus the list of those fields.
// GetEventData copies it to the game's buffer and adds the buffer address to each listed field.
struct Blob {
    uint8_t *data;
    uint32_t size;
    uint32_t *rel;
    uint32_t nrel;
};
void blob_free(Blob *b);
void blob_place(const Blob &b, uint8_t *dst, uint32_t dst_addr);

// What the builders need to know: our NP ID ("me" in member lists) and the context's option bits (online name /
// avatar URL included or not).
struct Who {
    const char *me;
    uint32_t option;
};
// Facts a room structure carries (for our room list).
struct RoomFacts {
    uint64_t room;
    uint16_t me, owner;
};
// Builders. pb = the proto3 message (after the error byte and the u32 length), raw = the raw reply after the error byte.
bool ev_server_info(uint16_t server, uint8_t status, Blob *out);
bool ev_world_list(const uint8_t *raw, uint32_t n, Blob *out);                          // u32 count + u32 ids (LE)
bool ev_join_room(const uint8_t *pb, uint32_t n, const Who &w, Blob *out, RoomFacts *f);  // Create/JoinRoomResponse
bool ev_leave_room(uint64_t room, Blob *out);
bool ev_search_room(const uint8_t *pb, uint32_t n, const Who &w, Blob *out);
bool ev_member_ext_list(const uint8_t *pb, uint32_t n, const Who &w, Blob *out);
bool ev_ping_info(const uint8_t *pb, uint32_t n, Blob *out);
// room events: RoomMemberUpdateInfo (joined / left; *member = its id), RoomUpdateInfo, the two update infos, a message
bool ev_member_update(const uint8_t *pb, uint32_t n, const Who &w, Blob *out, uint16_t *member);
bool ev_room_update(const uint8_t *pb, uint32_t n, Blob *out);
bool ev_room_data_internal_update(const uint8_t *pb, uint32_t n, const Who &w, Blob *out, RoomFacts *f);
bool ev_member_data_internal_update(const uint8_t *pb, uint32_t n, const Who &w, Blob *out);
bool ev_room_message(const uint8_t *pb, uint32_t n, const Who &w, Blob *out);
bool ev_owner_update(uint16_t prev, uint16_t now, uint8_t cause, Blob *out);
// The owner / our member id of a RoomDataInternal message.
bool room_facts(const uint8_t *pb, uint32_t n, const char *me, RoomFacts *f);
// A reply's "u32 LE length + proto3" part after the error byte.
bool reply_pb(const uint8_t *b, uint32_t n, const uint8_t **pb, uint32_t *pn);
// Notification body -> room id (all), source member (9), the proto3 message the event is built from (0: its
// update_info field; 1..4, 9: the whole message).
bool notify_split(uint16_t type, const uint8_t *b, uint32_t n, uint64_t *room, uint16_t *src, const uint8_t **pb,
                  uint32_t *pn);
// RPCN ErrorType of a reply -> SCE result.
int32_t server_error(uint16_t cmd, uint8_t rpcn_error);

// Test seam: where requests go (default: rpcn::request / rpcn::state).
void set_transport(bool (*send)(uint16_t cmd, uint8_t *body, uint32_t len, uint32_t cookie), int (*state)());

}  // namespace m2
