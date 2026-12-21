// maker.cpp - ucmr_ps3pkg, the PS3 package maker the launcher runs:
//   ucmr_ps3pkg --request <request.json>
// request.json: game ("u2" | "u3"), elf (the player's decrypted EBOOT), update (the installed update's folder, e.g.
// RPCS3 dev_hdd0/game/BCES01670, holding PARAM.SFO and USRDIR/EBOOT.BIN), layer (ps3net.bin, or root = the launcher's
// folder with u3mp/patcher/ps3pkg/ps3net.bin), out (the parent folder of the package folder), optional time
// ("YYYYMMDDHHMM", default: now, local time), layer_version. Progress goes to stdout as "@PS3PKG {json}" lines (step,
// note, error, pkg = the .pkg file), like ucmr_ps4pkg. Optional rpcs3_keys (the folder holding RPCS3's key_vault.h and
// key_vault.cpp, as the launcher keeps them) and ldr_curves (the loader's curve table, the file scetool reads as
// data/ldr_curves; the launcher fetches it): with both, EBOOT.BIN is a signed NPDRM SELF (selfsign.h). No RPCN data: the player sets the account, the RPCN server and
// the community DNS in the game itself (the R2 RPCN menu, ppu/rpcn_menu.cpp), which writes USRDIR/ucmr/rpcn.cfg on the
// console. Older launchers' rpcn_* request keys are ignored.
//
// Output (u3mp/docs/PS3-PACKAGE-PLAN.md section 7): <out>/UCMR U3 PS3 1.19YYYYMMDDHHMM/ with
//   <TITLE ID>/PARAM.SFO                  the update's, unchanged (CATEGORY GD, or HG for a PSN game folder)
//   <TITLE ID>/USRDIR/EBOOT.BIN           the decrypted ELF with the layer injected (ps3elf.h), as a signed NPDRM SELF
//                                         (selfsign.h: PS3HEN, custom firmware and RPCS3) when the keys are given,
//                                         else in a fake SELF (fakeself.h: unsigned, no key) for RPCS3 and some CFW
//   <TITLE ID>/USRDIR/ucmr/build.txt      what was made, from what
//   <CONTENT ID>.pkg                      the same files as an unsigned PS3 package (pkgfile.h): RPCS3 installs it
//   package.conf, README.txt              for a console that takes no fake SELF: the player signs with their own tools
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "fakeself.h"
#include "json.h"
#include "pkgfile.h"
#include "ps3elf.h"
#include "selfsign.h"
#include "sfo.h"

#include <random>

namespace fs = std::filesystem;
using namespace ps3pkg;

namespace {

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
    std::printf("@PS3PKG {\"%s\": \"%s\"}\n", key, v.c_str());
    std::fflush(stdout);
}

Bytes read_file(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.u8string());
    return Bytes(std::istreambuf_iterator<char>(f), {});
}
void write_file(const fs::path &p, const void *d, size_t n) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f.write((const char *)d, (std::streamsize)n)) throw std::runtime_error("cannot write " + p.u8string());
}
void write_text(const fs::path &p, const std::string &s) { write_file(p, s.data(), s.size()); }

std::string text(const json::Value &v, const char *key) {
    const json::Value *f = v.get(key);
    if (!f) return "";
    if (f->kind == json::Value::String) return f->s;
    if (f->kind == json::Value::Int) return std::to_string(f->i);
    return "";
}
fs::path path_of(const std::string &s) { return fs::u8path(s); }

bool digits(const std::string &s) {
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return !s.empty();
}
bool title_like(const std::string &s) {   // BCES01670, NPUA80698
    if (s.size() != 9) return false;
    for (size_t i = 0; i < 4; ++i)
        if (s[i] < 'A' || s[i] > 'Z') return false;
    return digits(s.substr(4));
}
std::string local_time_now() {
    const std::time_t t = std::time(nullptr);
    const std::tm *tm = std::localtime(&t);
    char b[16];
    std::strftime(b, sizeof b, "%Y%m%d%H%M", tm);
    return b;
}

// "01.19" -> "1.19" (the version in names), "0119" -> "119" (its digits for the content id label)
std::string short_version(const std::string &app_ver) {
    std::string v = app_ver;
    while (v.size() > 1 && v[0] == '0' && v[1] != '.') v.erase(0, 1);
    return v;
}

// Content ID prefix from the title's region letter (third character): EP9000 for BCES / NPEA, UP9000 for BCUS / NPUA...
std::string content_prefix(const std::string &title) {
    switch (title.size() > 2 ? title[2] : 'E') {
    case 'U': return "UP9000";
    case 'J': return "JP9000";
    case 'A':
    case 'H': return "HP9000";
    case 'K': return "KP9000";
    default: return "EP9000";
    }
}

