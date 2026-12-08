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
    void set_ps3_u2(const std::vector<fs::path> &folders, bool scan = true);
    std::vector<std::string> speech_langs() const;       // the PS3 disc's <lang>-mp.psarc languages
    std::vector<std::string> ps4_speech_langs() const;   // the PS4 copy's <lang>_ps4.psarc languages (what the game offers)
    std::vector<std::pair<std::string, std::string>> placeholders(const fs::path &out) const;
    std::string describe() const;
    // every file a PS3 input read opened (the "keep only the PS3 files updates need" record)
};

// What stops a full import. With unknown_net18, a net18.bin version this release does not know (and no remap made on
// this PC) is not one of them: its message goes there instead, and the recipe holds the steps that read it.
std::vector<std::string> full_import_problems(Inputs &inp, std::string *unknown_net18 = nullptr);
// a newer layout of the server's net18.bin, adapted on this PC (net18adapt.cpp): makes <new_usrdir>/net18-remap.json
// from one of the known versions in `bases`; "" when made (or not needed), else why not
std::string adapt_net18(const fs::path &new_usrdir, const std::vector<fs::path> &bases);
// that file's text when it is there and made for the net18.bin with this sha256
std::optional<std::string> local_net18_remap_text(const fs::path &usrdir, const std::string &sha);
// The net18.bin versions imports on this PC finished with (accepted, or adapted here), kept as bases for adapt_net18:
// the game overwrites its own copy in RPCS3 and each download replaces the last, so without them a layout change could
// find no known version left on the PC. <data>/servers/known-net18/<sha256>/net18.bin (with net18-remap.json when it
// was adapted here), the newest KNOWN_NET18_KEPT only (about 550 KB each).
constexpr size_t KNOWN_NET18_KEPT = 4;
fs::path known_net18_store(const fs::path &data);
void remember_net18(const fs::path &store, const fs::path &usrdir);   // the net18.bin in usrdir (errors are logged)
std::vector<fs::path> remembered_net18(const fs::path &store);       // their net18.bin files, newest first
// The net18.bin files on this PC adapt_net18 may adapt a new layout from (it skips any that is not a known version):
// this server's copy (own_usrdir), the remembered ones (newest first), the player's RPCS3 game data (rpcs3_usrdir, ""
// none) and every other server's copy under <data>/servers.
std::vector<fs::path> known_net18_bases(const fs::path &data, const fs::path &own_usrdir, const fs::path &rpcs3_usrdir);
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
    std::vector<std::pair<std::string, std::string>> env;   // extra environment of the steps
};
int rebuild_overlays(const RecipeArgs &a, const std::function<void(const std::string &)> &out_line);

// PS3 files this process opened under the recorded roots (ps3keep: <data>/ps3-reads.txt)
void record_reads(const std::vector<fs::path> &roots, const fs::path &log_path);
void note_read(const fs::path &p);

}  // namespace u3imp

namespace u3imp {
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

// The steps a run holds while the server's net18.bin is a version this release does not know (and could not be adapted
// on this PC): they keep their files and step records as the last run left them, and run again once a known version is
// there (their fingerprint then differs). See held_steps in recipe.cpp for the rule.
struct Hold {
    std::map<std::string, std::string> steps;   // step id -> why it is held
    std::set<std::string> files;                // the files the held steps keep as they are (relative to the recipe folder)
};
// steps: the recipe's steps (ORDER.txt order); records: _recipe/state.json "steps"; reference_files: the files of
// recipe/manifest.tsv as the recipe names them (work/<overlay>/<path>)
Hold held_steps(const std::vector<Value> &steps, const Value &records, const std::vector<std::string> &reference_files);
bool reads_net18(const Value &step);   // the step reads the server's net18.bin (DATA2_READS, "fingerprint_inputs")
std::string server_data_digest(const fs::path &usrdir);   // the files of a server's game data a set depends on
Value step_records(const fs::path &out, const std::vector<std::string> &ids);   // from <out>/_recipe/state.json
void put_step_records(const fs::path &out, const Value &recs);                // null removes a record
}  // namespace u3imp
