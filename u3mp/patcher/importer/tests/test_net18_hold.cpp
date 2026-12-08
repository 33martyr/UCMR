// importer/tests/test_net18_hold.cpp: the import with a server net18.bin version the release does not know.
//
// 1. The recipe runner on a small made-up recipe (its own steps, game folders with only the marker files): with an
//    unknown net18.bin an update runs every step that does not depend on it and holds the ones that do (their files and
//    step records stay exactly as the last run left them); once the version is known the held steps run; a first
//    import with an unknown version builds everything else and leaves the held steps "not built yet".
// 2. The known versions kept on the PC (known_net18_store): newest first, only KNOWN_NET18_KEPT of them, a remap made
//    on the PC kept with its file, and known_net18_bases offers them to adapt_net18.
// 3. With --real <patcher> <USRDIR with the new net18.bin> <a known net18.bin> (maintainers, real game data): the new
//    version is adapted from the known one only because that one was remembered.
//
// The program is also the made-up recipe's step program: --write <file> <text>, --net <net18.bin> <file> and
// --append <file> <text> (once: an unchanged step that runs again finds its edit made).
//
// Build (from the repository root, as tools/build_importers_linux.sh builds u3import, without u3import.cpp):
//   clang++ -std=c++20 -O2 -Iu3mp/patcher/importer -Iu3mp/patcher/tools/fixes/dctools -Ilauncher-qt/native
//       u3mp/patcher/importer/tests/test_net18_hold.cpp <the importer sources but u3import.cpp> -o test_net18_hold
// Run it from a folder that is not next to u3mp/patcher (it finds the made-up recipe through U3MP_PATCHER).
#include "recipe.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <chrono>
#include <iostream>

using namespace u3imp;

namespace {

int g_failed = 0;
void check(bool ok, const std::string &what) {
    std::cout << (ok ? "ok   " : "FAIL ") << what << "\n";
    if (!ok) g_failed++;
}

std::string file_text(const fs::path &p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec) ? read_text(p) : std::string("<missing>");
}

void set_env(const char *k, const std::string &v) {
#ifdef _WIN32
    _putenv_s(k, v.c_str());
#else
    setenv(k, v.c_str(), 1);
#endif
}

// a PARAM.SFO with UTF-8 text values only
Bytes make_sfo(const std::vector<std::pair<std::string, std::string>> &kv) {
    std::string keys, vals;
    Bytes idx;
    auto put16 = [](Bytes &b, uint32_t v) { b.push_back(uint8_t(v)); b.push_back(uint8_t(v >> 8)); };
    auto put32 = [](Bytes &b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i))); };
    for (const auto &[k, v] : kv) {
        put16(idx, uint32_t(keys.size()));
        put16(idx, 0x0204);
        put32(idx, uint32_t(v.size() + 1));
        put32(idx, uint32_t(v.size() + 1));
        put32(idx, uint32_t(vals.size()));
        keys += k + '\0';
        vals += v + '\0';
    }
    while (keys.size() % 4) keys += '\0';
    Bytes out = {0, 'P', 'S', 'F'};
    put32(out, 0x101);
    put32(out, uint32_t(20 + idx.size()));
    put32(out, uint32_t(20 + idx.size() + keys.size()));
    put32(out, uint32_t(kv.size()));
    out.insert(out.end(), idx.begin(), idx.end());
    out.insert(out.end(), keys.begin(), keys.end());
    out.insert(out.end(), vals.begin(), vals.end());
    return out;
}

void touch(const fs::path &p, const std::string &text = "") {
    fs::create_directories(p.parent_path());
    write_text(p, text);
}

std::string fwd(const fs::path &p) {
    std::string s = S(p);
    for (char &c : s)
        if (c == '\\') c = '/';
    return s;
}

