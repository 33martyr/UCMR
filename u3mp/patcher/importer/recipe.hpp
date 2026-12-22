// importer/recipe.hpp: the overlay recipe (see recipe.cpp).
#pragma once
#include "importer.hpp"

#include <map>
#include <set>

namespace u3imp {

// u3mp/patcher (recipe/, tools/, build/ ...): the folder above u3import.exe's importer/ folder in a checkout, or
// u3mp/patcher of the launcher package
fs::path patcher_dir();
fs::path recipe_dir();
fs::path tools_dir();
std::string recipe_version();   // recipe/VERSION

// u3import notes the decrypted PS3 EBOOT it reads once, before any folder scan: an EBOOT.elf with 1.19's exact size
// (known_builds.h) lets add_ps3_u3 take Uncharted 3 folders whose title is in a language it does not read
extern bool g_ps3_elf_119;
void note_ps3_elf(const std::string &path);

std::map<std::string, Value> parse_sfo(const fs::path &path);
std::optional<fs::path> find_sfo(const fs::path &folder);

// The validated input folders (recipe_lib.Inputs)
struct Inputs {
    std::optional<fs::path> ps4, ps4_update;
    std::map<std::string, Value> ps4_sfo;
    std::map<std::string, fs::path> ps3;                         // kind (disc, update, data2, dlcmaps) -> USRDIR
    std::map<std::string, std::map<std::string, std::string>> ps3_sfo;
    std::optional<fs::path> u2;
    std::map<std::string, std::string> u2_sfo;
    std::vector<std::string> problems, notes;
    // The DLC map packs: the folders they are taken from (pack order, each once; ps3["dlcmaps"] is the first) and the
    // packs found (bit n-1 = dlc-map<n>; a Game of the Year disc's goty-dlc.psarc counts as all four). A missing pack
    // is left out of the import (its levels and sounds are skipped), never an error.
    std::vector<fs::path> dlc_dirs;
    unsigned dlc_packs = 0;
    bool dlc_goty = false;   // the packs come from the disc's goty-dlc.psarc
    std::map<std::string, std::map<std::string, std::string>> sfo_of;   // PARAM.SFO values of the DLC folders seen
    void choose_dlc(const std::vector<fs::path> &roots, const std::vector<fs::path> &seen);
    std::string dlc_value() const;   // PS3_DLCMAPS: the DLC folders, '|' between them

    void set_ps4(const fs::path &folder, const fs::path &update = {});
    void add_ps3_u3(const std::vector<fs::path> &folders, bool scan = true);
    // what the disc and the update found lack of the archives every import reads: "<path> is missing / can't be read /
    // is cut off", one per archive; empty when both are whole
    std::vector<std::string> archive_problems() const;
    void set_ps3_u2(const std::vector<fs::path> &folders, bool scan = true);
    std::vector<std::string> speech_langs() const;       // the PS3 disc's <lang>-mp.psarc languages
    std::vector<std::string> ps4_speech_langs() const;   // the PS4 copy's <lang>_ps4.psarc languages (what the game offers)
    std::vector<std::pair<std::string, std::string>> placeholders(const fs::path &out) const;
    std::string describe() const;
    // every file a PS3 input read opened (the "keep only the PS3 files updates need" record)
};

// What stops a full import: no game data folder, or one without net18.bin or actor-parts-7.psarc. Every version of the
// server's net18.bin is taken.
std::vector<std::string> full_import_problems(Inputs &inp);
std::vector<fs::path> scan_dirs(const std::vector<fs::path> &roots, int max_depth = 4);
// u3import --ps3-values ... (recipe step ps3-values, ps3values.cpp): the helper's PS3-only values file
int ps3values_main(const std::vector<std::string> &v);

// rebuild_overlays: the recipe over the input folders into `out`; returns its exit code (0, 1 failed steps, 2 inputs)
struct RecipeArgs {
    std::string ps4, ps4_update;
    std::vector<std::string> ps3_u3, ps3_u2;
    std::string out, only, from, skip, speech_langs = "english";
    bool force = false, dry_run = false, continue_on_error = false, all_files = false, allow_missing_u2 = false, allow_partial_inputs = false;
    int jobs = 0;
    // the import (u3import without --server-only): no_server_data = a DATA2 folder found among ps3_u3 (RPCS3's, a
    // download) is not read; data2 = the import's own stand-in (net18.bin = the PS3 1.19 update's net.bin), "" none
    bool no_server_data = false;
    std::string data2;
    std::vector<std::pair<std::string, std::string>> env;   // extra environment of the steps
};
int rebuild_overlays(const RecipeArgs &a, const std::function<void(const std::string &)> &out_line);

// PS3 files this process opened under the recorded roots (ps3keep: <data>/ps3-reads.txt)
void record_reads(const std::vector<fs::path> &roots, const fs::path &log_path);
void note_read(const fs::path &p);

}  // namespace u3imp

namespace u3imp {
// in the failure of a step that kept the earlier file of everything it could not make (u3::EXIT_FILES_KEPT)
inline constexpr const char *FILES_KEPT = "earlier files kept";
// (step id, fingerprint without the player's inputs) of every step in ORDER.txt (maintainer checks)
std::vector<std::pair<std::string, std::string>> step_fingerprints();
}  // namespace u3imp

namespace u3imp {
// maintainers: a rebuilt output folder against recipe/manifest.tsv (u3import --verify-output <out> [--report <tsv>])
int verify_output(const fs::path &out, const fs::path &report);
}  // namespace u3imp

namespace u3imp {
void recipe_list();   // the step table (u3import --recipe --list)

// The part of an import in `out` (a recipe folder) that depends on the community server's game data (DATA2): the
// steps and the files they recorded (relative to out), with the 'am' actor paks a server's actor-parts-7.psarc can
// give (actor_parts: that archive of every server known on this PC). The server sets keep these per server.
struct ServerPart {
    std::vector<std::string> steps, files;
};
ServerPart server_part(const fs::path &out, const std::vector<fs::path> &actor_parts);

std::string server_data_digest(const fs::path &usrdir);   // the files of a server's game data a set depends on
Value step_records(const fs::path &out, const std::vector<std::string> &ids);   // from <out>/_recipe/state.json
void put_step_records(const fs::path &out, const Value &recs);                // null removes a record
}  // namespace u3imp
