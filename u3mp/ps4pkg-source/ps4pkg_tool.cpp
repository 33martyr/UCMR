// ps4pkg_tool.cpp - command line front end of the PS4 package maker pieces, used for tests:
//   ps4pkg_tool sfo-dump <param.sfo>
//   ps4pkg_tool sfo-roundtrip <in.sfo> <out.sfo>
//   ps4pkg_tool sfo-set <in.sfo> <out.sfo> <KEY> <text | int:N>
//   ps4pkg_tool fself [--paid N] [--ptype T] [--app-version N] [--fw-version N] [--auth-info HEX] <elf> <out.self>
//   ps4pkg_tool image2elf --build <dir|boot-linked.bin> --base <dir|boot-linked.bin> --game <dir|big3 elf> --out <dir>
#include <cctype>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "fself.h"
#include "image2elf.h"
#include "ps4link.h"
#include "sfo.h"

namespace fs = std::filesystem;
using namespace ps4pkg;

namespace {

// Reads a whole file; throws if it cannot be opened.
Bytes read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open " + p.string());
    return Bytes(std::istreambuf_iterator<char>(f), {});
}

// Writes bytes unchanged.
void write_file(const fs::path& p, const Bytes& b) {
    std::ofstream f(p, std::ios::binary);
    if (!f.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size()))) throw std::runtime_error("cannot write " + p.string());
}

// Writes text in text mode, so line ends become the platform's own (CRLF on Windows), like Python's write_text.
void write_text(const fs::path& p, const std::string& s) {
    std::ofstream f(p);
    if (!(f << s)) throw std::runtime_error("cannot write " + p.string());
}

// A path in the platform's preferred spelling without trailing separators (how Python's str(Path) prints it).
fs::path norm(const std::string& s) {
    fs::path p = fs::path(s).make_preferred();
    std::string t = p.string();
    while (t.size() > 1 && (t.back() == '/' || t.back() == '\\') && !(t.size() == 3 && t[1] == ':')) t.pop_back();
    return fs::path(t);
}

// Parses a number with C prefixes (0x.., 0..., decimal).
uint64_t num(const std::string& s) {
    size_t used = 0;
    uint64_t v = std::stoull(s, &used, 0);
    if (used != s.size()) throw std::runtime_error("not a number: " + s);
    return v;
}

int usage() {
    std::fprintf(stderr,
                 "usage:\n"
                 "  ps4pkg_tool sfo-dump <param.sfo>\n"
                 "  ps4pkg_tool sfo-roundtrip <in.sfo> <out.sfo>\n"
                 "  ps4pkg_tool sfo-set <in.sfo> <out.sfo> <KEY> <text | int:N>\n"
                 "  ps4pkg_tool fself [--paid N] [--ptype T] [--app-version N] [--fw-version N] [--auth-info HEX] <elf> <out.self>\n"
                 "  ps4pkg_tool image2elf --build <dir|file> --base <dir|file> --game <dir|file> --out <dir>\n"
                 "  ps4pkg_tool link-make <retail big3> <our elf> <out.link>\n"
                 "  ps4pkg_tool link-apply <retail big3> <link> <out elf>\n");
    return 2;
}

// Prints every key of a param.sfo with its format, length / max length and value.
int cmd_sfo_dump(const std::string& in) {
    Sfo s = Sfo::load(read_file(in));
    std::printf("version 0x%x, %zu keys\n", unsigned(s.version), s.entries.size());
    for (auto& e : s.entries)
        std::printf("%-28s fmt 0x%04x len %3u max %3u  %s\n", e.key.c_str(), unsigned(e.fmt), unsigned(e.len), unsigned(e.max_len), Sfo::value_text(e).c_str());
    return 0;
}

// Loads and saves a param.sfo; reports whether the bytes came back unchanged.
int cmd_sfo_roundtrip(const std::string& in, const std::string& out) {
    Bytes a = read_file(in);
    Bytes b = Sfo::load(a).save();
    write_file(out, b);
    bool same = a == b;
    std::printf("%s: %zu bytes -> %zu bytes, %s\n", out.c_str(), a.size(), b.size(), same ? "identical" : "DIFFERENT");
    return same ? 0 : 1;
}

