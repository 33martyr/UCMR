// The Last of Us online: the session messages both consoles' versions of the game send to their matchmaking server, and
// what our servers for them (runtime_tlou_rooms.cpp on PC, u3mp/ps3pkg-source/ppu/tlou_rooms.cpp in the PS3 package) keep
// at RPCN and send each other. One place, so that a PC and a PS3 find and understand each other's rooms. Constants and
// small functions only: the PS3 layer has no C++ library.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace tlou {

constexpr char kCommunicationId[] = "NPWR06418_00"; /* whose rooms at RPCN: the same for both */

/* ---- the session messages: numbers and sizes; their numbers are big-endian ---- */
enum Message : uint32_t {
    kHello = 0x12d, kHelloAnswer, kCreate, kJoin, kJoined, kMemberJoined, kLeave, kMemberLeft, kSearch, kFound, kKick,
    kKicked, kDestroyed, kSetMemberData, kMemberData, kPromote, kOwner, kSetAttributes, kAttributes, kSetFlags, kFlags,
    kHostRank, kSetName, kName, kPing, kHelloDone
};
constexpr size_t kNameSize = 0x80, kMemberDataSize = 0x40, kMemberSize = 0x68, kRowSize = 0x38;
constexpr uint16_t kPrivateLevel = 0xffff; /* the level of a room nobody may find: a party */

/* Size of a message from the game that starts with these bytes, 0: more bytes needed to tell, -1: not a message it sends. */
inline int message_size(const uint8_t *at, size_t have) {
    if (have < 4) return 0;
    switch (uint32_t{at[0]} << 24 | uint32_t{at[1]} << 16 | uint32_t{at[2]} << 8 | at[3]) {
    case kHello: return 0x30;
    case kCreate: return 0xe8;
    case kJoin: return 0x58;
    case kLeave: case kKick: case kPromote: case kSetAttributes: case kSetFlags: return 0x10;
    case kSearch: return 0x24;
    case kSetMemberData: return 0x50;
    case kHostRank: return have < 6 ? 0 : 0x10 + 2 * (at[4] << 8 | at[5]);
    case kSetName: return 0x90;
    case kPing: return 4;
    case kHelloDone: return 8;
    default: return -1;
    }
}

/* ---- what a room keeps at RPCN ---- */
enum : uint16_t { /* searchable numbers */
    kPoolAttribute = 0x4c, kKindAttribute = 0x4d, kLevelAttribute = 0x4e, kFlagsAttribute = 0x4f, kPacksAttribute = 0x50,
    kSharedAttribute = 0x57 /* the members' block below */
};
/* What every member sees besides the members: name, u16 flags, u16 owner, u8 attributes (big-endian). */
enum : size_t { kSharedFlags = kNameSize, kSharedOwner = kNameSize + 2, kSharedAttributes = kNameSize + 4, kSharedSize = kNameSize + 5 };

/* ---- what RPCN has no request for goes from player to player: "leave the room", and changes by an owner that the RPCN
 * room does not belong to. Sent a few times (datagrams get lost); each carries a number, so an old one changes nothing.
 * u8 mark[4], u8 message - kHello, u8 mask, u16 value, u32 number (big-endian), 4 bytes 0, u64 room (little-endian), name ---- */
constexpr uint16_t kGamePort = 1, kControlPort = 2; /* virtual ports between players: the game's and ours */
constexpr char kControlMark[] = {'T', 'L', 'R', '1'};
constexpr size_t kControlSize = 0x18 + kNameSize;
constexpr int kControlSends = 20, kControlEveryMs = 100;

/* ---- crossplay: version 1.11 of the PS4 game and version 1.11 of the PS3 game ----
 * A room's kind says who may meet in it: mode, playlist, a checksum of the console's own data files and the network
 * version. The last two never agree between the consoles, so the rooms of both 1.11 versions carry this kind instead. */
constexpr uint32_t shared_kind(uint32_t kind) { return (kind & 0x7ff00000u) | 0x111u; }

/* The members' data: the room a player's party is in (8 bytes, passed on as they are) and a few numbers about the player.
 * The PS3 game keeps two of them as u16 and has 32 bytes, the PS4 game as u32 and has 40. At RPCN it has PS4's form. */
constexpr uint32_t kPs3MemberData = 32, kPs4MemberData = 40;
inline void member_data_to_ps4(const uint8_t *ps3, uint8_t *ps4) {
    for (uint32_t i = 0; i < kPs4MemberData; ++i) ps4[i] = i < 0xe ? ps3[i] : 0;
    ps4[0x10] = ps3[0xf];
    ps4[0x11] = ps3[0xe];
    ps4[0x14] = ps3[0x11];
    ps4[0x15] = ps3[0x10];
    for (uint32_t i = 0; i < 4; ++i) ps4[0x19 + i] = ps3[0x12 + i];
}
inline void member_data_to_ps3(const uint8_t *ps4, uint8_t *ps3) {
    const auto small = [](const uint8_t *at) { return at[2] | at[3] ? 0xffffu : at[0] | uint32_t{at[1]} << 8; };
    const uint32_t first = small(ps4 + 0x10), second = small(ps4 + 0x14);
    for (uint32_t i = 0; i < kPs3MemberData; ++i) ps3[i] = i < 0xe ? ps4[i] : 0;
    ps3[0xe] = static_cast<uint8_t>(first >> 8);
    ps3[0xf] = static_cast<uint8_t>(first);
    ps3[0x10] = static_cast<uint8_t>(second >> 8);
    ps3[0x11] = static_cast<uint8_t>(second);
    for (uint32_t i = 0; i < 4; ++i) ps3[0x12 + i] = ps4[0x19 + i];
}

}  // namespace tlou
