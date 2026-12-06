// u2mp peer rules: small, game-free rules about the links to other players (spec parity-i-connection.md I4, I5),
// kept here so tests/test_u2mp_peer_rules.cpp can check them without the game.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "u2_online_abi.h"

namespace u2mp::peer_rules {

// PS3 connection manager's unreachable list (spec 1.4.1): 32 online ids of players whose link died as "peer
// unreachable"; the 33rd entry overwrites the oldest, a player listed twice takes two slots. Emptied only when
// online multiplayer is entered again.
class UnreachableList {
public:
    static constexpr size_t kSlots = 32;
    void clear() { count_ = next_ = 0; }
    void add(const std::string &id) {
        ids_[next_] = id;
        next_ = (next_ + 1) % kSlots;
        if (count_ < kSlots) ++count_;
    }
    bool contains(const std::string &id) const {
        if (id.empty()) return false;
        for (size_t i = 0; i < count_; ++i)
            if (ids_[i] == id) return true;
        return false;
    }
    size_t size() const { return count_; }

private:
    std::string ids_[kSlots];
    size_t count_ = 0, next_ = 0;   // slots in use; the slot the next entry goes to
};

// The online program does not say why a link died (spec question 2). A link that died before it was ever active,
// and that we did not end ourselves, stands for PS3's "peer unreachable".
inline bool dead_means_unreachable(bool was_active, bool ended_by_us) { return !was_active && !ended_by_us; }

// Number of a player row's connection bars (PS3 bars helper, the lobby roster's picture 0x1d) from the latency in ms,
// which on PS3 is half the round trip: <= 49 ms 5, <= 79 4, <= 119 3, <= 199 2, else 1.
inline uint32_t bars_of(uint32_t latency_ms) {
    return latency_ms <= 49 ? 5 : latency_ms <= 79 ? 4 : latency_ms <= 119 ? 3 : latency_ms <= 199 ? 2 : 1;
}

// Colour word of a player row's connection bars (PS3 0x4bfac8 from the signaling state 0x4e8f1c, spec I5), by the
// link state of u2_online_abi.h; -1 (no record), dead and anything else are grey. Written as PS3 writes it (the PS4
// byte order is parity-b-menus.md 2's open point).
inline uint32_t bars_colour(int32_t link_state) {
    switch (link_state) {
    case U2O_PEER_INACTIVE: return 0x800000FFu;
    case U2O_PEER_PENDING: return 0x80FF0000u;
    case U2O_PEER_ACTIVE: return 0x8000FF00u;
    default: return 0x80808080u;
    }
}

// ---- PC or PS3 (crossplay-ps3.md L1) -------------------------------------------------------------------------
// A PC's datagrams start with the PC transport's magic "U2MP" (net.h: first byte 0x55). A PS3 puts its bit stream
// straight into the datagram: the first byte is the packet kind 0..5 (0 data, 2/3 clock, 4/5 ping / pong).
enum class Origin { Unknown, Pc, Ps3 };
inline Origin datagram_origin(const uint8_t *d, size_t n) {
    if (n >= 4 && d[0] == 0x55 && d[1] == 0x32 && d[2] == 0x4d && d[3] == 0x50) return Origin::Pc;
    if (n >= 1 && d[0] <= 5) return Origin::Ps3;
    return Origin::Unknown;
}

// A party member whose link is up this long without one PC transport datagram (a PC's Hello goes out every 0.5 s
// from the moment its transport opens) counts as a PS3. Only the party leader applies it: the members of a PC party
// talk only to the leader, never to each other.
constexpr double kPs3SilenceSeconds = 3.0;

// What one remote player is. A PC stays a PC for good: once one U2MP datagram came from it, nothing makes it a PS3.
// A PS3 found by silence becomes a PC again when a U2MP datagram comes after all.
struct PeerKind {
    bool pc = false;
    bool ps3 = false;
    const char *why = "";
    // +1: this datagram made the player a PS3; -1: it made a PS3 (found by silence) a PC; 0: no change.
    int on_datagram(const uint8_t *d, size_t n) {
        switch (datagram_origin(d, n)) {
        case Origin::Pc:
            if (pc) return 0;
            pc = true;
            if (!ps3) return 0;
            ps3 = false;
            why = "";
            return -1;
        case Origin::Ps3:
            if (pc || ps3) return 0;
            ps3 = true;
            why = "its first datagram has the PS3 packet form";
            return 1;
        default: return 0;
        }
    }
    // The silence rule. `watching`: we lead the party and the player joined its room while we led it (and is not known
    // as a PC); `link_up_at`: when its link became active and it was in the room (0: the link is not active now). True
    // when this call made it a PS3.
    bool on_silence(bool watching, double link_up_at, double now) {
        if (pc || ps3 || !watching || link_up_at <= 0 || now - link_up_at < kPs3SilenceSeconds) return false;
        ps3 = true;
        why = "no PC transport datagram within 3 s of the link coming up";
        return true;
    }
};

// The game link to a player (its game record, PS3-form datagrams to it, the room's ids and our member data byte,
// crossplay-ps3.md section 9): only for a PS3 that was really heard in the PS3 packet form or that its presence names a
// PS3, never one taken for a PS3 by silence alone (a slow PC would get PS3 packets and take us for a PS3), and never a
// player a PC transport datagram came from. The party list keeps the silence rule (section 7).
inline bool ps3_game_link(const PeerKind &k, bool heard_ps3_form, bool presence_ps3) {
    return k.ps3 && !k.pc && (heard_ps3_form || presence_ps3);
}

// ---- a party room owned by a PS3 (crossplay-ps3.md, stretch 1b) ----------------------------------------------
// The owner is taken for a PS3 when its datagrams or its presence (the PS3 block without a PC's join hint) say so,
// never when a PC transport datagram ever came from it.
inline bool owner_is_ps3(const PeerKind &k, bool presence_ps3) { return !k.pc && (k.ps3 || presence_ps3); }

// A PS3-led party is left after `limit` seconds when the owner's link never came up, or when the owner was taken for a
// PS3 only by silence (not by presence) and still sent no PS3 packet: then it was a PC that turned us away.
inline bool ps3_owner_unreachable(double since, double now, double limit, bool link_was_up, bool ps3_packet,
                                  bool presence_ps3) {
    return now - since > limit && (!link_was_up || (!ps3_packet && !presence_ps3));
}

// The order of a PS3-led party's list: the owner first (the host, net id 1), then the other room members by member id.
// Every PC of the party lists it the same way.
inline std::vector<uint16_t> party_order(uint16_t owner, std::vector<uint16_t> ids) {
    std::vector<uint16_t> out{owner};
    std::sort(ids.begin(), ids.end());
    for (uint16_t id : ids)
        if (id != owner && (out.size() < 2 || out.back() != id)) out.push_back(id);
    return out;
}

}  // namespace u2mp::peer_rules
