// orbis_check.cpp - checks that a new orbis release still does what the launcher needs of it (launcher-qt/native/core.cpp,
// "the player's own PS4 packages"), before the workflow orbis-update.yml proposes it.
//
//   orbis_check <orbis program> <version> <empty folder for its files>
//
// It writes a tiny package of its own, with a param.sfo and no game files, and runs the launcher's commands on it: the
// version, "info --json" and "list --json" with the fields the launcher reads, and "extract -o --resume" (with
// --metadata-only, as there is no filesystem to open). A package with
// a filesystem can't be made here, so unpacking a real dump package stays a check by hand.
// Build: clang++ -std=c++20 -Ilauncher-qt/native tools/orbis_check.cpp -o orbis_check
#include "json.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>
#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace fs = std::filesystem;
using json::Value;

namespace {

int failures = 0;
void check(bool ok, const std::string &what, const std::string &seen = "") {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) {
        ++failures;
        if (!seen.empty()) std::printf("     got: %s\n", seen.substr(0, 600).c_str());
    }
}

// numbers in a file being built: big-endian in the package, little-endian in param.sfo
void put(std::string &s, size_t at, uint64_t value, int bytes, bool big) {
    if (s.size() < at + bytes) s.resize(at + bytes, '\0');
    for (int i = 0; i < bytes; ++i) s[at + (big ? bytes - 1 - i : i)] = (char)(value >> (8 * i));
}

std::string param_sfo(const std::vector<std::pair<std::string, std::string>> &fields) {
    std::string index, keys, data;
    for (auto &[key, text] : fields) {
        const size_t at = index.size(), room = (text.size() + 4) & ~size_t(3);
        put(index, at, keys.size(), 2, false);
        put(index, at + 2, 0x0204, 2, false);   // a text
        put(index, at + 4, text.size() + 1, 4, false);
        put(index, at + 8, room, 4, false);
        put(index, at + 12, data.size(), 4, false);
        keys += key + '\0';
        data += text + std::string(room - text.size(), '\0');
    }
    keys.resize((keys.size() + 3) & ~size_t(3), '\0');
    std::string sfo("\0PSF", 4);
    put(sfo, 4, 0x101, 4, false);
    put(sfo, 8, 20 + index.size(), 4, false);
    put(sfo, 12, 20 + index.size() + keys.size(), 4, false);
    put(sfo, 16, fields.size(), 4, false);
    return sfo + index + keys + data;
}

std::string package(const std::string &sfo) {   // a header, one entry (0x1000: param.sfo) and its bytes
    std::string p(0x4000, '\0');
    put(p, 0x000, 0x7f434e54, 4, true);
    put(p, 0x00c, 1, 4, true);
    put(p, 0x010, 1, 4, true);
    put(p, 0x016, 1, 2, true);
    put(p, 0x018, 0x2000, 4, true);   // the entry table
    p.replace(0x040, 36, "XX0000-TEST00000_00-UCMRORBISCHECK00");
    put(p, 0x430, p.size(), 8, true);
    put(p, 0x2000, 0x1000, 4, true);
    put(p, 0x2010, 0x3000, 4, true);
    put(p, 0x2014, sfo.size(), 4, true);
    return p.replace(0x3000, sfo.size(), sfo);
}

std::string read(const fs::path &file) {
    std::ifstream f(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

std::string in_quotes(const std::string &s) { return "\"" + s + "\""; }   // our own paths: no quotes inside

std::pair<int, std::string> run(const std::string &orbis, const std::string &args, const fs::path &folder) {
    const fs::path out = folder / "out.txt";
    std::string line = in_quotes(orbis) + " " + args + " > " + in_quotes(out.string()) + " 2>&1";
#ifdef _WIN32
    const int code = std::system(in_quotes(line).c_str());
#else
    const int status = std::system(line.c_str());
    const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
    return {code, read(out)};
}

Value answer(const std::string &text) {   // the JSON in it, as the launcher takes it (core.cpp orbis_json)
    Value v;
    const size_t from = text.find('{'), to = text.rfind('}');
    if (from == std::string::npos || to == std::string::npos || to < from || !json::parse(text.substr(from, to - from + 1), v))
        return Value::object();
    return v;
}

std::string field(const Value *v, const char *key) {
    const Value *f = v ? v->get(key) : nullptr;
    return f && f->kind == Value::String ? f->s : "";
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: orbis_check <orbis program> <version> <empty folder>\n");
        return 2;
    }
    const std::string orbis = argv[1], version = argv[2];
    const fs::path folder = argv[3];
    fs::create_directories(folder);
    const std::string sfo = param_sfo({{"APP_VER", "01.02"}, {"CATEGORY", "gp"}, {"CONTENT_ID", "XX0000-TEST00000_00-UCMRORBISCHECK00"},
                                       {"TITLE", "Check"}, {"TITLE_ID", "TEST00000"}});
    std::ofstream(folder / "check.pkg", std::ios::binary) << package(sfo);
    std::ofstream(folder / "not-a.pkg", std::ios::binary) << "hello";
    const std::string pkg = in_quotes((folder / "check.pkg").string());

    auto r = run(orbis, "--version", folder);
    check(r.first == 0 && r.second.find(version) != std::string::npos, "--version says " + version, r.second);

    r = run(orbis, "info " + pkg + " --json", folder);
    Value info = answer(r.second);
    const Value *app = info.get("application");
    check(r.first == 0 && field(app, "title") == "Check" && field(app, "title_id") == "TEST00000" &&
              field(app, "app_version") == "01.02" && field(app, "category") == "gp",
          "info --json: application title, title_id, app_version, category", r.second);

    r = run(orbis, "info " + in_quotes((folder / "not-a.pkg").string()) + " --json", folder);
    check(r.first != 0 && !answer(r.second).get("application"), "info --json refuses a file that is no package", r.second);

    // no filesystem in it: the launcher reads such a list as "locked to the console"
    r = run(orbis, "list " + pkg + " --json", folder);
    Value list = answer(r.second);
    bool found = false, game_files = false;
    if (const Value *items = list.get("items"))
        for (auto &item : items->items) {
            const Value *size = item.get("size");
            game_files = game_files || field(&item, "source") == "filesystem";
            found = found || (field(&item, "path") == "sce_sys/param.sfo" && field(&item, "kind") == "file" &&
                              field(&item, "source") == "metadata" && size && size->kind == Value::Int && size->i == (long long)sfo.size());
        }
    check(found && !game_files, "list --json: items with path, kind, source, size", r.second);

    const fs::path to = folder / "unpacked";
    for (const char *time : {"extract -o --resume", "extract -o --resume into the same folder"}) {
        r = run(orbis, "extract " + pkg + " -o " + in_quotes(to.string()) + " --resume --metadata-only", folder);
        check((r.first == 0 || r.first == 3) && read(to / "sce_sys" / "param.sfo") == sfo, time, "exit " + std::to_string(r.first) + ": " + r.second);
    }
    std::printf(failures ? "%d checks failed\n" : "all checks passed\n", failures);
    return failures ? 1 : 0;
}
