/* Voice chat of The Last of Us Remastered online. The game's own code is complete: it takes the microphone's stream from the
 * console's voice library, sends it to every player it is linked with, and hands each player's stream back. Only that
 * library is missing on a computer, so it is provided here on top of the voice chat Uncharted 3 uses (u3voice.h: the
 * microphone, Opus, playback, push to talk and the launcher's voice settings). */
#include "runtime.h"
#include "tlou/online.h"
#include "tlou/voice_stream.h"
#include "u3voice/u3voice.h"
#include <array>
#include <cstring>
#include <map>
#include <mutex>

using namespace tlou;
namespace {
enum PortType : int32_t { kMicrophone = 0, kPlayerIn = 2, kStreamOut = 4, kHeadset = 5 };
constexpr int32_t kNull = static_cast<int32_t>(0x804E0805), kNoPort = static_cast<int32_t>(0x804E0804);
constexpr int kPlayers = 32;
constexpr size_t kReadAtOnce = 0x180; /* the most the game takes from the microphone's stream per frame */

struct PortSettings { int32_t type; uint16_t threshold, muted; float volume; };
struct PortInfo { int32_t type, state; uint32_t *linked; uint32_t bytes, frame_bytes; uint16_t links, reserved; };
struct Port {
    int32_t type;
    int player; /* kPlayerIn: its place in the voice chat, or -1 */
    bool muted;
    float volume;
    VoiceStream stream;
};
std::mutex voice_lock;
std::map<uint32_t, Port> ports;
std::string microphone;
bool listening;
float launcher_volume = 1.0f; /* the volume from the launcher; the game's own volume is on top of it */

const U3VoiceApi &audio() { return *uncharted_u3_voice(); }
Port *port_at(uint32_t id) {
    const auto found = ports.find(id);
    return found == ports.end() ? nullptr : &found->second;
}

/* The game silences a player with the mark or, on the other team, with volume 0. */
void silence(const Port &port) {
    const bool quiet = port.muted || port.volume <= 0;
    if (port.player >= 0 && (audio().muted(port.player) != 0) != quiet) audio().set_muted(port.player, quiet);
}
ABI int32_t voice_init(const void *, uint32_t) {
    launcher_volume = audio().volume();
    return 0;
}
ABI int32_t voice_end() {
    const std::lock_guard<std::mutex> lock(voice_lock);
    ports.clear();
    microphone.clear();
    audio().stop();
    audio().set_volume(launcher_volume);
    listening = false;
    return 0;
}
ABI int32_t voice_create(uint32_t *id, const PortSettings *settings) {
    if (!id || !settings) return kNull;
    const std::lock_guard<std::mutex> lock(voice_lock);
    static uint32_t last;
    Port port{settings->type, -1, settings->muted != 0, settings->volume, {}};
    if (port.type == kPlayerIn) {
        std::array<bool, kPlayers> used{};
        for (const auto &[other, p] : ports) if (p.player >= 0) used[static_cast<size_t>(p.player)] = true;
        const auto place = std::find(used.begin(), used.end(), false);
        if (place != used.end()) port.player = static_cast<int>(place - used.begin());
    }
    silence(port);
    *id = ++last;
    ports.emplace(*id, std::move(port));
    return 0;
}
ABI int32_t voice_delete(uint32_t id) {
    const std::lock_guard<std::mutex> lock(voice_lock);
    const Port *port = port_at(id);
    if (!port) return kNoPort;
    if (port->player >= 0) audio().reset(port->player);
    ports.erase(id);
    return 0;
}
/* The game asks this once per frame, just before it reads: the microphone's new pieces are fetched here. It is only open
 * while another player is linked. */
void listen() {
    bool linked;
    {
        const std::lock_guard<std::mutex> lock(online_lock);
        linked = peers_linked();
    }
    if (linked) {
        uint8_t pieces[8 * 256];
        uint16_t number = 0;
        const int count = audio().take(pieces, sizeof pieces, &number);
        const uint8_t *at = pieces;
        for (int i = 0; i < count; at += 1 + *at, ++i)
            VoiceStream::write(microphone, static_cast<uint16_t>(number + i), {reinterpret_cast<const char *>(at + 1), *at});
    } else if (listening) {
        audio().stop();
        microphone.clear();
    }
    listening = linked;
}
/* Whole pieces only, so that one lost message loses nothing of the next. */
size_t ready() {
    size_t bytes = 0;
    while (bytes + VoiceStream::kHeader <= microphone.size()) {
        const size_t next = bytes + VoiceStream::kHeader + static_cast<uint8_t>(microphone[bytes + 1]);
        if (next > kReadAtOnce) break;
        bytes = next;
    }
    return bytes;
}
ABI int32_t voice_port_info(uint32_t id, PortInfo *info) {
    if (!info) return kNull;
    const std::lock_guard<std::mutex> lock(voice_lock);
    const Port *port = port_at(id);
    if (!port) return kNoPort;
    if (port->type == kStreamOut) listen();
    constexpr int32_t kRunning = 3;
    *info = {port->type, kRunning, nullptr, 0, 0, 0, 0};
    info->bytes = static_cast<uint32_t>(port->type == kStreamOut ? ready() : port->type == kPlayerIn ? VoiceStream::kLargest : 0);
    return 0;
}
ABI int32_t voice_read(uint32_t id, void *data, uint32_t *size) {
    if (!data || !size) return kNull;
    const std::lock_guard<std::mutex> lock(voice_lock);
    const Port *port = port_at(id);
    if (!port) return kNoPort;
    *size = port->type == kStreamOut ? static_cast<uint32_t>(std::min<size_t>(*size, microphone.size())) : 0;
    std::memcpy(data, microphone.data(), *size);
    microphone.erase(0, *size);
    return 0;
}
ABI int32_t voice_write(uint32_t id, const void *data, uint32_t *size, int16_t) {
    if (!data || !size) return kNull;
    const std::lock_guard<std::mutex> lock(voice_lock);
    Port *port = port_at(id);
    if (!port) return kNoPort;
    if (port->player < 0) return 0;
    port->stream.read({static_cast<const char *>(data), *size}, [port](uint16_t number, std::string_view packet) {
        std::string piece(1, static_cast<char>(packet.size()));
        piece += packet;
        audio().put(port->player, number, reinterpret_cast<const uint8_t *>(piece.data()), static_cast<int>(piece.size()), 1);
    });
    return 0;
}
ABI int32_t voice_set_mute(uint32_t id, bool on) {
    const std::lock_guard<std::mutex> lock(voice_lock);
    Port *port = port_at(id);
    if (!port) return kNoPort;
    port->muted = on;
    silence(*port);
    return 0;
}
ABI int32_t voice_set_mute_all(bool on) {
    const std::lock_guard<std::mutex> lock(voice_lock);
    for (auto &[id, port] : ports) {
        port.muted = on;
        silence(port);
    }
    return 0;
}
ABI int32_t voice_get_mute(uint32_t id, bool *on) {
    if (!on) return kNull;
    const std::lock_guard<std::mutex> lock(voice_lock);
    const Port *port = port_at(id);
    if (!port) return kNoPort;
    *on = port->muted;
    return 0;
}
ABI int32_t voice_set_volume(uint32_t id, float volume) {
    const std::lock_guard<std::mutex> lock(voice_lock);
    Port *port = port_at(id);
    if (!port) return kNoPort;
    port->volume = volume;
    silence(*port);
    if (port->type == kHeadset) audio().set_volume(launcher_volume * volume);
    return 0;
}
ABI int32_t voice_get_volume(uint32_t id, float *volume) {
    if (!volume) return kNull;
    const std::lock_guard<std::mutex> lock(voice_lock);
    const Port *port = port_at(id);
    if (!port) return kNoPort;
    *volume = port->volume;
    return 0;
}

const RuntimeExport exports[] = {
    {"sceVoiceInit", voice_init}, {"sceVoiceEnd", voice_end}, {"sceVoiceCreatePort", voice_create},
    {"sceVoiceDeletePort", voice_delete}, {"sceVoiceGetPortInfo", voice_port_info}, {"sceVoiceReadFromOPort", voice_read},
    {"sceVoiceWriteToIPort", voice_write}, {"sceVoiceSetMuteFlag", voice_set_mute}, {"sceVoiceSetMuteFlagAll", voice_set_mute_all},
    {"sceVoiceGetMuteFlag", voice_get_mute}, {"sceVoiceSetVolume", voice_set_volume}, {"sceVoiceGetVolume", voice_get_volume},
};
}  // namespace

uintptr_t runtime_tlou_voice_resolve(const char *name) { return RUNTIME_LOOKUP(exports, name); }
