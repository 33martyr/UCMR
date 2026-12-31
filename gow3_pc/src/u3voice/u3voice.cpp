// u3voice: Uncharted 3 voice chat on PC (see u3voice.h). The codec, jitter buffer, gate and mixing are those of the
// Uncharted 2 voice chat (u2mp/voice.h); this file is the U3 side: per-connection speakers and the helper's API.
#include "u3voice.h"

#include "../celp/celp_nb.h"
#include "../u2mp/voice.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using u2mp::voice::Decoder;
using u2mp::voice::Encoder;
using u2mp::voice::Gate;
using u2mp::voice::JitterBuffer;
using u2mp::voice::kFrameSamples;
using u2mp::voice::kSampleRate;

constexpr int kPeers = 32;
constexpr int kLoopbackPeer = 31;

void say(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    std::printf("Uncharted 3 voice: %s\n", line);
    std::fflush(stdout);
}

const char *env(const char *name, const char *u2_name) {
    const char *v = std::getenv(name);
    if ((!v || !*v) && u2_name) v = std::getenv(u2_name);
    return v && *v ? v : nullptr;
}

using Mode = u2mp::voice::Mode;
const char *const kModeNames[] = {"off", "open microphone (voice-activity gate)", "push to talk"};
struct Config {
    std::atomic<Mode> mode{Mode::Open};   // also read by the capture thread
    SDL_Scancode ptt = SDL_SCANCODE_T, mute_key = SDL_SCANCODE_M;
    std::atomic<float> volume{1.0f};
    float option = 1.0f;   // the PS3 voice volume option: 0..20 steps of 0.05 (UNCHARTED_VOICE_OPTION, default 20)
    bool loopback = false;
    u2mp::voice::SettingsFile settings;   // the launcher's changes while the game runs (u2mp/voice.h)
};
Config &config() {
    static Config c;
    static std::once_flag once;
    std::call_once(once, [] {
        if (const char *m = env("UNCHARTED_VOICE", "UNCHARTED_U2MP_VOICE")) {
            Mode mode = Mode::Open;
            if (!u2mp::voice::parse_mode(m, mode)) say("UNCHARTED_VOICE=%s not understood (off|open|ptt), using open", m);
            c.mode = mode;
        }
        auto key = [](const char *name, const char *u2, SDL_Scancode &out, const char *dflt) {
            if (const char *k = env(name, u2)) {
                const SDL_Scancode code = SDL_GetScancodeFromName(k);
                if (code != SDL_SCANCODE_UNKNOWN) out = code;
                else say("key \"%s\" unknown, using %s", k, dflt);
            }
        };
        key("UNCHARTED_VOICE_PTT_KEY", "UNCHARTED_U2MP_VOICE_PTT_KEY", c.ptt, "T");
        key("UNCHARTED_VOICE_MUTE_KEY", nullptr, c.mute_key, "Ctrl+M");
        if (const char *v = env("UNCHARTED_VOICE_VOLUME", "UNCHARTED_U2MP_VOICE_VOLUME"))
            c.volume = std::clamp(float(std::atof(v)), 0.0f, 4.0f);
        if (const char *v = env("UNCHARTED_VOICE_OPTION", nullptr)) c.option = float(std::clamp(std::atoi(v), 0, 20)) * 0.05f;
        c.loopback = env("UNCHARTED_VOICE_LOOPBACK", nullptr) != nullptr;
        c.settings.open(u2mp::voice::settings_path());
        say("%s, volume %.2f, option %d%s%s", kModeNames[int(c.mode.load())], double(c.volume.load()),
            int(c.option * 20.0f + 0.5f), c.loopback ? ", loopback" : "",
            c.settings.active() ? " (the launcher's changes apply while the game runs)" : "");
    });
    return c;
}

int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---- state
std::mutex api_mutex;                  // take / put / reset / stop (the game thread, but keep it safe)
SDL_AudioStream *capture = nullptr, *playback = nullptr;
bool audio_open = false, sdl_audio = false;
std::atomic<bool> ptt_down{false}, mic_muted{false};
bool mute_key_was_down = false;
uint16_t send_sequence = 0;
std::atomic<bool> peer_muted[kPeers];
std::atomic<int64_t> heard_ms[kPeers], sent_ms{0};

