// importer/u2conv.hpp: the converters of the Uncharted 2 import that work on paks and DC modules (levels, stage, actors,
// menu images, the net-patch module, the audio records), as the import calls them.
#pragma once
#include "u2import.hpp"

#include <functional>
#include <mutex>
#include <optional>

namespace u2imp {

// work/src/<name>: the PS3 paks written for the converters (u2import.cpp src_file, the twins in actors.cpp); held while
// one is checked and written (the conversions run on several threads)
std::mutex &src_files_lock();

struct Context {
    const PS3 *ps3 = nullptr;
    const PS4 *ps4 = nullptr;
    fs::path work;                  // <out>/work: caches
    fs::path main;                  // <out>/u2data/build/main
    std::string ps4_game, ps3_elf, objdump;
    bool drop_navmesh = false;
    bool server = false;            // converting a server's level packages (its own content: twins by texture too)
};

struct Converted {
    std::string rel;                // the output under build/main
    std::vector<std::string> notes;
};

// actor27 paks: skins (PS4 campaign twin first, else the PS3 skin on a PS4 template), props, animation paks, ragdolls.
// `src` is the PS3 pak on disk. Throws Unsupported when there is no conversion for its content.
Converted convert_actor(const Context &c, const Entry &entry, const fs::path &src);
// What convert_level made of a community-made package that mixes kinds (none given: such a package is Unsupported).
struct LevelParts {
    // an actor package the PS4 game or the import has already (its art group is not converted again)
    std::function<bool(const std::string &)> have_actor;
    bool own_file = true;                 // `out` written (false: the package was only art groups)
    std::vector<std::string> files;       // package files written next to `out`, in the order the level loads them
    std::vector<std::string> actors;      // its art groups, each loaded by an actor line of its levels (actor27)
    std::vector<std::string> converted;   // of those, the ones written here to <main>/actor27/ps4/<art group>.pak
};
// pak22 level paks (stage or data pak) -> out; returns the kind and notes. Throws Unsupported.
std::vector<std::string> convert_level(const Context &c, const fs::path &src, const fs::path &out, LevelParts *parts = nullptr);
// the PS3 net.pak menu images the PS4 net.pak lacks, as pak22/ps4/net-u2mp.pak; the image names (empty: nothing made)
extern const char *NETIMG_OUT_NAME;
extern const int NETIMG_VERSION;   // stored as a number, as the Python import did
std::vector<std::string> convert_net_images(const fs::path &ps3_net, const fs::path &ps4_net, const fs::path &out);
// pak22/ps4/particle.pak: the retail one with the particle materials PS4 effects name but it lacks (netimg.cpp); the
// materials added (0: none needed, nothing written)
extern const int PARTICLE_ALIASES_VERSION;
size_t particle_aliases(const fs::path &ps4_particle, const fs::path &out);
// dc1/ps4/net-patch9.bin from the PS3 server module: the converted module and its note
extern const char *NETPATCH_VERSION;
Bytes convert_net_patch(const Context &c, const Bytes &data, std::string &note);
// The lists net-patch9.bin gives the game (netpatch.cpp): the level packages it loads from the game data ({level,
// package}: the file is <package>.pak, '-ingame' packages <package>10.pak) and the pak diffs ({level, base, diff file}:
// the game's own pak22/<base>.pak patched with the downloaded pak22/<diff>). False: not a module with those lists.
struct ServerPackage {
    std::string level, package;
};
struct ServerDiff {
    std::string level, base, diff;
};
bool net_patch_lists(const Bytes &dc, std::vector<ServerPackage> &packages, std::vector<ServerDiff> &diffs);
std::optional<std::vector<std::string>> net_patch_skins(const Bytes &dc);   // the skins the actor list marks for download
// a pak patched with a pak diff (records {u32 kind, u32 length}: kind 1 = length bytes that follow, kind 0 = length
// bytes of the base from the u32 offset that follows; kind 0 length 0 ends it). Throws std::runtime_error on a bad diff.
Bytes apply_pak_diff(const Bytes &base, const Bytes &diff);
// dc1/ps4/audio.bin: the PS4 module (`ps4`) with the PS3 module's (`ps3`) falloff end of the multiplayer characters'
// foley (sound.cpp); throws std::invalid_argument for a module that is not a U2 DC module
extern const char *AUDIO_VERSION;
Bytes audio_records_convert(const Bytes &ps4, const Bytes &ps3, std::string &note);

}  // namespace u2imp