// the made-up recipe: a level step, the net18 reader dc-recipes, an edit of its file, a step that only reads it
// (ps3-values reads net18.bin and net.bin) and a sound step that has nothing to do with the server
void write_recipe(const fs::path &patcher, const std::string &self, const std::string &level_text, const std::string &skins_text,
                  const std::vector<std::string> &accepted) {
    touch(patcher / "recipe" / "VERSION", "9.9.9\n");
    touch(patcher / "recipe" / "manifest.tsv", "overlay\tpath\tsha256\noverlay-r3\tnet.bin\t-\n");
    fs::create_directories(patcher / "tools" / "fixes" / "t");
    std::string acc;
    for (const auto &h : accepted) acc += (acc.empty() ? "" : ",") + ("\"" + h + "\": \"test\"");
    touch(patcher / "tools" / "dcconv" / "net18-versions.json", "{\"accepted\": {" + acc + "}}\n");
    const std::string exe = fwd(P(self));
    auto step = [&](const std::string &id, const std::string &writes, const std::string &cmd) {
        touch(patcher / "recipe" / "steps" / (id + ".json"),
              "{\"id\": \"" + id + "\", \"title\": \"" + id + "\", \"kind\": \"script\", \"job\": \"t\", \"needs\": [], \"writes\": [\"" + writes +
                  "\"], \"commands\": [[\"" + exe + "\", " + cmd + "]]}\n");
    };
    step("convert-levels-port", "work/overlay-port/level.pak", "\"--write\", \"{{WORK}}/overlay-port/level.pak\", \"" + level_text + "\"");
    step("dc-recipes", "work/overlay-r3/net.bin", "\"--net\", \"{{PS3_DATA2}}/net18.bin\", \"{{WORK}}/overlay-r3/net.bin\"");
    step("skins-net-names", "work/overlay-r3/net.bin", "\"--append\", \"{{WORK}}/overlay-r3/net.bin\", \"" + skins_text + "\"");
    step("convert-banks", "work/overlay-r3/bank.bnk", "\"--write\", \"{{WORK}}/overlay-r3/bank.bnk\", \"bank\"");
    step("ps3-values", "work/ps3-values/v.bin", "\"--net\", \"{{WORK}}/overlay-r3/net.bin\", \"{{WORK}}/ps3-values/v.bin\"");
    touch(patcher / "recipe" / "steps" / "ORDER.txt", "convert-levels-port\ndc-recipes\nskins-net-names\nconvert-banks\nps3-values\n");
}

struct Run {
    int code = -1;
    std::string text;
    bool has(const std::string &s) const { return text.find(s) != std::string::npos; }
};
Run run(const fs::path &root, const fs::path &out) {
    RecipeArgs a;
    a.ps4 = S(root / "ps4");
    a.ps3_u3 = {S(root / "disc" / "PS3_GAME" / "USRDIR"), S(root / "update" / "USRDIR"), S(root / "data2" / "BCES01670DATA2" / "USRDIR")};
    a.out = S(out);
    a.allow_missing_u2 = true;
    a.continue_on_error = true;
    Run r;
    r.code = rebuild_overlays(a, [&](const std::string &l) { r.text += l + "\n"; });
    return r;
}
std::string record(const fs::path &out, const std::string &id) {
    const Value v = step_records(out, {id});
    return dumps(*v.get(id));
}

