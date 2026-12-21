// maker.cpp - ucmr_ps4pkg, the PS4 update maker the launcher runs (launcher/native/core.cpp ps4pkg_make):
//   ucmr_ps4pkg --request <request.json>
// request.json: ps4_game, ps4_update (folders of the player's dump), u3_data (Uncharted 3's multiplayer import, whose
// state.json names the overlay folders), out (where the package goes; out/files/u3mp holds the helper's PS3 files the
// launcher wrote), root (the launcher's folder), optional time ("YYYYMMDDHHMM", default: now, local time). The project
// is written to out/"UCMR U3 PS4 1.03YYYYMMDDHHMM" (the patch version + the time of the make).
// Progress goes to stdout as "@PS4PKG {json}" lines (step, error, pkg).
//
// The update (a .gp4 project for the player's own PKG tool, gp4.h) holds, first one wins for a path:
//   1. big3-ps4_Shipping.elf: the player's retail executable + our helper (u3mp-ps4.link, ps4link.h), as a SELF
//   2. sce_sys/param.sfo: the dump's, as a patch (CATEGORY gp) one version above it
//   3. out/files: the helper's files (u3mp/...)
//   4. the multiplayer import's overlay folders, in their order (the converted PS3 maps and modes)
//   5. the update 1.02 folder (or the dump's folder when it holds the update already)
// A PS4 title keeps one update at a time, so everything goes into one update (u3mp/docs/PS4-PACKAGE-PLAN.md).
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "fself.h"
#include "image2elf.h"
#include "json.h"
#include "gp4.h"
#include "ps4link.h"
#include "sfo.h"

namespace fs = std::filesystem;
using namespace ps4pkg;

namespace {

// one progress line: @PS4PKG {"<key>": "<value>"} on a single line (the launcher reads it line by line)
void emit(const char *key, const std::string &value) {
    std::string v;
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') v += '\\', v += char(c);
        else if (c < 0x20) {
            char b[8];
            std::snprintf(b, sizeof b, "\\u%04x", c);
            v += b;
        } else v += char(c);
    }
    std::printf("@PS4PKG {\"%s\": \"%s\"}\n", key, v.c_str());
    std::fflush(stdout);
}

Bytes read_file(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.u8string());
    return Bytes(std::istreambuf_iterator<char>(f), {});
}

std::string text(const json::Value &v, const char *key) {
    const json::Value *f = v.get(key);
    return f && f->kind == json::Value::String ? f->s : "";
}

fs::path path_of(const std::string &s) { return fs::u8path(s); }

// "01.02" -> "01.03": the patch's version, one above the dump's
std::string next_version(const std::string &v) {
    if (v.size() != 5 || v[2] != '.') return "01.03";
    int major = std::stoi(v.substr(0, 2)), minor = std::stoi(v.substr(3, 2)) + 1;
    if (minor > 99) { minor = 0; ++major; }
    char b[8];
    std::snprintf(b, sizeof b, "%02d.%02d", major, minor);
    return b;
}

// What of a dump folder does not belong into the update: a top folder with a param.sfo of its own (an add-on such as
// NATHANDRAKEPACK1, which installs as its own package) and the earlier tools' leftovers on a maintainer's PC
bool left_out(const fs::path &root, const std::string &rel) {
    const size_t cut = rel.find('/');
    const std::string top = rel.substr(0, cut);
    std::error_code ec;
    if (cut != std::string::npos && top != "sce_sys" && fs::is_regular_file(root / fs::u8path(top) / "sce_sys" / "param.sfo", ec)) return true;
    return top == "backup" || top == "Claude outputs" || (rel.size() > 4 && rel.compare(rel.size() - 4, 4, ".gp4") == 0);
}

// adds every file below `root` that no earlier source gave (paths "/" separated, relative to the game folder)
void add_tree(std::map<std::string, PkgFile> &files, const fs::path &root, bool dump) {
    std::error_code ec;
    if (root.empty() || !fs::is_directory(root, ec)) return;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string rel = fs::relative(it->path(), root, ec).generic_u8string();
        if (ec || rel.empty() || (dump && left_out(root, rel))) continue;
        if (files.count(rel)) continue;
        PkgFile f;
        f.path = rel;
        f.source = it->path();
        files.emplace(rel, std::move(f));
    }
}

