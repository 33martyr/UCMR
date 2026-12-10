// importer/servers.hpp: the server sets of a multiplayer data folder (Uncharted 3 and 2), servers.cpp.
//
// The import converts some files from the community server's game data (DATA2: Uncharted 3's net18.bin, EULA pages,
// one actor archive and the optional Lab map packs; Uncharted 2's net-patch9.bin and spawn packages). Each server has
// its own copy of those files, so the player can switch the DNS back and forth without downloading again or importing
// again:
//
//   <data>/servers/<id>/data2/<title>DATA2/USRDIR   that server's game data (the download, or the old ps3-data2 folder)
//   <data>/servers/<id>/out/set.json                 the set: every file of the import that depends on it (relative to
//                                                    the import folder: path, present, size, sha256), the step records
//                                                    that go with them, the recipe id and the digest of the game-data
//                                                    files a set depends on (the player's own files there do not count)
//   <data>/servers/<id>/out/files/<path>            the files
//   <data>/servers/active.json                       {"id", "state": "active" | "switching"}: whose files the import
//                                                    folder holds; "switching" while files are being replaced
//
// <id> = "s" + the first 10 hex digits of the SHA-256 of the DNS text (no address is ever written), "local" for game
// data from the player's own RPCS3 folder (no DNS). The set's files are copies (steps edit files in place).
#pragma once
#include "importer.hpp"

#include <set>

namespace u3imp::servers {

std::string id_of(const std::string &dns);                    // "" -> "local"
fs::path folder(const fs::path &data, const std::string &id);   // <data>/servers/<id>

struct Entry {
    std::string rel, sha256;
    bool present = false;
    uint64_t size = 0;
};
struct Set {
    std::string id, recipe, data;   // recipe: the import's recipe id; data: digest of the game data it was made from
    std::vector<Entry> files;
    Value records = Value::object();   // the step / item records that go with the files (each game's own form)
    bool has(const std::string &rel) const;
};
std::optional<Set> load(const fs::path &data, const std::string &id);
// A new set from the files `rels` of `root` and every file the other sets name (missing ones recorded as absent), so all
// sets name the same files; replaces the server's old set. Written to out.new and renamed when complete, so an
// interrupted capture leaves the old set or none, never half of one.
Set capture(const fs::path &data, const std::string &id, const fs::path &root, const std::vector<std::string> &rels, const std::string &recipe,
            const std::string &data_digest, const Value &records);
// Adds files of `root` to an existing set: the active set, before a server phase rebuilds those files for another server.
// absent: files that are not in root (recorded as absent without looking). Returns false when there is no such set.
bool extend(const fs::path &data, const std::string &id, const fs::path &root, const std::vector<std::string> &rels,
            const std::vector<std::string> &absent = {});
void drop(const fs::path &data, const std::string &id);   // a set that can no longer be completed
// Puts a set's files into root: each one checked by sha256, written beside its place and renamed over it; absent ones
// deleted. Throws when a stored file is damaged (nothing more is replaced then).
void put_files(const fs::path &data, const Set &s, const fs::path &root);

struct Active {
    std::string id, state;
};
Active active(const fs::path &data);
void set_active(const fs::path &data, const std::string &id, const std::string &state);
// The set an import (no server contact, no DNS) keeps and whose game data copy already on this PC it reads: the one in
// place, else "local"
std::string import_id(const fs::path &data);

// A set into the import: active.json says "switching" while its files (put_files) and records (put_records, each
// game's own) replace the import's, then "active": a run cut off part-way leaves no doubt that no complete set is in place.
void activate(const fs::path &data, const fs::path &root, const Set &s, const std::function<void(const Value &)> &put_records);

// A server phase that builds a set on top of the import (the game's own steps run between begin and end):
//   build_begin  the active set keeps its copy of `part` (the files the run can change) before the run; the files below
//                `scan` are listed (relative to root) to tell files the run adds from files it changes
//   build_end    the new set (`files` and the previous set's files, as the import now holds them); the previous set
//                gets the files it lacks as absent, or is dropped when one of them was changed before it was kept
struct Build {
    std::string prev;               // the set that was in place ("" none)
    std::set<std::string> before;   // the files below scan before the run
};
Build build_begin(const fs::path &data, const fs::path &root, const fs::path &scan, const std::string &id, const std::vector<std::string> &part);
Set build_end(const fs::path &data, const fs::path &root, const std::string &id, const Build &b, std::vector<std::string> files,
              const std::string &recipe, const std::string &data_digest, const Value &records);

// The files (relative to root) whose content differs between the set that was in place (none: every file counts) and
// the one in place now, those only in the old set included: a game that runs the server phase itself (gow3_pc
// runtime_level_sync.cpp) asks for a restart only when it has already read one of them.
std::vector<std::string> changed(const std::optional<Set> &before, const Set &now);

}  // namespace u3imp::servers