void test_runner(const std::string &self) {
    const fs::path root = fs::temp_directory_path() / ("u3-net18-hold-test-" + std::to_string(std::rand()));
    fs::remove_all(root);
    const fs::path patcher = root / "patcher", out = root / "out", usr = root / "data2" / "BCES01670DATA2" / "USRDIR";
    set_env("U3MP_PATCHER", S(patcher));
    // the game folders: only what the input check looks for
    for (const char *f : {"eboot.bin", "u3data/build/main/pak23_ps4.txt", "u3data/build/main/core.psarc"}) touch(root / "ps4" / P(f));
    for (const char *d : {"u3data/build/main/dc1/ps4", "u3data/build/main/pak23/ps4", "u3data/build/main/actor33/ps4", "u3data/build/main/sound1/streams",
                          "u2data/build/main/sound1/streams"})
        fs::create_directories(root / "ps4" / P(d));
    fs::create_directories(root / "ps4" / "sce_sys");
    write_bytes(root / "ps4" / "sce_sys" / "param.sfo", make_sfo({{"TITLE", "Uncharted test"}, {"TITLE_ID", "CUSA00000"}}));
    touch(root / "disc" / "PS3_GAME" / "USRDIR" / "build" / "main" / "pak23.psarc");
    touch(root / "update" / "USRDIR" / "dlc-patch18.psarc");
    touch(usr / "build" / "main" / "actor-parts-7.psarc");
    const std::string v1 = "net18-v1", v2 = "net18-version-2", v3 = "net18-version-three";
    auto sha = [](const std::string &s) { return sha256_hex(s.data(), s.size()); };

    // 1. a full import with a known version
    touch(usr / "net18.bin", v1);
    write_recipe(patcher, self, "L1", "+skins", {sha(v1)});
    Run r = run(root, out);
    check(r.code == 0 && !r.has("held"), "known version: every step runs");
    check(file_text(out / "work/overlay-r3/net.bin") == "net:" + v1 + "+skins", "known version: net.bin made from net18.bin and edited");
    const std::string rec_dc = record(out, "dc-recipes"), rec_sk = record(out, "skins-net-names"), rec_pv = record(out, "ps3-values");

    // 2. an update: the level step and the edit of net.bin changed, the server's net18.bin is a version not known
    touch(usr / "net18.bin", v2);
    write_recipe(patcher, self, "L22", "+skins2", {sha(v1)});
    r = run(root, out);
    check(r.code == 0, "unknown version on update: the run does not stop (exit 0)");
    check(r.has("HOLD: ") && r.has("does not know"), "unknown version on update: says why");
    check(file_text(out / "work/overlay-port/level.pak") == "L22", "unknown version on update: the level step ran");
    check(r.has("dc-recipes - dc-recipes: held, kept from its last run"), "unknown version on update: dc-recipes held");
    check(r.has("skins-net-names - skins-net-names: held, kept from its last run") && r.has("which the held step dc-recipes keeps"),
          "unknown version on update: the changed edit of net.bin held with it");
    check(r.has("ps3-values - ps3-values: held"), "unknown version on update: ps3-values (reads net18.bin) held");
    check(r.has("convert-banks - convert-banks: already applied"), "unknown version on update: an unchanged step stays as it is");
    check(file_text(out / "work/overlay-r3/net.bin") == "net:" + v1 + "+skins", "unknown version on update: net.bin kept as the last run left it");
    check(record(out, "dc-recipes") == rec_dc && record(out, "skins-net-names") == rec_sk && record(out, "ps3-values") == rec_pv,
          "unknown version on update: the held steps' records are unchanged");

    // 3. the version becomes known (a release adds it): the held steps run, the rest stays
    write_recipe(patcher, self, "L22", "+skins2", {sha(v1), sha(v2)});
    r = run(root, out);
    check(r.code == 0 && !r.has(": held,"), "known again: nothing held");
    check(file_text(out / "work/overlay-r3/net.bin") == "net:" + v2 + "+skins2", "known again: net.bin made from the new version with the new edit");
    check(file_text(out / "work/ps3-values/v.bin") == "net:net:" + v2 + "+skins2", "known again: ps3-values ran on the new net.bin");
    check(r.has("convert-levels-port - convert-levels-port: already applied"), "known again: the level step does not run again");

    // 4. a first import with a version not known: everything else is built, the held steps are "not built yet"
    const fs::path out0 = root / "out0";
    touch(usr / "net18.bin", v3);
    r = run(root, out0);
    check(r.code == 0 && file_text(out0 / "work/overlay-port/level.pak") == "L22" && file_text(out0 / "work/overlay-r3/bank.bnk") == "bank",
          "first import, unknown version: the other steps ran");
    check(r.has("dc-recipes - dc-recipes: held, not built yet") && r.has("skins-net-names - skins-net-names: held, not built yet"),
          "first import, unknown version: the net18 steps and the edits of their files are not built yet");
    check(file_text(out0 / "work/overlay-r3/net.bin") == "<missing>", "first import, unknown version: no half-made net.bin");

    // the closure on its own: a copy-list file no later step changed ties nothing (server_part's rule)
    {
        std::vector<Value> steps = {obj({{"id", str("copy-ps3-speech")}, {"kind", str("copy-list")}}),
                                    obj({{"id", str("dc-recipes")}, {"kind", str("script")}}),
                                    obj({{"id", str("coop-voice-fort")}, {"kind", str("script")}})};
        Value records = Value::object();
        auto rec = [&](const std::string &id, std::vector<std::pair<std::string, std::string>> files) {
            Value o = Value::object();
            for (const auto &[f, h] : files) o.set(f, str(h));
            records.set(id, obj({{"status", str("ok")}, {"outputs", o}}));
        };
        rec("copy-ps3-speech", {{"work/s/a.xvag", "h1"}});
        rec("dc-recipes", {{"work/net.bin", "n1"}});
        rec("coop-voice-fort", {{"work/net.bin", "n2"}, {"work/s/a.xvag", "h1"}});
        const Hold h = held_steps(steps, records, {});
        check(h.steps.count("coop-voice-fort") && !h.steps.count("copy-ps3-speech"), "closure: a plain copy ties no steps; an edit of net.bin does");
        rec("coop-voice-fort", {{"work/net.bin", "n2"}, {"work/s/a.xvag", "h2"}});
        const Hold h2 = held_steps(steps, records, {});
        check(h2.steps.count("copy-ps3-speech") != 0, "closure: a copied file a held step changed holds the copy step too");
    }
    std::error_code ec;
    fs::remove_all(root, ec);
}