// capture thread -> take()
std::mutex out_mutex;
std::deque<std::vector<uint8_t>> outgoing;
std::unique_ptr<Encoder> encoder;
Gate gate;

// put() -> playback thread
struct Speaker {
    JitterBuffer jitter;
    Decoder decoder;
};
std::mutex play_mutex;
std::unique_ptr<Speaker> speakers[kPeers];

// put_ps3() -> playback thread: a PS3 player's CELP frames (8 kHz, 40 ms each), decoded at once and raised to
// kSampleRate; playback starts once kPs3Start samples are queued (two frames: room for the packets' jitter)
constexpr int kPs3FrameBytes = 20, kPs3FrameSamples = 320;
constexpr size_t kPs3Start = 2 * 2 * kPs3FrameSamples, kPs3Max = kSampleRate / 2;   // 80 ms; at most 0.5 s queued
static_assert(kSampleRate == 2 * 8000, "PS3 voice is raised from 8 kHz by a factor of 2");
struct Ps3Speaker {
    celp::NbDecoder decoder{true};   // with the reference decoder's postfilter: clearer speech
    std::deque<int16_t> pcm;   // kSampleRate
    bool playing = false;
    int16_t last[3] = {};      // the last three 8 kHz samples (the interpolation's history)
    int seen = 0, padded = 0;  // the first 100 frames: how many end in the 6 zero padding bits (154 of 160 bits used)
};
std::unique_ptr<Ps3Speaker> ps3_speakers[kPeers];
uint32_t ps3_noted = 0;        // bit per connection: the first PS3 frames were logged

// 8 kHz -> 16 kHz: every input sample, then a point halfway to the next one from a 4-point (cubic) interpolation;
// one input sample of delay
void upsample2(Ps3Speaker &sp, const int16_t *in, int n) {
    for (int i = 0; i < n; i++) {
        const int a = sp.last[0], b = sp.last[1], c = sp.last[2], d = in[i];
        sp.pcm.push_back(int16_t(b));
        sp.pcm.push_back(int16_t(std::clamp((9 * (b + c) - (a + d)) / 16, -32768, 32767)));
        sp.last[0] = b;
        sp.last[1] = c;
        sp.last[2] = int16_t(d);
    }
    while (sp.pcm.size() > kPs3Max) sp.pcm.pop_front();
}

// The first PS3 voice of each game goes to ps3-voice-capture.bin beside the launcher's settings file (at most 6000
// frames, 4 minutes): one record per call, connection (1 byte), frame count (1 byte), the frames. It shows what a
// real PS3 sent when its voice sounds wrong.
// UNCHARTED_VOICE_PS3_CAPTURE=1: the first 6000 frames from PS3 players go to ps3-voice-capture.bin beside the voice
// settings (records of [connection, frame count, frames]), to look at the format; off by default.
void save_ps3_voice(int peer, const uint8_t *data, int frames) {
    static FILE *file = nullptr;
    static int left = env("UNCHARTED_VOICE_PS3_CAPTURE", nullptr) ? 6000 : 0;
    static bool opened = false;
    if (left <= 0) return;
    if (!opened) {
        opened = true;
        const std::filesystem::path settings = u2mp::voice::settings_path();
        if (settings.empty()) return;
        const std::filesystem::path path = settings.parent_path() / "ps3-voice-capture.bin";
#ifdef _WIN32
        file = _wfopen(path.c_str(), L"wb");
#else
        file = std::fopen(path.c_str(), "wb");
#endif
        const std::u8string shown = path.u8string();
        say("PS3 voice is saved to %s", reinterpret_cast<const char *>(shown.c_str()));
    }
    if (!file) return;
    const uint8_t head[2] = {uint8_t(peer), uint8_t(frames)};
    std::fwrite(head, 1, 2, file);
    std::fwrite(data, kPs3FrameBytes, size_t(frames), file);
    std::fflush(file);
    if ((left -= frames) <= 0) {
        std::fclose(file);
        file = nullptr;
    }
}

// The microphone for PS3 players (take_ps3): kSampleRate down to 8 kHz through a half-band low-pass filter (a windowed
// sinc), then CELP frames of 40 ms while you talk. Frames are made only within a second of take_ps3's last call.
constexpr int kHalfBandTaps = 31;
struct Ps3Mic {
    celp::NbEncoder encoder;
    float history[kHalfBandTaps - 1] = {};   // the last input samples, for the filter
    int16_t pcm[kPs3FrameSamples];
    int filled = 0;
};
std::unique_ptr<Ps3Mic> ps3_mic;              // the capture thread's (close_audio drops it once that thread stopped)
std::deque<std::array<uint8_t, kPs3FrameBytes>> ps3_outgoing;   // under out_mutex
std::atomic<int64_t> ps3_take_ms{0};

