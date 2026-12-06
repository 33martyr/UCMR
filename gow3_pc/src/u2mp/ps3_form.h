// u2mp PS3 form: says for which kind of peer the game's event serializers run right now.
//
// A PS3 (Uncharted 2 1.10 on RPCS3) reads and writes some events in another layout than the PC does between PCs
// (u2mp/docs/spec/crossplay-ps3.md). The game packs and unpacks events per connection record, so the transport
// (gamenet.cpp) marks the calls it makes for a PS3 peer's record and the event code (events.cpp, netanim.cpp) asks
// here which layout to use. Between PCs the flag is never set and nothing changes.
#pragma once

namespace u2mp::ps3_form {

// True while the game's pack (event Write) or unpack (event Read and Apply) runs for a PS3 peer's record. Only the
// thread that runs the net frame sets and reads it.
inline bool active = false;

// Sets the flag for one pack or unpack call and puts the old value back afterwards.
struct Scope {
    explicit Scope(bool on) : old_(active) { active = on; }
    ~Scope() { active = old_; }
    Scope(const Scope &) = delete;
    Scope &operator=(const Scope &) = delete;

private:
    bool old_;
};

}  // namespace u2mp::ps3_form