int make(const json::Value &req) {
    const fs::path game = path_of(text(req, "ps4_game")), update0 = path_of(text(req, "ps4_update")),
                   out = path_of(text(req, "out")), u3 = path_of(text(req, "u3_data")), root = path_of(text(req, "root"));
    std::error_code ec;
    const fs::path update = !update0.empty() && fs::is_directory(update0, ec) ? update0 : game;
    if (!fs::is_regular_file(game / "eboot.bin", ec)) throw std::runtime_error("the PS4 game folder has no eboot.bin: " + game.u8string());

    emit("step", "Reading the game's param.sfo");
    const fs::path sfo_path = fs::is_regular_file(update / "sce_sys/param.sfo", ec) ? update / "sce_sys/param.sfo" : game / "sce_sys/param.sfo";
    Sfo sfo = Sfo::load(read_file(sfo_path));
    const std::string content_id = sfo.get_string("CONTENT_ID").value_or(""),
                      version = next_version(sfo.get_string("APP_VER").value_or(""));
    if (content_id.size() != 36) throw std::runtime_error("param.sfo has no content id: " + sfo_path.u8string());
    sfo.set_string("CATEGORY", "gp");
    sfo.set_string("APP_VER", version);

    emit("step", "Making Uncharted 3's executable with the multiplayer helper");
    const Bytes link = read_file(root / "u3mp/patcher/ps4pkg/u3mp-ps4.link");
    Bytes elf;
    std::string tried;
    for (const fs::path &cand : {update / "big3-ps4_Shipping.elf", game / "big3-ps4_Shipping.elf", game / "backup/big3-ps4_Shipping.elf"}) {
        if (!fs::is_regular_file(cand, ec)) continue;
        try {
            elf = apply_link(retail_elf(read_file(cand), cand.u8string()), link);
            break;
        } catch (const std::exception &e) {
            tried += "\n" + cand.u8string() + ": " + e.what();
        }
    }
    if (elf.empty()) throw std::runtime_error("no usable big3-ps4_Shipping.elf (update 1.02's) in the dump" + tried);

    PkgProject spec;
    spec.content_id = content_id;
    const Bytes param_sfo = sfo.save();
    std::map<std::string, PkgFile> files;
    files["big3-ps4_Shipping.elf"] = PkgFile{"big3-ps4_Shipping.elf", {}, make_fself(elf)};
    files["sce_sys/param.sfo"] = PkgFile{"sce_sys/param.sfo", {}, param_sfo};

    emit("step", "Collecting the files");
    add_tree(files, out / "files", false);
    json::Value state;
    if (json::parse(std::string([&] { Bytes b = read_file(u3 / "state.json"); return std::string(b.begin(), b.end()); }()), state))
        if (const json::Value *o = state.get("overlays"))
            for (const auto &p : o->items)
                if (p.kind == json::Value::String) add_tree(files, path_of(p.s), false);
    add_tree(files, update, true);
    for (auto &f : files) spec.files.push_back(std::move(f.second));

    emit("step", "Writing the project (" + std::to_string(spec.files.size()) + " files)");
    // "UCMR U3 PS4 1.03YYYYMMDDHHMM": the patch version and the local time of this make, so several a day differ
    std::string when = text(req, "time");
    if (when.size() != 12 || when.find_first_not_of("0123456789") != std::string::npos) {
        const std::time_t t = std::time(nullptr);
        char b[16];
        std::strftime(b, sizeof b, "%Y%m%d%H%M", std::localtime(&t));
        when = b;
    }
    const fs::path project = out / fs::u8path("UCMR U3 PS4 " + (version[0] == '0' ? version.substr(1) : version) + when);
    fs::remove_all(project, ec);
    emit("pkg", write_project(spec, project).make_preferred().u8string());
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 3 || std::string(argv[1]) != "--request") {
        std::fprintf(stderr, "usage: ucmr_ps4pkg --request <request.json>\n");
        return 2;
    }
    try {
        const Bytes b = read_file(fs::u8path(argv[2]));
        json::Value req;
        if (!json::parse(std::string(b.begin(), b.end()), req) || !req.is_object()) throw std::runtime_error("request.json is damaged");
        return make(req);
    } catch (const std::exception &e) {
        emit("error", e.what());
        return 1;
    }
}
