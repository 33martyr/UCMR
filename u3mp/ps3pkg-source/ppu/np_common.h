// np_common.h - what the NP replacement modules share: the account config, SceNp* structure helpers, SDK result
// codes, and the calls one module makes into another (all of them thread-safe unless noted).
//
// Structures in game memory are written byte by byte with rt's big-endian helpers (offsets from the PS3 SDK's
// public headers). Our NP IDs are the RPCN account names, built like RPCS3 builds them, so a peer's NP ID compares
// equal (sceNpUtilCmpNpId) whether it came from us, from RPCS3 or from the session server.
#pragma once
#include "rt.h"
#include "../../online-source/reloaded_server.h"

namespace np {

// ------------------------------------------------------------------------------------------ account (rpcn.cfg)
struct Cfg {
    char user[17];        // RPCN account name = NP ID handle (3..16 chars [A-Za-z0-9_-])
    char password[132];   // plain, or the 64-hex derived form RPCS3 stores
    char token[68];
    char host[64];        // RELOADED_SERVER_IP by default
    uint16_t port;        // 31313
    uint32_t ip;          // the address the maker resolved for host (ip=a.b.c.d), host order; 0 = none
    char region[3];       // "us", "gb", "jp"... (empty: from the title id)
    char dns[16];         // the community DNS server (a.b.c.d) the game's own lookups go to; empty = the console's
    bool account;         // user is a valid NP ID handle: the RPCN client signs in
    bool active;          // the layer replaces PSN (ps3net_start sets it with or without an account; cfg_parse: = account)
};
const Cfg &cfg();
void cfg_set(const Cfg &c);   // (ps3net_start, tests)
// Writes USRDIR/ucmr/rpcn.cfg (the R2 RPCN menu, and the client once it derived a typed password): the password only
// in the 64-hex derived form (a plain one is left out until the client has derived it). false when it cannot write.
bool cfg_save(const Cfg &c);
inline bool active() { return cfg().active; }
// "a.b.c.d" -> host-order IPv4; false for anything else.
bool parse_ipv4(const char *s, uint32_t *ip);
// Parses rpcn.cfg text (key=value lines; '#' comments). Sets account (and active) when user is a valid NP ID handle.
void cfg_parse(Cfg *out, const char *text, uint32_t len);

// ------------------------------------------------------------------------------------------ sizes (SDK)
enum : uint32_t {
    NPID_SIZE = 36,          // SceNpId: handle {char data[16]; char term; char dummy[3]}, u8 opt[8], u8 reserved[8]
    ONLINE_NAME_SIZE = 48,   // SceNpOnlineName {char data[48]}
    AVATAR_URL_SIZE = 128,   // SceNpAvatarUrl {char data[128]}
    USER_INFO_SIZE = 212,    // SceNpUserInfo {SceNpId userId; SceNpOnlineName name; SceNpAvatarUrl icon}
    MAX_MESSAGE = 512,       // SCE_NP_BASIC_MAX_MESSAGE_SIZE
};

// ------------------------------------------------------------------------------------------ result codes (SDK)
enum : uint32_t {
    // sceNp / sceNpManager
    NP_ERROR_NOT_INITIALIZED = 0x8002aa01,
    NP_ERROR_INVALID_ARGUMENT = 0x8002aa03,
    NP_ERROR_OUT_OF_MEMORY = 0x8002aa04,
    NP_ERROR_ID_NOT_FOUND = 0x8002aa06,
    NP_ERROR_INVALID_STATE = 0x8002aa0a,
    NP_ERROR_ABORTED = 0x8002aa0b,
    NP_ERROR_OFFLINE = 0x8002aa0c,
    NP_ERROR_TICKET_PARAM_NOT_FOUND = 0x8002aa11,
    // sceNpBasic
    BASIC_ERROR_INVALID_ARGUMENT = 0x8002a665,
    BASIC_ERROR_BAD_ID = 0x8002a666,
    BASIC_ERROR_NO_EVENT = 0x8002a66a,
    BASIC_ERROR_EXCEEDS_MAX = 0x8002a66b,
    BASIC_ERROR_NOT_REGISTERED = 0x8002a66d,
    BASIC_ERROR_BUSY = 0x8002a66f,
    BASIC_ERROR_CANCEL = 0x8002a671,
    BASIC_ERROR_INVALID_DATA_ID = 0x8002a673,
    BASIC_ERROR_SEND_FAILED = 0x8002a677,
    BASIC_ERROR_NOT_CONNECTED = 0x8002a678,
    // sceNpCommunity (lookup)
    COMMUNITY_ERROR_INVALID_ARGUMENT = 0x8002a104,
    COMMUNITY_ERROR_TOO_MANY_OBJECTS = 0x8002a107,
    COMMUNITY_ERROR_INVALID_ID = 0x8002a1a1,
    // sceNpSignaling
    SIG_ERROR_OUT_OF_MEMORY = 0x8002a803,
    SIG_ERROR_CTX_NOT_FOUND = 0x8002a805,
    SIG_ERROR_REQ_NOT_FOUND = 0x8002a807,
    SIG_ERROR_CONN_NOT_FOUND = 0x8002a80e,
    SIG_ERROR_TERMINATED_BY_PEER = 0x8002a810,
    SIG_ERROR_TIMEOUT = 0x8002a811,
    SIG_ERROR_CTX_MAX = 0x8002a812,
    SIG_ERROR_INVALID_ARGUMENT = 0x8002a815,
    SIG_ERROR_OWN_NP_ID = 0x8002a816,
    SIG_ERROR_TOO_MANY_CONN = 0x8002a817,
    SIG_ERROR_TERMINATED_BY_MYSELF = 0x8002a818,
};

// ------------------------------------------------------------------------------------------ helpers
// A valid NP ID handle: 3..16 characters of [A-Za-z0-9_-] (RPCN's account name rule).
bool npid_name_ok(const char *s);
// SceNpId as RPCS3 builds it: handle, NUL padding, opt zero, reserved[0] = 1.
void npid_write(uint8_t *dst, const char *name);
// Reads the handle of a SceNpId (stops at 16 or NUL); false when term/dummy are set or a character is invalid.
bool npid_read(const uint8_t *src, char out[17]);
// SceNpUserInfo: NP ID, online name (the account name when no other is known), empty avatar URL.
void user_info_write(uint8_t *dst, const char *npid, const char *online_name);
// Bounded string copy into game memory, NUL padded to cap.
void str_put(uint8_t *dst, uint32_t cap, const char *s);
// A game C string (bounded) into our buffer, always terminated.
void str_get(char *dst, uint32_t cap, uint32_t game_addr);
// A 32-bit result as the 64-bit register value the PS3 ABI expects (sign-extended), for rt::call.
inline uint64_t sx(int32_t v) { return (uint64_t)(int64_t)v; }
// Copies n bytes from game memory into ours (or back) - plain copies (bytes keep their order).
inline void from_game(void *dst, uint32_t a, uint32_t n) { rt::mem_copy(dst, rt::ptr(a), n); }
inline void to_game(uint32_t a, const void *src, uint32_t n) { rt::mem_copy(rt::ptr(a), src, n); }
// The communication id of the registered NP basic context as RPCN writes it ("NPWR01216_00", 12 chars), or
// the title's default when the game registered none yet.
void com_id(char out[13]);
// The title id prefix decides the default region (BCUS/BLUS/NPUA... "us", BCES/BLES/NPEA "gb", BCJS... "jp").
void region_code(char out[3]);

// ------------------------------------------------------------------------------------------ module entry points
// RPCN client -> modules (called on the RPCN thread)
void mgr_on_rpcn_state(int state, int error);                       // rpcn::State values
void mgr_on_ticket(int error, const uint8_t *ticket, uint32_t len);   // RequestTicket reply
void basic_on_login(const uint8_t *friends, uint32_t len);           // friend list section of the Login reply
void basic_on_notify(uint16_t type, const uint8_t *body, uint32_t len);   // 5,6,7,8,10,11
void basic_on_add_friend(const char *npid, int error);              // AddFriend reply
void basic_on_rpcn_lost();                                           // the session ended (friends go offline)
// Matching2 (np_matching2.cpp): replies to rpcn::request (body nullptr: the session ended first) and
// notifications 0..4 and 9
void m2_on_reply(uint16_t cmd, uint32_t cookie, const uint8_t *body, uint32_t len);
void m2_on_notify(uint16_t type, const uint8_t *body, uint32_t len);
// Title user storage (np_tus.cpp): replies to its rpcn::request calls (body nullptr: the session ended first)
void tus_on_reply(uint16_t cmd, uint32_t cookie, const uint8_t *body, uint32_t len);
// Init (game thread, from ps3net_start)
void mgr_init();
void basic_init();
void util_init();
void m2_init();

}  // namespace np
