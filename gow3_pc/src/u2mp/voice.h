// u2mp voice chat: party and match voice between PCs.
//
// The PS3 game talked through cellVoice; the PS4 build imports no voice library, so this is a PC
// implementation, separate from the game: SDL3 recording/playback streams of their own (not the
// game's audio ports), Opus (libopus, 16 kHz mono, 20 ms frames) and the session's transport.
//
// Topology: star, like the rest of the session layer. Clients send their voice to the host (slot 0);
// the host plays it and forwards it to every other client; the host's own voice goes to everyone.
// Wire format (one unreliable transport message):
//   u8 gamenet::kVoice   u8 speaker net id   u16 sequence (LE)   Opus packet
// The host overwrites the speaker id of what a client sends with that client's net id.
//
// Threads: capture (SDL recording callback: gate, encode, queue) and playback (SDL playback
// callback: jitter buffers, decode, mix) run on SDL's audio threads; frame() and receive() run on
// the game thread inside the session tick and are the only ones that touch the transport.
//
// Environment (the launcher's Multiplayer -> Voice chat settings at start; see "launcher settings" below for changes
// while the game runs):
//   UNCHARTED_U2MP_VOICE          off | open (default: voice-activity gate) | ptt (push to talk)
//   UNCHARTED_U2MP_VOICE_PTT_KEY  SDL key name for push to talk (default "T")
//   UNCHARTED_U2MP_VOICE_VOLUME   playback gain, 0..4 (default 1)
//   UNCHARTED_VOICE_SETTINGS      the launcher's voice settings file (read again whenever it changes)
// Ctrl+M mutes / unmutes your own microphone.
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace u2mp::net { class Transport; }