const std::array<float, kHalfBandTaps> &half_band() {
    static const std::array<float, kHalfBandTaps> h = [] {
        std::array<float, kHalfBandTaps> c{};
        const int mid = kHalfBandTaps / 2;
        double sum = 0.0;
        for (int i = 0; i < kHalfBandTaps; i++) {
            const int n = i - mid;
            const double sinc = n == 0 ? 0.5 : std::sin(0.5 * 3.14159265358979323846 * n) / (3.14159265358979323846 * n);
            const double hann = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * (i + 1) / (kHalfBandTaps + 1));
            c[size_t(i)] = float(sinc * hann);
            sum += sinc * hann;
        }
        for (float &v : c) v = float(v / sum);   // gain 1 at 0 Hz
        return c;
    }();
    return h;
}

// one kFrameSamples block of the microphone; `send`: you talk (open mic or push to talk, not muted)
void feed_ps3(const int16_t *pcm, bool send) {
    if (!ps3_mic) ps3_mic = std::make_unique<Ps3Mic>();
    Ps3Mic &m = *ps3_mic;
    const auto &h = half_band();
    float buf[kHalfBandTaps - 1 + kFrameSamples];
    std::copy(std::begin(m.history), std::end(m.history), buf);
    for (int i = 0; i < kFrameSamples; i++) buf[kHalfBandTaps - 1 + i] = float(pcm[i]);
    std::copy(buf + kFrameSamples, buf + kFrameSamples + kHalfBandTaps - 1, m.history);
    if (!send) {   // a frame only of what you said
        m.filled = 0;
        return;
    }
    for (int j = 0; j < kFrameSamples / 2; j++) {
        float y = 0.0f;
        for (int k = 0; k < kHalfBandTaps; k++) y += h[size_t(k)] * buf[2 * j + k];
        m.pcm[m.filled++] = int16_t(std::clamp(std::lround(y), -32768L, 32767L));
        if (m.filled < kPs3FrameSamples) continue;
        m.filled = 0;
        std::array<uint8_t, kPs3FrameBytes> frame;
        m.encoder.encode(m.pcm, frame.data());
        std::lock_guard<std::mutex> lock(out_mutex);
        ps3_outgoing.push_back(frame);
        while (ps3_outgoing.size() > 8) ps3_outgoing.pop_front();   // 320 ms: nobody took them
    }
}

void SDLCALL on_capture(void *, SDL_AudioStream *stream, int, int) {
    int16_t pcm[kFrameSamples];
    std::vector<uint8_t> packet;
    while (SDL_GetAudioStreamAvailable(stream) >= int(sizeof pcm)) {
        if (SDL_GetAudioStreamData(stream, pcm, sizeof pcm) != int(sizeof pcm)) break;
        const bool voiced = gate.update(pcm, kFrameSamples);   // keeps the noise floor current
        const Mode mode = config().mode.load(std::memory_order_relaxed);
        const bool talk = mode != Mode::Off && (mode == Mode::PushToTalk ? ptt_down.load(std::memory_order_relaxed) : voiced);
        const bool send = talk && !mic_muted.load(std::memory_order_relaxed);
        if (now_ms() - ps3_take_ms.load(std::memory_order_relaxed) < 1000) feed_ps3(pcm, send);
        if (!send || !encoder || !encoder->encode(pcm, packet)) continue;
        if (packet.empty() || packet.size() > 255) continue;
        std::lock_guard<std::mutex> lock(out_mutex);
        if (outgoing.size() < 25) outgoing.push_back(std::move(packet));   // 0.5 s: nobody took them
    }
}