// Sets one key ("int:N" for an int32, anything else as a string) and saves the result.
int cmd_sfo_set(const std::string& in, const std::string& out, const std::string& key, const std::string& value) {
    Sfo s = Sfo::load(read_file(in));
    if (value.rfind("int:", 0) == 0) s.set_int(key, uint32_t(num(value.substr(4))));
    else s.set_string(key, value);
    write_file(out, s.save());
    std::printf("%s = %s\n", key.c_str(), Sfo::value_text(*s.find(key)).c_str());
    return 0;
}

// Converts hex text (optional 0x, spaces ignored) to bytes.
Bytes unhex(const std::string& in) {
    std::string s;
    for (char c : in) if (!std::isspace((unsigned char)c)) s += c;
    if (s.rfind("0x", 0) == 0 || s.rfind("0X", 0) == 0) s = s.substr(2);
    if (s.size() % 2) throw std::runtime_error("odd number of hex digits");
    Bytes b;
    for (size_t i = 0; i < s.size(); i += 2) b.push_back(uint8_t(std::stoul(s.substr(i, 2), nullptr, 16)));
    return b;
}

int cmd_fself(int argc, char** argv) {
    FselfOptions o;
    std::string files[2];
    int nf = 0;
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string { if (i + 1 >= argc) throw std::runtime_error(a + " needs a value"); return argv[++i]; };
        if (a == "--paid") o.paid = num(val());
        else if (a == "--ptype") { std::string v = val(); auto t = parse_ptype(v); if (!t) throw std::runtime_error("invalid program type: " + v); o.ptype = *t; }
        else if (a == "--app-version") o.app_version = num(val());
        else if (a == "--fw-version") o.fw_version = num(val());
        else if (a == "--auth-info") { o.auth_info = unhex(val()); if (o.auth_info->size() != 0x88) throw std::runtime_error("auth info must be 0x88 bytes"); }
        else if (nf < 2) files[nf++] = a;
        else return usage();
    }
    if (nf != 2) return usage();
    Bytes self = make_fself(read_file(files[0]), o);
    write_file(files[1], self);
    std::printf("wrote %s (%zu bytes)\n", files[1].c_str(), self.size());
    return 0;
}

int cmd_image2elf(int argc, char** argv) {
    std::string build, base, game, out;
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        if (i + 1 >= argc) return usage();
        if (a == "--build") build = argv[++i];
        else if (a == "--base") base = argv[++i];
        else if (a == "--game") game = argv[++i];
        else if (a == "--out") out = argv[++i];
        else return usage();
    }
    if (build.empty() || base.empty() || game.empty() || out.empty()) return usage();
    fs::path pb = norm(build), pa = norm(base), pg = norm(game), po = norm(out);
    if (fs::is_directory(pb)) pb /= "boot-linked.bin";
    if (fs::is_directory(pa)) pa /= "boot-linked.bin";
    if (fs::is_directory(pg)) pg /= "big3-ps4_Shipping.elf";
    fs::create_directories(po);
    fs::path out_elf = po / "big3-ps4_Shipping.elf";
    Image2ElfInputs in{read_file(pb), read_file(pa), read_file(pg), pb.string(), pa.string(), pg.string(), out_elf.string()};
    Image2ElfResult r = image2elf(in, [](const std::string& m) { std::cout << m << std::endl; });
    write_file(out_elf, r.elf);
    write_text(po / "plat-table.json", r.plat_json);
    write_text(po / "image2elf-report.json", r.report_json);
    return r.ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    std::string c = argv[1];
    try {
        if (c == "sfo-dump" && argc == 3) return cmd_sfo_dump(argv[2]);
        if (c == "sfo-roundtrip" && argc == 4) return cmd_sfo_roundtrip(argv[2], argv[3]);
        if (c == "sfo-set" && argc == 6) return cmd_sfo_set(argv[2], argv[3], argv[4], argv[5]);
        if (c == "fself") return cmd_fself(argc, argv);
        if (c == "image2elf") return cmd_image2elf(argc, argv);
        if (c == "link-make" && argc == 5) {   // maintainer: the link shipped with the maker
            const Bytes link = make_link(retail_elf(read_file(argv[2]), argv[2]), read_file(argv[3]));
            write_file(argv[4], link);
            std::printf("link %zu bytes\n", link.size());
            return 0;
        }
        if (c == "link-apply" && argc == 5) {   // what the maker does with the player's retail big3
            write_file(argv[4], apply_link(retail_elf(read_file(argv[2]), argv[2]), read_file(argv[3])));
            return 0;
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    return usage();
}