namespace u2mp::voice {

constexpr int kSampleRate = 16000;
constexpr int kFrameSamples = kSampleRate / 50;   // 20 ms
constexpr size_t kMaxEncoded = 400;               // one Opus frame; ~60 bytes at 24 kbit/s
constexpr int kJitterFrames = 3;                  // 60 ms of playout delay
constexpr uint8_t kMaxSpeakers = 12;              // net ids 1..11 (host 1, slot s -> s + 1)

// ---- codec (Opus) --------------------------------------------------------------------------------
class Encoder {
public:
    Encoder();
    ~Encoder();
    Encoder(const Encoder &) = delete;
    Encoder &operator=(const Encoder &) = delete;
    bool ok() const { return state_ != nullptr; }
    // One 20 ms frame (kFrameSamples) in; the packet (cleared first) out. False on error.
    bool encode(const int16_t *pcm, std::vector<uint8_t> &packet);
private:
    void *state_ = nullptr;
};

class Decoder {
public:
    Decoder();
    ~Decoder();
    Decoder(const Decoder &) = delete;
    Decoder &operator=(const Decoder &) = delete;
    bool ok() const { return state_ != nullptr; }
    // Decodes a packet into kFrameSamples samples. `packet` null: concealment of a lost frame.
    // `fec`: recover the lost frame before `packet` from its in-band redundancy.
    bool decode(const uint8_t *packet, size_t size, int16_t *pcm, bool fec = false);
    void reset();
private:
    void *state_ = nullptr;
};

// ---- jitter buffer (one per speaker) -------------------------------------------------------------
// Orders frames by sequence, holds kJitterFrames before playout starts, drops late and duplicate
// frames, reports gaps as lost (with the following frame, if already here, for Opus FEC), and goes
// idle (rebuffering) when it runs dry.
class JitterBuffer {
public:
    enum class Out { Idle, Frame, Lost };
    static constexpr int kSlots = 16;
    explicit JitterBuffer(int target = kJitterFrames) : target_(target) {}
    void push(uint16_t sequence, const uint8_t *data, size_t size);
    // Once per 20 ms of playback. Frame: `frame` holds the packet. Lost: play concealment;
    // `next` (when non-null and the following packet is here) receives it for FEC.
    Out pop(std::vector<uint8_t> &frame, std::vector<uint8_t> *next = nullptr);
    void clear();
    int buffered() const { return count_; }
    bool playing() const { return playing_; }
    unsigned late = 0, lost = 0, overflow = 0;
private:
    struct Slot { bool used = false; uint16_t sequence = 0; std::vector<uint8_t> data; };
    Slot slots_[kSlots];
    int target_;
    int count_ = 0;
    int waited_ = 0;
    bool playing_ = false;
    uint16_t next_ = 0;
    bool find_earliest(uint16_t &sequence) const;
};

// Adds `pcm` times `gain` into the 32-bit mix; to_pcm16 clamps the mix back.
void mix_into(int32_t *mix, const int16_t *pcm, int samples, float gain);
void to_pcm16(const int32_t *mix, int16_t *pcm, int samples);

// Voice-activity gate on 20 ms frames: an energy threshold over an adaptive noise floor, held
// open 300 ms after speech.
class Gate {
public:
    bool update(const int16_t *pcm, int samples);
    float rms() const { return rms_; }   // RMS of the last frame update() saw, in 16-bit sample units
private:
    float floor_ = 200.0f;
    float rms_ = 0.0f;
    int hold_ = 0;
};

// ---- launcher settings, also while the game runs (Uncharted 2 and Uncharted 3) -----------------------------------
// The launcher passes its Voice chat settings at start as environment variables and also keeps them in a small text
// file (path in UNCHARTED_VOICE_SETTINGS) that it writes again whenever one changes: one "key=value" per line, the keys
// u2mp_voice / u2mp_voice_key / u2mp_voice_volume (Uncharted 2) and u3mp_voice / ... (Uncharted 3), the last line
// "end". The running game looks at the file's time and size about twice a second and applies a changed mode,
// push-to-talk key or volume at once.
enum class Mode { Off, Open, PushToTalk };
// "off" (or "0"), "open", "ptt"; false for anything else (mode unchanged).
bool parse_mode(const std::string &text, Mode &mode);
struct Settings {
    bool has_mode = false;
    Mode mode = Mode::Open;
    std::string ptt_key;   // an SDL key name; empty: not given
    bool has_volume = false;
    float volume = 1.0f;   // 0..4
};
// The settings of one game (`prefix` "u2mp_" or "u3mp_") from the file's text. False while the text is not complete
// (no "end" line); keys that are missing or not understood stay "not given".
bool parse_settings(const std::string &text, const char *prefix, Settings &out);
// Watches the settings file: poll() looks at most once every interval_ms (a time-and-size check, the file is read only
// when that changed) and returns true with the text when it differs from the last complete text returned.
class SettingsFile {
public:
    explicit SettingsFile(int interval_ms = 500) : interval_ms_(interval_ms) {}
    void open(const std::filesystem::path &path) { path_ = path; }
    bool active() const { return !path_.empty(); }
    bool poll(int64_t now_ms, std::string &text);
private:
    std::filesystem::path path_;
    int interval_ms_;
    int64_t next_ms_ = 0;
    bool stamped_ = false;
    std::filesystem::file_time_type time_{};
    uintmax_t size_ = 0;
    std::string last_;
};

// ---- own character's mouth follows the microphone (PS3 parity N5, u2mp/docs/spec/parity-n-remaining.md 6.3) ------
// The facial talking layer's setter (PS4 0x473010) gets max(voice-line amplitude x 100, M), M our microphone
// loudness: L = kMouthLoudnessScale x rms / 32768 of the last 20 ms capture frame while we transmit it, else 0.
// PROPOSAL (spec open question N-1): PS3 fed the voice library's port energy level, a unit neither binary defines;
// this factor puts the gate threshold (rms 300) near weight 0.18 and ordinary speech (rms 3000) at full weight
// (the setter's weight is min(v / 5, 1)). Change it only after an in-game look.
constexpr float kMouthLoudnessScale = 100.0f;
float mouth_loudness(float rms, bool transmitting);

// ---- talking indicators of every remote member (PS3 parity N6, parity-n-remaining.md 7.3) --------------------------
// The four PS4 talking-level readers read a PC table of kTalkSlots records (key at +0, level at +0x1c8) instead of
// the connection records: one slot per present remote member (net id k >= 1, not the local player) with its talking
// level, every other slot key 0 / level 0. `present` and `levels` are indexed by net id, `count` entries.
struct TalkSlot {
    uint32_t key;
    float level;
};
constexpr int kTalkSlots = 32;
// Fills `out` (`max` slots, unused ones zeroed) and returns how many hold a member.
int talk_table_slots(const bool *present, const float *levels, int count, uint32_t local_id, TalkSlot *out, int max);

// ---- talking level and mute rules (PS3 parity J1..J3, u2mp/docs/spec/parity-j-voice-medals.md) -------
// Each remote player has a talking level: set to kTalkOnVoice when their voice arrives, 1.0 lower each game frame
// while above 0; "talking" = at least kTalkThreshold (the PS4 readers' constant). About a third of a second at
// 30 frames per second after the last voice packet.
constexpr float kTalkOnVoice = 10.0f;
constexpr float kTalkThreshold = 1.0f;
float decay_talk_level(float level);
bool is_talking(float level);
// What a voice packet from a remote speaker does (J2): it lights their talking level unless our voice is off or the
// in-match gating silences them (the PS3 sender would not have sent it); mute does not matter there (it only
// silences). It is played only when it counts, the speaker is not muted and we have a playback stream.
struct VoiceUse {
    bool talking;
    bool played;
};
VoiceUse use_voice(bool voice_on, bool gated_silent, bool muted, bool can_play);
// The one mute flag per remote player (J3): a new connection is muted unless it is a member of our party; joining
// our party unmutes; the vote opening unmutes everyone outside our party (also players muted by hand).
enum class MuteEvent { Arrived, JoinedParty, VoteOpened };
bool next_mute(bool muted, MuteEvent event, bool party_member);

// ---- runtime (game thread) -------------------------------------------------------------------------
// The launcher's voice settings file from UNCHARTED_VOICE_SETTINGS (empty when unset), in the system's own path form.
std::filesystem::path settings_path();
// At image install: the talking indicator readers' table (N6) and the mouth patch (N5), each only when the bytes of
// every site it changes are as expected.
void install(int &installed);
// The session's transport (null when it goes away).
void set_transport(net::Transport *transport);
// Per frame from the session tick: opens the audio streams once there is someone to talk to,
// sends what the microphone produced, reads the push-to-talk key.
void frame();
// A voice message (after the tag byte) from transport slot `slot`.
void receive(uint8_t slot, const uint8_t *data, size_t size);
// Closes the audio streams and forgets the speakers (the party was left).
void stop();
// False when UNCHARTED_U2MP_VOICE=off.
bool enabled();
// Playback volume of the other players (PAGE_AUDIO_VOLUMES slider, cond 104; PS3 cellVoice volume 0..1).
float volume();
void set_volume(float v);
// Back to the start value (1.0 = full unless UNCHARTED_U2MP_VOICE_VOLUME says otherwise) on each online multiplayer
// entry, as PS3 voice init created the speaker port at 1.0 every time (parity J6).
void reset_volume();
// The matchmaking vote opens (PS3 0x4b0700 client / 0x4b0868 host): every present player outside our party is
// unmuted (parity J3).
void unmute_strangers();
// Mute of one remote member (by net id; the local player never is); toggle returns the new state.
bool muted(uint32_t net_id);
bool toggle_mute(uint32_t net_id);
void set_muted(uint32_t net_id, bool on);   // Mute All / Unmute All (spec parity-e-flow2.md 2.7)
// The "all" helpers of the player popups (PS3 parity H7, spec parity-h-session.md): `others` = the remote members of
// the session the popup names (party or match) that have a connection record. All muted: every one of them is (also
// true for none): Mute All is not offered. None muted: no one of them is (also true for none): Unmute All is not
// offered. Set all: mutes / unmutes every one of them, silently.
bool all_muted(const std::vector<uint32_t> &others);
bool none_muted(const std::vector<uint32_t> &others);
void set_all_muted(const std::vector<uint32_t> &others, bool on);
// True while this remote member's talking level is at least kTalkThreshold: the roster rows' talking icon (PS3
// 0x4bc9f0 image 1). Never for the local player (PS3 looks it up through the connection, which we have none of: J8).
// The same level goes to the member's connection record for the game's own readers (gamenet::set_talk_levels).
bool talking(uint32_t net_id);

}  // namespace u2mp::voice