void SDLCALL on_playback(void *, SDL_AudioStream *stream, int additional, int) {
    static thread_local std::vector<uint8_t> frame, next;
    while (additional > 0) {
        int32_t mix[kFrameSamples] = {};
        int16_t pcm[kFrameSamples];
        {
            std::lock_guard<std::mutex> lock(play_mutex);
            const float gain = config().volume.load(std::memory_order_relaxed) * config().option;
            for (auto &sp : speakers) {
                if (!sp) continue;
                const JitterBuffer::Out out = sp->jitter.pop(frame, &next);
                bool ok = false;
                if (out == JitterBuffer::Out::Frame) ok = sp->decoder.decode(frame.data(), frame.size(), pcm);
                else if (out == JitterBuffer::Out::Lost)
                    ok = next.empty() ? sp->decoder.decode(nullptr, 0, pcm) : sp->decoder.decode(next.data(), next.size(), pcm, true);
                if (ok) u2mp::voice::mix_into(mix, pcm, kFrameSamples, gain);
            }
            for (auto &sp : ps3_speakers) {   // PS3 players: kFrameSamples of the queued samples, after the start fill
                if (!sp) continue;
                if (!sp->playing && sp->pcm.size() < kPs3Start) continue;
                if (sp->pcm.size() < size_t(kFrameSamples)) {   // ran dry: wait for the start fill again
                    sp->playing = false;
                    continue;
                }
                sp->playing = true;
                std::copy_n(sp->pcm.begin(), kFrameSamples, pcm);
                sp->pcm.erase(sp->pcm.begin(), sp->pcm.begin() + kFrameSamples);
                u2mp::voice::mix_into(mix, pcm, kFrameSamples, gain);
            }
        }
        u2mp::voice::to_pcm16(mix, pcm, kFrameSamples);
        SDL_PutAudioStreamData(stream, pcm, sizeof pcm);
        additional -= int(sizeof pcm);
    }
}

const char *device_name(SDL_AudioStream *stream) {
    const char *n = stream ? SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(stream)) : nullptr;
    return n ? n : "?";
}

void open_audio() {
    if (audio_open) return;
    audio_open = true;
    sdl_audio = SDL_InitSubSystem(SDL_INIT_AUDIO);   // reference counted: the game's audio may have it already
    if (!sdl_audio) {
        say("SDL audio unavailable (%s): no voice chat", SDL_GetError());
        return;
    }
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 1, kSampleRate};
    if ((playback = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, on_playback, nullptr))) {
        SDL_ResumeAudioStreamDevice(playback);
        say("playing on %s", device_name(playback));
    } else {
        say("no playback stream (%s)", SDL_GetError());
    }
    encoder = std::make_unique<Encoder>();
    if (!encoder->ok()) {
        say("Opus encoder unavailable: listening only");
    } else if ((capture = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec, on_capture, nullptr))) {
        SDL_ResumeAudioStreamDevice(capture);
        say("recording from %s", device_name(capture));
    } else {
        say("no microphone (%s): listening only", SDL_GetError());
    }
}

void forget(int peer) {
    peer_muted[peer] = false;
    heard_ms[peer] = 0;
    std::lock_guard<std::mutex> lock(play_mutex);
    speakers[peer].reset();
    ps3_speakers[peer].reset();
    ps3_noted &= ~(1u << peer);
}