// the 16-character label: "V" + version digits + YYYYMMDDHHMM, e.g. V119202612010830
std::string content_label(const std::string &app_ver, const std::string &time) {
    std::string d;
    for (char c : short_version(app_ver))
        if (c >= '0' && c <= '9') d += c;
    while (d.size() < 3) d = "0" + d;
    std::string t = time;
    if (1 + d.size() + t.size() > 16) t = t.substr(2);                 // drop the century
    if (1 + d.size() + t.size() > 16) d = d.substr(d.size() - (15 - t.size()));
    return "V" + d + t;
}

int make(const json::Value &req) {
    const std::string game = text(req, "game");
    if (game != "u2" && game != "u3") throw std::runtime_error("request.json: game must be \"u2\" or \"u3\"");
    const fs::path elf_path = path_of(text(req, "elf")), update = path_of(text(req, "update")), out = path_of(text(req, "out"));
    fs::path layer_path = path_of(text(req, "layer"));
    if (layer_path.empty() && !text(req, "root").empty()) layer_path = path_of(text(req, "root")) / "u3mp/patcher/ps3pkg/ps3net.bin";
    std::error_code ec;
    if (elf_path.empty() || !fs::is_regular_file(elf_path, ec)) throw std::runtime_error("the decrypted EBOOT (elf) was not found: " + elf_path.u8string());
    if (update.empty() || !fs::is_regular_file(update / "PARAM.SFO", ec))
        throw std::runtime_error("the update folder has no PARAM.SFO: " + update.u8string());
    if (layer_path.empty() || !fs::is_regular_file(layer_path, ec)) throw std::runtime_error("the network layer was not found: " + layer_path.u8string());
    if (out.empty()) throw std::runtime_error("request.json: out (the output folder) is missing");
    std::string time = text(req, "time");
    if (time.empty()) time = local_time_now();
    if (time.size() != 12 || !digits(time)) throw std::runtime_error("request.json: time must be YYYYMMDDHHMM");
    const std::string layer_version = text(req, "layer_version");
    const fs::path rpcs3_keys = path_of(text(req, "rpcs3_keys")), ldr_curves = path_of(text(req, "ldr_curves"));

    emit("step", "Reading the update's PARAM.SFO");
    const Bytes sfo_bytes = read_file(update / "PARAM.SFO");
    const ps4pkg::Sfo sfo = ps4pkg::Sfo::load(sfo_bytes);
    const std::string title = sfo.get_string("TITLE_ID").value_or(""), app_ver = sfo.get_string("APP_VER").value_or(""),
                      category = sfo.get_string("CATEGORY").value_or("");
    if (!title_like(title)) throw std::runtime_error("PARAM.SFO has no title id: " + (update / "PARAM.SFO").u8string());
    if (app_ver.size() != 5 || app_ver[2] != '.') throw std::runtime_error("PARAM.SFO has no APP_VER");
    if (category != "GD" && category != "HG")
        throw std::runtime_error("PARAM.SFO's CATEGORY is \"" + category + "\", not an installed update (GD) or PSN game (HG) folder");
    const std::string folder_name = update.filename().u8string();
    if (title_like(folder_name) && folder_name != title)
        throw std::runtime_error("the update folder " + folder_name + " holds PARAM.SFO of " + title);
    emit("note", title + " " + app_ver + " (" + category + ")");

    emit("step", "Reading the decrypted EBOOT");
    const Elf elf = Elf::parse(read_file(elf_path), elf_path.u8string());
    size_t empty_loads = 0;
    for (const Phdr &p : elf.ph) empty_loads += p.empty_load() ? 1 : 0;
    if (empty_loads < 2)
        throw std::runtime_error("the decrypted EBOOT has " + std::to_string(empty_loads) +
                                 " empty PT_LOAD entries, 2 are needed: give the plain decrypted EBOOT, not one this maker already patched");
    const fs::path eboot = update / "USRDIR/EBOOT.BIN";
    Bytes installed;   // the update's own EBOOT.BIN: compared here, and its header records go into the package's EBOOT
    if (fs::is_regular_file(eboot, ec)) {
        bool checked = false;
        installed = read_file(eboot);
        const std::string diff = compare_with_eboot(elf, installed, checked);
        if (checked && !diff.empty())
            throw std::runtime_error("the decrypted EBOOT is not the update's USRDIR/EBOOT.BIN (" + diff + "): decrypt " + title + " " + app_ver + "'s EBOOT");
        emit("note", checked ? "the decrypted EBOOT matches the update's EBOOT.BIN" : "USRDIR/EBOOT.BIN is not a SELF; not compared");
    } else {
        emit("note", "the update folder has no USRDIR/EBOOT.BIN; not compared");
    }

    emit("step", "Adding the network layer");
    const Layer layer = Layer::parse(read_file(layer_path), layer_path.u8string());
    LayerConfig cfg;
    cfg.game = game == "u2" ? 2 : 3;
    cfg.title_id = title;
    cfg.build = time;
    cfg.layer_version = layer_version;
    const InjectResult r = inject(elf, layer, cfg);
    size_t hooked = 0;
    std::string hook_lines;
    for (const HookResult &h : r.hooks) {
        hook_lines += "hook=" + hex32(h.nid) + " stubs=" + std::to_string(h.stubs.size()) + (h.far ? " absolute" : "") + "\n";
        if (!h.stubs.empty()) ++hooked;
        if (h.stubs.size() > 1) emit("note", "import " + hex32(h.nid) + " has " + std::to_string(h.stubs.size()) + " stubs; all patched");
    }
    emit("note", std::to_string(hooked) + " of " + std::to_string(r.hooks.size()) + " hooks point at the layer (" +
                     std::to_string(r.hooks.size() - hooked) + " imports the game does not have)");

    emit("note", r.prompt_table ? "main-menu prompt bar found: the game gets the R2 RPCN prompt"
                 : r.help_bar   ? "main menu help bar found: the game gets the R2 RPCN prompt"
                                : "no main-menu prompt bar found: the RPCN menu opens with R2 + SELECT instead");
    emit("note", r.page.found ? "menu found: R2 opens the RPCN page"
                              : "menu not found: R2 opens the RPCN settings as system dialogs");
    if (r.budget_moved)
        emit("note", "memory plan: " + std::to_string(r.budget_moved >> 20) + " MiB moved from " +
                         (r.plans.tables.empty() ? "the hidden loading heap" : "the I/O loading heap") + " to code and data, for the layer");

    emit("step", "Writing the package");
    const std::string ver = short_version(app_ver);
    const fs::path pkg = out / fs::u8path("UCMR " + std::string(game == "u2" ? "U2" : "U3") + " PS3 " + ver + time);
    const fs::path tdir = pkg / fs::u8path(title);
    const std::string build_txt = "game=" + game + "\ntitle_id=" + title + "\napp_ver=" + app_ver + "\nbuild=" + time +
                                  "\nlayer_version=" + layer_version + "\nlayer_bytes=" + std::to_string(layer.image.size()) +
                                  "\nimports=" + std::to_string(r.imports) + "\nmemory_moved_kib=" + std::to_string(r.budget_moved >> 10) +
                                  "\n" + hook_lines;
    const std::string content_id = content_prefix(title) + "-" + title + "_00-" + content_label(app_ver, time);
    // EBOOT.BIN: the patched ELF as a signed NPDRM SELF (selfsign.h) when the keys are given, which PS3HEN, custom
    // firmware and RPCS3 start; else in a fake SELF (fakeself.h), which only RPCS3 and some custom firmware start; a bare
    // ELF (what only RPCS3 starts) when the update folder has no SELF to take the header records from.
    const bool wrapped = is_self(installed), is_signed = wrapped && !rpcs3_keys.empty() && !ldr_curves.empty();
    Bytes eboot_out;
    if (is_signed) {
        emit("step", "Signing the EBOOT");
        const Bytes h = read_file(rpcs3_keys / "key_vault.h"), cpp = read_file(rpcs3_keys / "key_vault.cpp");
        SignKeys keys;
        const std::string why = load_sign_keys(std::string(h.begin(), h.end()), std::string(cpp.begin(), cpp.end()), read_file(ldr_curves), keys);
        if (!why.empty()) throw std::runtime_error("the EBOOT cannot be signed: " + why);
        Bytes random(32);
        std::random_device rd;
        for (uint8_t &v : random) v = uint8_t(rd());
        eboot_out = sign_self(r.elf, identity_of(installed), content_id, keys, random);
        const std::string check = check_signed_self(eboot_out, r.elf, keys);
        if (!check.empty()) throw std::runtime_error("the signed EBOOT does not check out: " + check);
        emit("note", "EBOOT.BIN is a signed NPDRM SELF (key revision 0x000A, free licence, " + content_id + "): PS3HEN, custom firmware and RPCS3");
    } else {
        eboot_out = wrapped ? make_fake_self(r.elf, installed) : r.elf;
        emit("note", wrapped ? "EBOOT.BIN is a fake SELF (unsigned, for RPCS3 and some custom firmware; PS3HEN needs the signing keys)"
                             : "the update folder has no SELF EBOOT.BIN: the package's EBOOT.BIN is a bare ELF, which only RPCS3 starts");
    }
    // The package's files, once: the .pkg holds them, and the <TITLE ID> folder next to it holds the same ones. No
    // rpcn.cfg among them: installing the package over the game keeps the account the player set in the game.
    PkgFile file;
    file.content_id = content_id;
    file.version[0] = uint8_t((app_ver[0] - '0') << 4 | (app_ver[1] - '0'));
    file.version[1] = uint8_t((app_ver[3] - '0') << 4 | (app_ver[4] - '0'));
    file.items.push_back({"PARAM.SFO", sfo_bytes, false});
    file.items.push_back({"USRDIR", {}, true});
    file.items.push_back({"USRDIR/EBOOT.BIN", eboot_out, false});
    file.items.push_back({"USRDIR/ucmr", {}, true});
    file.items.push_back({"USRDIR/ucmr/build.txt", Bytes(build_txt.begin(), build_txt.end()), false});
    fs::remove(tdir / "USRDIR/ucmr/rpcn.cfg", ec);   // (one left by an older maker in a package remade in the same minute)
    for (const PkgItem &it : file.items)
        if (!it.folder) write_file(tdir / fs::u8path(it.name), it.data.data(), it.data.size());
    const fs::path pkg_file = pkg / fs::u8path(content_id + ".pkg");
    const Bytes pkg_bytes = write_pkg(file);
    write_file(pkg_file, pkg_bytes.data(), pkg_bytes.size());
    emit("note", content_id + ".pkg, " + std::to_string(pkg_bytes.size()) + " bytes, " + std::to_string(file.items.size()) + " items");

    const bool disc = title[0] == 'B';
    write_text(pkg / "package.conf", "Content-ID = " + content_id +
                                         "\nKlicensee = 0x00000000000000000000000000000000"
                                         "\nDRMType = Free"
                                         "\nContentType = GameData"
                                         "\nPackageType = " + std::string(disc ? "DiscGamePatch" : "HDDGamePatch") +
                                         "\nPackageVersion = " + app_ver + "\n");
    write_text(pkg / "README.txt",
               "UCMR " + std::string(game == "u2" ? "Uncharted 2" : "Uncharted 3") + " PS3 package " + ver + time + " (" + title + " " + app_ver + ")\n\n" +
               content_id + ".pkg is the game's update with the UCMR network layer (RPCN instead of PSN, crossplay with PC).\n"
               "The " + title + " folder holds the same files, not packed.\n\n"
               "RPCS3:\n"
               "  File > Install Packages/Raps/Edats, pick " + content_id + ".pkg. It goes over dev_hdd0/game/" + title + "\n"
               "  (keep a copy of the old USRDIR/EBOOT.BIN). Copying the " + title + " folder over that folder does the same.\n"
               "  To test the layer itself, set the game's \"PSN status\" to Disconnected in RPCS3, so only the layer talks to\n"
               "  RPCN. The layer writes " + title + "/USRDIR/ucmr/ps3net.log.\n"
               "  Game patches: RPCS3 ties them to the executable's hash (\"PPU executable hash\" in its log), and this\n"
               "  EBOOT.BIN has another one than the stock update. Enable your patches again for the new hash; leave out a\n"
               "  LAN-mode patch, which keeps the game off RPCN.\n\n"
               "Real PS3:\n" +
               (is_signed
                    ? "  Needs PS3HEN or custom firmware: install the .pkg over the game's update.\n"
                      "  Its EBOOT.BIN is a signed NPDRM SELF (the NPDRM keys of firmware 3.55, free licence), which PS3HEN,\n"
                      "  custom firmware and RPCS3 start. A console with Sony's own firmware and no HEN does not start it.\n\n"
                : wrapped
                    ? "  Needs custom firmware (or HEN) that runs unsigned programs: install the .pkg over the game's update.\n"
                      "  Its EBOOT.BIN is a fake SELF: not encrypted, not signed, made without any console key. A console with\n"
                      "  Sony's own firmware does not start it. If yours shows error 80010017, its firmware does not take fake\n"
                      "  SELFs: then sign USRDIR/EBOOT.BIN with your own tool and build a .pkg from package.conf and the\n"
                      "  " + title + " folder with your own PKG tool.\n\n"
                    : "  The EBOOT.BIN in this package is a bare program, not a SELF (the update folder had no SELF to take the\n"
                      "  header from), so a console does not start it. Make the package again from the installed update's\n"
                      "  folder with its own EBOOT.BIN in USRDIR.\n\n") +

               "RPCN: the layer replaces PSN in the whole multiplayer. In the game's main menu, press R2 (|R2| RPCN" +
                   std::string(r.prompt_table || r.help_bar ? "" : "; in this game R2 + SELECT") +
                   ") to set the community DNS server, the RPCN server, your\n"
               "RPCN account, password and token; the layer signs in at once and keeps them in " + title + "/USRDIR/ucmr/rpcn.cfg\n"
               "(the password only in its derived form). Installing a newer package keeps that file.\n");
    emit("pkg", fs::path(pkg_file).make_preferred().u8string());
    return 0;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 3 || std::string(argv[1]) != "--request") {
        std::fprintf(stderr, "usage: ucmr_ps3pkg --request <request.json>\n");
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