void test_store() {
    const fs::path root = fs::temp_directory_path() / ("u3-net18-store-test-" + std::to_string(std::rand()));
    fs::remove_all(root);
    const fs::path data = root / "data", store = known_net18_store(data);
    std::vector<std::string> shas;
    for (int i = 0; i < 6; i++) {
        const fs::path u = root / ("u" + std::to_string(i));
        const std::string t = "net18 file " + std::to_string(i);
        touch(u / "net18.bin", t);
        shas.push_back(sha256_hex(t.data(), t.size()));
        if (i == 5) touch(u / "net18-remap.json", "{\"sha256\":\"" + shas.back() + "\",\"from\":\"x\",\"size\":1,\"runs\":[],\"words\":[]}\n");
        remember_net18(store, u);
        // file times a second apart (in the past: the next one remembered is the newest), so the order does not depend
        // on the file system's clock resolution
        fs::last_write_time(store / shas.back() / "net18.bin", fs::file_time_type::clock::now() - std::chrono::seconds(100 - i));
    }
    std::vector<fs::path> got = remembered_net18(store);
    check(got.size() == KNOWN_NET18_KEPT, "store: only the newest KNOWN_NET18_KEPT are kept");
    check(!got.empty() && got[0] == store / shas[5] / "net18.bin", "store: newest first");
    check(fs::exists(store / shas[5] / "net18-remap.json"), "store: a remap made on this PC is kept with its file");
    const fs::path own = data / "servers" / "s0" / "data2" / "BCES01670DATA2" / "USRDIR", other = data / "servers" / "s1" / "data2" / "BCES01670DATA2" / "USRDIR";
    touch(own / "net18.bin", "own");
    touch(other / "net18.bin", "other");
    touch(root / "rpcs3" / "net18.bin", "rpcs3");
    const std::vector<fs::path> bases = known_net18_bases(data, own, root / "rpcs3");
    check(bases.size() == 3 + KNOWN_NET18_KEPT && bases[0] == own / "net18.bin" && bases[1] == got[0] && bases[1 + KNOWN_NET18_KEPT] == root / "rpcs3" / "net18.bin",
          "bases: this server's copy, the remembered ones, RPCS3's, the other servers'");
    std::error_code ec;
    fs::remove_all(root, ec);
}

// maintainers: a real new net18.bin is adapted from a known one only after that one was remembered
void test_real(const fs::path &patcher, const fs::path &new_usrdir, const fs::path &known) {
    set_env("U3MP_PATCHER", S(patcher));
    const fs::path root = fs::temp_directory_path() / ("u3-net18-real-test-" + std::to_string(std::rand()));
    fs::remove_all(root);
    const fs::path data = root / "data", nu = root / "new";
    fs::create_directories(nu);
    fs::copy_file(new_usrdir / "net18.bin", nu / "net18.bin");
    check(!adapt_net18(nu, known_net18_bases(data, {}, {})).empty(), "real: nothing known on the PC: not adapted");
    fs::create_directories(root / "known");
    fs::copy_file(known, root / "known" / "net18.bin");
    remember_net18(known_net18_store(data), root / "known");
    const std::string why = adapt_net18(nu, known_net18_bases(data, {}, {}));
    check(why.empty() && fs::exists(nu / "net18-remap.json"), "real: adapted from the remembered known version" + (why.empty() ? "" : " (" + why + ")"));
    std::error_code ec;
    fs::remove_all(root, ec);
}

}  // namespace

int main(int argc, char **argv) {
    const std::vector<std::string> v(argv + 1, argv + argc);
    // the made-up recipe's step program
    if (v.size() == 3 && v[0] == "--write") {
        touch(P(v[1]), v[2]);
        return 0;
    }
    if (v.size() == 3 && v[0] == "--net") {
        touch(P(v[2]), "net:" + read_text(P(v[1])));
        return 0;
    }
    if (v.size() == 3 && v[0] == "--append") {
        const std::string t = read_text(P(v[1]));
        if (t.size() < v[2].size() || t.compare(t.size() - v[2].size(), v[2].size(), v[2]) != 0) write_text(P(v[1]), t + v[2]);
        return 0;
    }
    try {
        if (v.size() == 4 && v[0] == "--real") {
            test_real(P(v[1]), P(v[2]), P(v[3]));
        } else {
            std::srand(unsigned(std::time(nullptr)));
            fs::path self = fs::absolute(P(argv[0]));
            if (!fs::exists(self) && fs::exists(P(S(self) + ".exe"))) self = P(S(self) + ".exe");   // started without ".exe"
            test_runner(S(self));
            test_store();
        }
    } catch (const std::exception &e) {
        std::cout << "FAIL exception: " << e.what() << "\n";
        g_failed++;
    }
    std::cout << (g_failed ? std::to_string(g_failed) + " check(s) failed\n" : std::string("all checks passed\n"));
    return g_failed ? 1 : 0;
}