// queue frames (size byte + packet each) into a peer's jitter buffer
void queue(int peer, uint16_t sequence, const uint8_t *data, int size, int count) {
    if (peer < 0 || peer >= kPeers || !data || size <= 0 || count <= 0) return;
    if (!playback || peer_muted[peer].load(std::memory_order_relaxed)) return;
    heard_ms[peer].store(now_ms(), std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(play_mutex);
    if (!speakers[peer]) speakers[peer] = std::make_unique<Speaker>();
    for (int i = 0, at = 0; i < count && at < size; i++) {
        const int n = data[at];
        if (n == 0 || at + 1 + n > size) break;
        speakers[peer]->jitter.push(uint16_t(sequence + i), data + at + 1, size_t(n));
        at += 1 + n;
    }
}

// The audio streams close (voice turned off, or the match ended); take() and put() open them again. Under api_mutex.
void close_audio() {
    if (capture) SDL_DestroyAudioStream(capture);   // no callback runs after this returns
    if (playback) SDL_DestroyAudioStream(playback);
    capture = playback = nullptr;
    encoder.reset();
    ps3_mic.reset();
    if (sdl_audio) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    if (audio_open) say("closed");
    sdl_audio = audio_open = false;
    {
        std::lock_guard<std::mutex> lock(out_mutex);
        outgoing.clear();
        ps3_outgoing.clear();
    }
    for (auto &speaker : speakers) speaker.reset();
    for (auto &speaker : ps3_speakers) speaker.reset();
}

// The launcher's Voice chat settings changed while the game runs (u2mp/voice.h SettingsFile): mode, push-to-talk key,
// volume. Looked at about twice a second from take() and put(); under api_mutex.
void poll_settings() {
    static const char *const game = std::getenv("UNCHARTED_GAME"), *const prefix = game && !std::strcmp(game, "tlou") ? "tlou_" : "u3mp_";
    Config &c = config();
    std::string text;
    u2mp::voice::Settings s;
    if (!c.settings.poll(now_ms(), text) || !u2mp::voice::parse_settings(text, prefix, s)) return;
    if (s.has_mode && s.mode != c.mode.load()) {
        c.mode = s.mode;
        say("%s (launcher)", kModeNames[int(s.mode)]);
        if (s.mode == Mode::Off) close_audio();
    }
    if (!s.ptt_key.empty()) {
        const SDL_Scancode code = SDL_GetScancodeFromName(s.ptt_key.c_str());
        if (code == SDL_SCANCODE_UNKNOWN) say("key \"%s\" unknown, keeping %s", s.ptt_key.c_str(), SDL_GetScancodeName(c.ptt));
        else if (code != c.ptt) say("push-to-talk key %s (launcher)", SDL_GetScancodeName(c.ptt = code));
    }
    if (s.has_volume && s.volume != c.volume.load()) {
        c.volume = s.volume;
        say("volume %.2f (launcher)", double(s.volume));
    }
}

// ---- the API
// The push-to-talk key and the own-microphone mute key, from take() and take_ps3() (a match may have only PS3
// players, or only PC players). Under api_mutex.
void read_keys(const Config &c) {
    const bool *keys = SDL_GetKeyboardState(nullptr);
    if (!keys) return;
    if (c.mode == Mode::PushToTalk) ptt_down.store(keys[c.ptt], std::memory_order_relaxed);
    // the own-microphone mute: the key with Ctrl held (default Ctrl+M), toggled on press
    const bool ctrl = keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL];
    const bool down = keys[c.mute_key] && (ctrl || env("UNCHARTED_VOICE_MUTE_KEY", nullptr));
    if (down && !mute_key_was_down) {
        mic_muted = !mic_muted;
        say("your microphone is %s", mic_muted ? "muted" : "on");
    }
    mute_key_was_down = down;
}

int U3VOICE_ABI take(uint8_t *out, int cap, uint16_t *first_sequence) {
    Config &c = config();
    std::lock_guard<std::mutex> api(api_mutex);
    poll_settings();
    if (c.mode == Mode::Off || !out || cap <= 0) return 0;
    open_audio();
    read_keys(c);
    std::deque<std::vector<uint8_t>> batch;
    {
        std::lock_guard<std::mutex> lock(out_mutex);
        batch.swap(outgoing);
    }
    int frames = 0, at = 0;
    const uint16_t first = send_sequence;
    for (const auto &p : batch) {
        if (at + 1 + int(p.size()) > cap || frames == 8) break;   // 8 frames (160 ms) per packet at most
        out[at] = uint8_t(p.size());
        std::memcpy(out + at + 1, p.data(), p.size());
        at += 1 + int(p.size());
        frames++;
    }
    if (!frames) return 0;
    send_sequence = uint16_t(send_sequence + frames);
    if (first_sequence) *first_sequence = first;
    sent_ms.store(now_ms(), std::memory_order_relaxed);
    if (c.loopback) queue(kLoopbackPeer, first, out, at, frames);
    return frames;
}

void U3VOICE_ABI put(int peer, uint16_t first_sequence, const uint8_t *data, int size, int count) {
    std::lock_guard<std::mutex> api(api_mutex);
    poll_settings();
    if (config().mode == Mode::Off) return;
    open_audio();
    queue(peer, first_sequence, data, size, count);
}

void U3VOICE_ABI set_muted(int peer, int on) {
    if (peer < 0 || peer >= kPeers) return;
    peer_muted[peer] = on != 0;
    if (on) {
        std::lock_guard<std::mutex> lock(play_mutex);
        if (speakers[peer]) speakers[peer]->jitter.clear();
    }
    say("connection %d %s", peer, on ? "muted" : "unmuted");
}

