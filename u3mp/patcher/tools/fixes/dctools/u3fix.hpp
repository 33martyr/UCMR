// dctools/u3fix.hpp: the steps of u3fix.exe (see u3fix.cpp)
#pragma once
#include "dc.hpp"
#include "json.h"   // launcher-qt/native/json.h: JSON values, parse, Python-style quoting

#include <optional>

namespace u3 {

fs::path upath(const std::string &utf8_path);

// a step's exit code: some of its files could not be made, and each of those has its earlier file still in place
// (actors, levels: one separate file per row). An update of an import goes on with it (recipe.cpp, u3import.cpp)
constexpr int EXIT_FILES_KEPT = 4;

// the PS4 game as the recipe reads it: the game folder with its update folder laid over it (the U3PS4V3 list of the
// update, u3import.cpp ps4_manifest; recipe.cpp and the steps); fixlib.cpp says how a path resolves
void ps4_view_set(const fs::path &root, const fs::path &manifest);
bool ps4_exists(const std::string &path);
std::vector<fs::directory_entry> ps4_dir(const std::string &path);
std::vector<fs::path> ps4_files(const std::string &path);

// --ps3-dlcmaps: the folders the import takes the DLC map packs from, '|' between them (recipe.cpp choose_dlc; one
// folder as before). dir_list splits it; first_with = <folder>/<name> of the first folder that has that file, else ""
std::vector<std::string> dir_list(const std::string &list);
std::string first_with(const std::string &list, const std::string &name);

// --flag and --name value arguments
struct Args {
    Args(const std::vector<std::string> &argv, const std::set<std::string> &flags, const std::set<std::string> &values);
    bool has(const std::string &f) const { return set.count(f) != 0; }
    std::string need(const std::string &k) const;
    std::string get(const std::string &k, const std::string &def) const;
    std::set<std::string> set;
    std::map<std::string, std::string> val;
};

// helpers of the steps that replaced Python scripts (their messages and files stay as the scripts made them)
std::string md5_hex(const Bytes &data);
void copy2(const fs::path &src, const fs::path &dst);   // shutil.copy2: the bytes and the modification time
// an old backup folder <dir>/<overlay>/<file> of replaced level / actor paks: its files and folders removed, links never
// entered; the bytes freed
uint64_t drop_backup_folder(const fs::path &dir);
bool game_running(bool name_contains = false);          // a process uncharted.exe (or one whose name contains it)
std::string win_path(std::string p);                    // the form os.path.abspath gives on Windows: '/' -> '\'
std::string pyhex(uint64_t v);                          // Python hex() / '%#x': 0x0, 0x1f
json::Value read_json(const fs::path &p);               // stops on a file that is not JSON
std::string json_dump_indent1(const json::Value &v);    // json.dump(v, f, indent=1)
uint16_t rd16le(const Bytes &d, uint64_t o);            // stops past the end (Python's struct.error)
uint32_t rd32le(const Bytes &d, uint64_t o);
uint64_t rd64le(const Bytes &d, uint64_t o);
uint32_t be32(const Bytes &d, uint64_t o);              // big endian, stops past the end
// Python str rules for a latin-1 text: whitespace (str.split / rstrip) and line breaks (str.splitlines)
bool py_space(unsigned char c);
std::vector<std::string> py_split(const std::string &s);
std::string py_rstrip(const std::string &s);
std::vector<std::string> py_splitlines(const std::string &s);

int remove_rpcn_page(const std::vector<std::string> &argv);   // tools/fixes/no-rpcn-menu/remove_rpcn_page.cpp
int world_levels(const std::vector<std::string> &argv);       // tools/fixes/world-levels/world_levels.cpp
int netgame_order(const std::vector<std::string> &argv);      // tools/fixes/netgame-order/netgame_order.cpp
int eula_box(const std::vector<std::string> &argv);           // tools/fixes/dctools/eula_box.cpp
int enemy_stall(const std::vector<std::string> &argv);        // tools/fixes/enemy-stall/apply_ss_option_defaults.cpp
int coop_desc(const std::vector<std::string> &argv);          // tools/fixes/coop-chars/apply_coop_desc_fix.cpp
int igc3_retargets(const std::vector<std::string> &argv);     // tools/fixes/airport-igc3/airport_igc3.cpp
int igc3_install(const std::vector<std::string> &argv);       // tools/fixes/airport-igc3/airport_igc3.cpp
int text1_merge(const std::vector<std::string> &argv);        // tools/fixes/text1-merge/merge_text1.cpp
int coop_audit(const std::vector<std::string> &argv);         // tools/fixes/coop-audit/apply_option_defaults_2.cpp
int registry_levels(const std::vector<std::string> &argv);    // tools/fixes/registry/run_mkregistry.cpp
int registry_final(const std::vector<std::string> &argv);     // tools/fixes/pak23-registry/apply_registry.cpp
int hair_key(const std::vector<std::string> &argv);           // tools/fixes/hat-chloe/apply_hair_key.cpp
int levels(const std::vector<std::string> &argv);             // tools/fixes/pak23-levels/levels.cpp
int actors(const std::vector<std::string> &argv);             // tools/fixes/actor33/build_actors.cpp
int convert_dc1(const std::vector<std::string> &argv);         // tools/fixes/dcconv/convert_dc1.cpp
int dc_recipes(const std::vector<std::string> &argv);          // tools/fixes/dcconv/apply_recipes.cpp
int sound_banks(const std::vector<std::string> &argv);         // tools/fixes/sound-banks/convert_banks.cpp
int part_modules(const std::vector<std::string> &argv);        // tools/fixes/part-emitters/build_part_modules.cpp
int audio_defs(const std::vector<std::string> &argv);          // tools/fixes/audio-defs/audio_defs.cpp
int music_streams(const std::vector<std::string> &argv);       // tools/fixes/music-streams/copy_music.cpp
int actors_hk(const std::vector<std::string> &argv);           // tools/fixes/actor33/actors_hk.cpp
// the PS4 vox-mp.bin with the Fort co-op entries of PS3 1.19 added and checked (tools/fixes/coop-vo/apply_vo.cpp)
Bytes fort_vox_mp(const std::string &ps4, const std::string &ps3_update, const std::string &speech_english);
// a character voice module (dc1/vox-mp/characters/*.bin, dc1/vox/characters/*.bin): PS3 -> PS4, and the line names of
// either (tools/fixes/coop-vo/apply_vo.cpp)
Bytes char_vox_ps4(const Bytes &ps3);
std::vector<std::string> char_vox_lines(const Bytes &module);
// the character voice modules of the PS3 1.19 update whose lines the PS4 module lacks (or that PS4 does not have), as
// PS4 modules (name without .bin, data), every line checked for its speech stream; and the PS3 modules.bin
struct CharVoxSet {
    std::vector<std::pair<std::string, Bytes>> modules;
    std::optional<Bytes> ps3_modules;
};
CharVoxSet char_vox_modules(const std::string &ps4, const std::string &ps3_update, const std::string &speech_english);
// modules.bin with the size words of those modules, and an entry (as PS3 1.19 has it) for each one it lacks
Bytes modules_with_char_vox(const Bytes &modules, const CharVoxSet &set);
int coop_voice2(const std::vector<std::string> &argv);         // tools/fixes/coop-voice2/apply_coop_vox.cpp
int elim_pic(const std::vector<std::string> &argv);            // tools/fixes/dctools/net_edits.cpp
int classic(const std::vector<std::string> &argv);             // tools/fixes/dctools/net_edits.cpp
int skins_net_names(const std::vector<std::string> &argv);     // tools/fixes/dctools/net_edits.cpp
int booster_table(const std::vector<std::string> &argv);       // tools/fixes/dctools/net_edits.cpp
std::string find_ffmpeg(const std::string &arg);         // --ffmpeg, RECIPE_FFMPEG, msys2, PATH (sound-banks/convert_banks.cpp)
Bytes sound_bank_convert(const Bytes &ps3, const std::string &ffmpeg, const fs::path &adsr_env, std::string &note);   // one bank (the U2 import)
Bytes sound_bank_add(const Bytes &ps4, const Bytes &ps3conv, const std::string &name, std::string &note);   // PS3 sounds the PS4 bank lacks
int eula_pages(const std::vector<std::string> &argv);          // tools/fixes/eula-batch/make_eula.cpp
int lab_registration(const std::vector<std::string> &argv);      // tools/fixes/dctools/lab_reg.cpp
bool net_is_ps3_order(const Dc &net, const std::string &net18);   // dctools/net_edits.cpp: netgame table in PS3 1.19 order
int maps_batch_dc(const std::vector<std::string> &argv);         // tools/fixes/dctools/lab_reg.cpp
int pakinfo(const std::vector<std::string> &argv);            // dctools/ndpak.cpp: a pak's summary (as ndpak.py prints it)

}  // namespace u3
