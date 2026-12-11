// importer/levels.cpp: Uncharted 2 level paks (pak22), PS3 -> PS4.
//
// Two kinds, told apart by their items:
//   * stage (background) paks: PM_COLLECTION_2 / BACKGROUND_SECTION geometry, materials, textures, light, visibility,
//     collision and water -> the Uncharted 3 stage converter (dctools: stageplan, ps4mats, ps4stage) with the U2
//     differences (u3::g_u2). Materials come from the retail PS4 U2 paks: the one of the same name, else the closest.
//   * data paks ('-ingame10', '-npc'): spawners, regions, splines, nav meshes, the feature db -> dctools ps4ingame with
//     the U2 differences.
//   * community-made packages that mix these: a stage pak with level data (the data goes to its own data pak) and
//     packages holding art groups (each art group becomes an actor27 package its levels load, see add_art).
#include <algorithm>

#include "ndpak.hpp"
#include "ps4ingame.hpp"
#include "slicepak.hpp"
#include "u2conv.hpp"

namespace u2imp {
namespace {

const std::set<std::string> STAGE_TYPES = {"PM_COLLECTION_2", "BACKGROUND_SECTION"};
const std::set<std::string> DATA_TYPES = {"SPAWNER_GROUP", "REGION_TREE", "FEATURE_DB_2", "SPLINE_TABLE", "NAV_MESH_1", "TAG_INT"};
// a pak of only these items is a data pak too
const std::set<std::string> DATA_ONLY = {"LEVEL_INFO_1", "PAK_LOGIN_TABLE", "VRAM_DESC_TABLE", "TAG_INT",
                                         "SPLINE_TABLE", "LEVEL_OFFSET_1", "DEBUG_INFO_1", "LEVEL_PATS_1"};

std::string kind(const std::set<std::string> &types) {
    for (const std::string &t : types)
        if (STAGE_TYPES.count(t)) return "stage";
    bool data = true;
    for (const std::string &t : types) {
        if (DATA_TYPES.count(t)) return "data";
        data = data && DATA_ONLY.count(t);
    }
    return data ? "data" : "other";
}

std::string joined(const std::set<std::string> &s) {
    std::string o;
    for (const std::string &x : s) o += (o.empty() ? "" : ", ") + x;
    return o;
}

}  // namespace

std::vector<std::string> convert_stage(const Context &c, const u3::Pak &p, const fs::path &src, const fs::path &out);   // stage.cpp

std::vector<std::string> convert_level(const Context &c, const fs::path &src, const fs::path &out, LevelParts *parts) {
    std::unique_ptr<u3::Pak> p;
    try {
        p = std::make_unique<u3::Pak>(src);
    } catch (const std::exception &e) {
        throw Unsupported(std::string("pak layout: ") + e.what());
    }
    std::set<std::string> types;
    for (const auto &it : p->items) types.insert(it.type);
    const fs::path dir = out.parent_path();
    const std::string stem = S(out.stem());
    auto put = [&](const fs::path &to, const Bytes &b) {
        const fs::path tmp = S(to) + ".tmp";
        write_bytes(tmp, b);
        std::error_code ec;
        fs::rename(tmp, to, ec);
        if (ec) throw std::runtime_error("cannot write " + S(to) + ": " + ec.message());
    };
    // the data pak of `p` (its spawners, regions, splines, nav meshes, feature db) written to `to`
    auto write_data = [&](const fs::path &to, bool data_only, std::vector<std::string> &notes) {
        Bytes data;
        try {
            data = u3::ps4ingame_convert(*p, {}, {}, c.drop_navmesh, {}, data_only);
        } catch (const u3::NavMeshUnsupported &e) {
            throw Unsupported(e.what());
        }
        if (c.drop_navmesh && !p->items_of("NAV_MESH_1").empty())
            notes.push_back(fmt("%zu NAV_MESH_1 left out (drop_navmesh)", p->items_of("NAV_MESH_1").size()));
        u3::Pak check(data, S(to));   // a broken writer result fails here
        put(to, data);
    };
    // A level package that holds art groups (community-made packages; the games' own level packages hold none: their
    // art groups are actor27 packages, which a level loads with its 'actor' lines). Each art group becomes such an
    // actor package: the PS4 game's of that name (PS4 first), one the import has already, or the art group cut out of
    // this package and converted as the import converts actors (to <main>/actor27/ps4). One the actor converter has no
    // conversion for (ARTGROUP_DATA +4 not 1): its meshes as a stage package '<package>--<art group>.pak', drawn as
    // static geometry where the level places it.
    const fs::path actor_dir = dir.parent_path().parent_path() / "actor27" / "ps4";
    std::vector<fs::path> written;   // to remove when the package falls back to a stage
    auto add_art = [&](const std::string &art, std::vector<std::string> &notes, size_t &shipped, size_t &staged) {
        if (c.ps4->has("actor27/" + art + ".pak")) {
            shipped++;
            parts->actors.push_back(art);
            return;
        }
        if (parts->have_actor && parts->have_actor(art)) {
            parts->actors.push_back(art);
            return;
        }
        const fs::path tmp = c.work / "level-art", piece = tmp / P(art + ".pak");
        std::error_code ec;
        fs::create_directories(tmp, ec);
        try {   // the items of the package it was made as (its own login table); else (none: q's own) its own pages
            Bytes b;
            try {
                b = u3::slicepak::slice_art_items(*p, art);
            } catch (const std::exception &) {
            }
            if (b.empty()) {
                b = u3::slicepak::slice_art(*p, art);
                if (u3::slicepak::arts(u3::Pak(b, art)) != std::vector<std::string>{art}) throw std::runtime_error("its pages hold other art groups");
            }
            write_bytes(piece, b);
        } catch (const std::exception &e) {
            throw Unsupported("art group " + art + ": " + e.what());
        }
        Context ca = c;   // the actor converter writes under main/actor27/ps4: here into the scratch folder
        ca.main = tmp / "out";
        Entry e;
        e.key = "actor27/" + art + ".pak";
        e.name = art + ".pak";
        e.source = "server";
        e.path = piece;
        Converted r;
        try {
            r = convert_actor(ca, e, piece);
        } catch (const Unsupported &x) {
            const std::string f = stem + "--" + art + ".pak";
            try {
                const u3::Pak sp(piece);
                for (const std::string &n : convert_stage(c, sp, piece, dir / P(f))) (void)n;
            } catch (const std::exception &y) {
                throw Unsupported("art group " + art + ": " + x.what() + "; as a stage: " + y.what());
            }
            fs::remove(piece, ec);
            written.push_back(dir / P(f));
            parts->files.push_back(f);
            staged++;
            notes.push_back(art + " as a stage package (" + x.what() + ")");
            return;
        } catch (const std::exception &x) {
            throw std::runtime_error("art group " + art + ": " + x.what());
        }
        fs::create_directories(actor_dir, ec);
        const fs::path to = actor_dir / P(art + ".pak");
        fs::rename(ca.main / P(r.rel), to, ec);
        if (ec) throw std::runtime_error("cannot write " + S(to) + ": " + ec.message());
        fs::remove(piece, ec);
        written.push_back(to);
        parts->actors.push_back(art);
        parts->converted.push_back(art);
        notes.push_back(art + " converted" + (r.notes.empty() ? "" : " (" + r.notes[0] + ")"));
    };
    std::vector<std::string> arts;   // each once, in the package's order
    for (const std::string &a : u3::slicepak::arts(*p))
        if (std::find(arts.begin(), arts.end(), a) == arts.end()) arts.push_back(a);
    std::set<std::string> data;   // the level data items a stage or art package also holds
    for (const std::string &t : {"SPAWNER_GROUP", "REGION_TREE", "FEATURE_DB_2"})
        if (types.count(t)) data.insert(t);
    std::set<std::string> all;
    for (const std::string &t : types)
        if (DATA_TYPES.count(t)) all.insert(t);
    auto art_groups = [&](std::vector<std::string> &notes) {
        size_t shipped = 0, staged = 0;
        for (const std::string &a : arts) add_art(a, notes, shipped, staged);
        notes.push_back(fmt("%zu art groups as actor packages (%zu the PS4 game's, %zu converted), %zu as stage packages",
                            parts->actors.size(), shipped, parts->converted.size(), staged));
        if (types.count("NET_ART_ALIAS")) notes.push_back("NET_ART_ALIAS left out");
    };
    // a package of art groups (and maybe level data); without parts (the import's own packages) as before
    if (parts && !arts.empty() && !types.count("BACKGROUND_SECTION")) {
        std::vector<std::string> notes = {"art"};
        if (!data.empty()) {   // the level data keeps the package's name
            write_data(out, true, notes);
            notes.push_back("level data (" + joined(all) + ") in " + S(out.filename()));
            art_groups(notes);
            return notes;
        }
        try {   // only art groups: no package file of its own, its levels load the actor packages
            parts->own_file = false;
            art_groups(notes);
        } catch (const std::exception &e) {
            // An art group that cannot be cut out or converted: the package is converted as a stage, as before (its
            // art groups drawn as static geometry), with the reason in its notes.
            std::error_code ec;
            for (const fs::path &w : written) fs::remove(w, ec);
            *parts = LevelParts{parts->have_actor};
            if (!types.count("PM_COLLECTION_2")) throw;
            notes = {"stage", std::string("art groups not converted (") + e.what() + "): the package as a stage"};
            try {
                for (const std::string &n : convert_stage(c, *p, src, out)) notes.push_back(n);
            } catch (const std::exception &x) {
                throw std::runtime_error(std::string(e.what()) + "; as a stage: " + x.what());
            }
        }
        return notes;
    }
    const std::string k = kind(types);
    if (k == "stage") {
        if (!data.empty() && !parts) throw Unsupported("stage pak with level data items (" + joined(all) + ")");
        std::vector<std::string> notes = {k};
        for (const std::string &n : convert_stage(c, *p, src, out)) notes.push_back(n);
        // A stage pak that also holds level data (community-made packages; every PS3 and PS4 game pak keeps them
        // apart, '<level>' and '<level>-ingame10'): its data items go to their own data pak, as the games ship them.
        if (!data.empty()) {
            const std::string f = stem + "-ingame10.pak";
            write_data(dir / P(f), true, notes);
            parts->files.push_back(f);
            notes.push_back("level data (" + joined(all) + ") in " + f);
        }
        if (!arts.empty() && parts) art_groups(notes);
        return notes;
    }
    if (k == "data") {
        std::vector<std::string> notes = {k};
        write_data(out, false, notes);
        return notes;
    }
    throw Unsupported("unknown level pak kind (items: " + joined(types) + ")");
}

}  // namespace u2imp