int U3VOICE_ABI muted(int peer) { return peer >= 0 && peer < kPeers && peer_muted[peer].load() ? 1 : 0; }

void U3VOICE_ABI reset(int peer) {
    if (peer < 0 || peer >= kPeers) return;
    std::lock_guard<std::mutex> api(api_mutex);
    forget(peer);
}

int U3VOICE_ABI talking(int peer) {
    const int64_t last = peer == -1 ? sent_ms.load() : peer >= 0 && peer < kPeers ? heard_ms[peer].load() : 0;
    return last && now_ms() - last < 300 ? 1 : 0;
}

float U3VOICE_ABI volume() { return config().volume.load(); }

void U3VOICE_ABI set_volume(float v) {
    config().volume = std::clamp(v, 0.0f, 4.0f);
    say("volume %.2f", double(config().volume.load()));
}

void U3VOICE_ABI stop() {
    std::lock_guard<std::mutex> api(api_mutex);
    close_audio();
    for (int p = 0; p < kPeers; p++) {
        peer_muted[p] = false;
        heard_ms[p] = 0;
    }
    gate = Gate{};
}

void U3VOICE_ABI put_ps3(int peer, const uint8_t *data, int frames) {
    if (peer < 0 || peer >= kPeers || !data || frames <= 0) return;
    std::lock_guard<std::mutex> api(api_mutex);
    save_ps3_voice(peer, data, frames);
    poll_settings();
    if (config().mode == Mode::Off) return;
    open_audio();
    if (!playback || peer_muted[peer].load(std::memory_order_relaxed)) return;
    if (!(ps3_noted & (1u << peer))) {
        ps3_noted |= 1u << peer;
        say("PS3 voice (CELP, 3850 bit/s) from connection %d", peer);
    }
    heard_ms[peer].store(now_ms(), std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(play_mutex);
    auto &sp = ps3_speakers[peer];
    if (!sp) sp = std::make_unique<Ps3Speaker>();
    int16_t pcm[kPs3FrameSamples];
    for (int i = 0; i < frames; i++) {
        const uint8_t *frame = data + i * kPs3FrameBytes;
        if (sp->seen < 100) {   // all 100 end in zero bits when the PS3 packs frames as we read them
            sp->padded += (frame[kPs3FrameBytes - 1] & 0x3f) == 0;
            if (++sp->seen == 100) say("PS3 voice from connection %d: %d of 100 frames end in the zero padding", peer, sp->padded);
        }
        sp->decoder.decode(frame, kPs3FrameBytes, pcm);
        upsample2(*sp, pcm, kPs3FrameSamples);
    }
}

int U3VOICE_ABI take_ps3(uint8_t *out, int cap) {
    Config &c = config();
    std::lock_guard<std::mutex> api(api_mutex);
    poll_settings();
    if (c.mode == Mode::Off || !out || cap < kPs3FrameBytes) return 0;
    open_audio();
    read_keys(c);
    ps3_take_ms.store(now_ms(), std::memory_order_relaxed);   // the capture thread makes PS3 frames from now on
    std::lock_guard<std::mutex> lock(out_mutex);
    int frames = 0;
    for (; frames < cap / kPs3FrameBytes && !ps3_outgoing.empty(); frames++) {
        std::memcpy(out + frames * kPs3FrameBytes, ps3_outgoing.front().data(), kPs3FrameBytes);
        ps3_outgoing.pop_front();
    }
    if (frames) sent_ms.store(now_ms(), std::memory_order_relaxed);
    return frames;
}

const U3VoiceApi api_table = {2, take, put, set_muted, muted, reset, talking, volume, set_volume, stop, put_ps3, take_ps3};

// UNCHARTED_VOICE_TEST=1: a thread takes the frames every 20 ms (with UNCHARTED_VOICE_LOOPBACK=1 you hear yourself
// about 100 ms late): the microphone, gate, push to talk, own mute, codec, jitter buffer and playback without the helper
[[maybe_unused]] const bool test_thread = [] {
    if (!std::getenv("UNCHARTED_VOICE_TEST")) return false;
    std::thread([] {
        uint8_t buf[2048];
        uint16_t seq;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            take(buf, sizeof buf, &seq);
        }
    }).detach();
    return true;
}();

}  // namespace

extern "C" const U3VoiceApi *uncharted_u3_voice(void) { return &api_table; }
