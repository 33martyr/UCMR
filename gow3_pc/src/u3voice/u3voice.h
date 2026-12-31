// u3voice: voice chat for Uncharted 3 multiplayer on PC.
//
// The PS4 game has no voice code: it imports nothing from libSceVoice / libSceAudioIn and its Mute menu actions are
// empty. The PS3 game (1.19) carried cellVoice data inside its own type-0 data packets: after the game payload a bit
// "has voice", then the frames. The multiplayer helper builds those packets on PC (and already writes that bit as 0),
// so voice rides the same packets again; this module is the audio side the helper calls: the microphone (SDL3
// recording stream, voice-activity gate or push to talk), Opus (the codec of the Uncharted 2 voice chat, 16 kHz mono,
// 20 ms frames), one jitter buffer per connection, mixing and playback, mute and the talking state.
// PS3 players (real PS3 or RPCS3) get PS3 voice instead: the PS3 game's cellVoice codec, MPEG-4 CELP narrowband at
// 3850 bit/s (8 kHz, 40 ms frames of 20 bytes; src/celp), decoded and encoded here (table version 2).
//
// The helper finds the API through the export uncharted_u3_voice of the game executable (its PC platform layer
// already resolves exports; game logic itself never calls the OS). Peers are the game's connection entries 0..31.
//
// Frames handed out by take() and taken by put(): each is one byte with its size, then the Opus packet.
//
// Environment (shared with Uncharted 2's names as fallback):
//   UNCHARTED_VOICE            off | open (default: voice-activity gate) | ptt (push to talk)
//   UNCHARTED_VOICE_PTT_KEY    SDL key name for push to talk (default "T")
//   UNCHARTED_VOICE_MUTE_KEY   SDL key name that mutes / unmutes your own microphone (default "M" with Ctrl held)
//   UNCHARTED_VOICE_VOLUME     playback gain of the other players, 0..4 (default 1)
//   UNCHARTED_VOICE_OPTION     the PS3 voice volume option, 0..20 in steps of 0.05 (default 20 = full, 0 = silent);
//                              multiplies the gain above. Open mic (the default mode) is the PS3 behaviour: PS3 has
//                              no push to talk, ptt and off are PC extras.
//   UNCHARTED_VOICE_SETTINGS   the launcher's voice settings file: its u3mp_voice / u3mp_voice_key / u3mp_voice_volume
//                              lines (The Last of Us: tlou_voice...) replace the three values above while the game runs
//                              (u2mp/voice.h)
//   UNCHARTED_VOICE_LOOPBACK   1: your own frames play back to you as peer 31 (a one-PC test)
//   UNCHARTED_VOICE_TEST       1: a test thread calls take() every 20 ms (with LOOPBACK: hear yourself, no helper)
#pragma once
#include <cstddef>
#include <cstdint>

#define U3VOICE_ABI __attribute__((sysv_abi))
// The executable's export: a dllexport on Windows; on Linux a default-visibility symbol the runtime's link
// (-rdynamic) puts in its dynamic symbol table.
#ifdef _WIN32
#define U3VOICE_EXPORT __declspec(dllexport)
#else
#define U3VOICE_EXPORT __attribute__((visibility("default")))
#endif

extern "C" {

struct U3VoiceApi {
    uint32_t version;   // 2 (version 1 ends at stop)
    // The frames the microphone produced since the last call, written to out (at most cap bytes); returns how many
    // frames, *first_sequence = the sequence number of the first one. 0 when voice is off, your microphone is muted,
    // push to talk is up or nobody spoke. Call once per game frame (it also reads the push-to-talk and mute keys).
    int(U3VOICE_ABI *take)(uint8_t *out, int cap, uint16_t *first_sequence);
    // Frames from connection `peer` (0..31): `data` holds `count` frames (size byte + packet), `size` bytes in all.
    void(U3VOICE_ABI *put)(int peer, uint16_t first_sequence, const uint8_t *data, int size, int count);
    // Mute (on != 0) or unmute what you hear from a peer; muted() reads it back.
    void(U3VOICE_ABI *set_muted)(int peer, int on);
    int(U3VOICE_ABI *muted)(int peer);
    // The connection entry was released or reused: its buffers go and its mute is cleared.
    void(U3VOICE_ABI *reset)(int peer);
    // 1 while voice from the peer arrived in the last 300 ms; peer -1 = you (your microphone sent).
    int(U3VOICE_ABI *talking)(int peer);
    // Playback volume 0..4 (the options menu); 1 when unset.
    float(U3VOICE_ABI *volume)();
    void(U3VOICE_ABI *set_volume)(float v);
    // The match or party ended: the audio streams close and every peer is forgotten.
    void(U3VOICE_ABI *stop)();
    // ---- version 2: PS3 players (real PS3 or RPCS3). The PS3 game's cellVoice sends MPEG-4 CELP narrowband at
    // 3850 bit/s: one 40 ms frame is 154 bits, carried as kPs3FrameBytes (20) bytes, 1 to 8 frames per data packet.
    // Frames from PS3 connection `peer`: `frames` frames of 20 bytes each.
    void(U3VOICE_ABI *put_ps3)(int peer, const uint8_t *data, int frames);
    // The microphone as PS3 frames (20 bytes each) since the last call, at most cap / 20 of them; returns how many.
    // Call it only while a PS3 connection takes voice (the encoder then runs). 0 when nothing is to be sent.
    int(U3VOICE_ABI *take_ps3)(uint8_t *out, int cap);
};

// the API table (never null); exported from the executable for the helper
U3VOICE_EXPORT const U3VoiceApi *uncharted_u3_voice(void);

}  // extern "C"
