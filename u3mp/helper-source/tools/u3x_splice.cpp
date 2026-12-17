// u3x_splice: builds the helper's C++ part (u3x_fixes.cpp) into its main source u3_lan_profiles.cpp (u3_lan_profiles.c
// before v7.278) as assembly, so the helper build links it with the main file.
//
//   u3x_splice <helper build folder> [<private .cpp>]
//
// Compiles <folder>/u3x_fixes.cpp with clang++ (the helper's freestanding flags, x86_64 ELF, no SSE, hidden visibility)
// to assembly, cleans it for top-level asm (drops .file / .ident / .addrsig / the GNU-stack note, renames local .L labels
// to .Lu3x_ so they cannot clash with the C part's), and writes it as one __asm__ block between the u3x markers at the end of
// <folder>/u3_lan_profiles.c (added there the first time). Run it after every change to u3x_fixes.cpp and before the
// helper build. Clang: U3X_CLANGXX, else C:/msys64/clang64/bin/clang++.exe on Windows and clang++ elsewhere.
// With a second argument (the private u3x_private.cpp), u3x_fixes.cpp followed by that file is compiled as ONE translation
// unit (a temporary file in <folder> includes both), so the private code sees all of u3x_fixes.cpp. The u3_lan_profiles.c
// written then holds the private code's machine code: it is private and must never go to the public repository.
// Without the second argument the tool does exactly what it did before (public-only builds).
// Optimisation level (ps3net/SPACE.md step 1): -Os for helper folders named lan-lobby-v<version>[-...] with version 7.253
// or later, -O2 for older versions and other folder names (so an old work folder rebuilds byte for byte). --opt=<level>
// (O2, Os, Oz, ...) anywhere on the command line overrides it.
// Sections the C++ part may use: .text.ext / .rodata.ext (region B), .bss.u3ext.* (C), .text.pl01a / .rodata.pl01a (A),
// and since v7.254 .text.d / .rodata.d (region D; u3_helper_build refuses them for older versions).
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static const char *const BEGIN = "/* ===== u3x (C++): generated from u3x_fixes.cpp by helper-source/tools/u3x_splice; do not edit by hand ===== */";
static const char *const END = "/* ===== end u3x ===== */";

static std::string read_all(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot read " + p.string());
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

static void write_all(const fs::path &p, const std::string &t) {
    fs::path tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) throw std::runtime_error("cannot write " + tmp.string());
        f << t;
    }
    fs::rename(tmp, p);
}

// region D (helpers v7.254 on, ps3net/IMPL-v7.254-regionD.md): .text.d / .rodata.d and their .<anything> subsections
// (the same rule as u3_helper_build's d_section; the builder refuses them for older versions)
static bool d_section(const std::string &n) {
    for (const std::string p : {".text.d", ".rodata.d"})
        if (n.compare(0, p.size(), p) == 0 && (n.size() == p.size() || n[p.size()] == '.')) return true;
    return false;
}

static bool ident(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '$';
}

// one assembly line, or "" when it is dropped
static std::string clean(const std::string &line) {
    size_t a = line.find_first_not_of(" \t");
    std::string t = a == std::string::npos ? "" : line.substr(a);
    for (const char *drop : {".file", ".ident", ".addrsig", ".section\t\".note.GNU-stack\"", ".section \".note.GNU-stack\""})
        if (t.rfind(drop, 0) == 0) return "";
    std::string out;
    for (size_t i = 0; i < line.size(); i++) {   // .Lxxx -> .Lu3x_xxx where .L starts a name
        if (line[i] == '.' && i + 1 < line.size() && line[i + 1] == 'L' && (i == 0 || !ident(line[i - 1])) &&
            i + 2 < line.size() && ident(line[i + 2])) {
            out += ".Lu3x_";
            i++;
            continue;
        }
        out += line[i];
    }
    return out;
}

static std::string c_string(const std::string &s) {
    std::string r = "\"";
    for (char c : s) {
        if (c == '\\' || c == '"') r += '\\';
        if (c == '\t') { r += "\\t"; continue; }
        r += c;
    }
    return r + "\\n\"";
}

// "Os" for a folder lan-lobby-v<major>.<minor>[-...] at 7.253 or later, else "O2"
static std::string opt_for(const fs::path &dir) {
    fs::path p = fs::absolute(dir).lexically_normal();
    if (p.filename().empty()) p = p.parent_path();
    const std::string n = p.filename().string(), pre = "lan-lobby-v";
    if (n.rfind(pre, 0) != 0) return "O2";
    int major = 0, minor = 0;
    if (std::sscanf(n.c_str() + pre.size(), "%d.%d", &major, &minor) != 2) return "O2";
    return major > 7 || (major == 7 && minor >= 253) ? "Os" : "O2";
}

int main(int argc, char **argv) {
    try {
        std::vector<std::string> args;
        std::string opt;
        for (int i = 1; i < argc; i++) {
            const std::string a = argv[i];
            if (a.rfind("--opt=", 0) == 0) opt = a.substr(6);
            else args.push_back(a);
        }
        if (args.size() != 1 && args.size() != 2) {
            std::cerr << "usage: u3x_splice <helper build folder> [<private .cpp>] [--opt=<O2|Os|...>]\n";
            return 2;
        }
        // the helper's main file: u3_lan_profiles.cpp (C++, v7.278 on) or u3_lan_profiles.c (before)
        const fs::path dir = args[0], fixes = dir / "u3x_fixes.cpp", s = dir / "u3x_fixes.s";
        const fs::path c = fs::exists(dir / "u3_lan_profiles.cpp") ? dir / "u3_lan_profiles.cpp" : dir / "u3_lan_profiles.c";
        if (!fs::exists(fixes) || !fs::exists(c)) throw std::runtime_error("need u3x_fixes.cpp and u3_lan_profiles.cpp in " + dir.string());
        if (opt.empty()) opt = opt_for(dir);
        if (opt.size() > 4 || opt[0] != 'O' || opt.find_first_not_of("O0123sz") != std::string::npos)
            throw std::runtime_error("bad --opt level: " + opt);
        fs::path cpp = fixes;
        if (args.size() == 2) {   // one translation unit: u3x_fixes.cpp, then the private file
            const fs::path priv = fs::absolute(args[1]);
            if (!fs::exists(priv)) throw std::runtime_error("cannot read " + priv.string());
            cpp = dir / "u3x_both.tmp.cpp";
            write_all(cpp, "#include \"" + fs::absolute(fixes).generic_string() + "\"\n#include \"" + priv.generic_string() + "\"\n");
        }
        const char *env = std::getenv("U3X_CLANGXX");
#ifdef _WIN32
        const std::string clang = env && *env ? env : "C:/msys64/clang64/bin/clang++.exe";
        const char *const outer = "\"";   // cmd.exe drops the first and last quote of the line
#else
        const std::string clang = env && *env ? env : "clang++";
        const char *const outer = "";
#endif
        const std::string cmd = outer + ("\"" + clang) + "\" --target=x86_64-unknown-elf -std=c++20 -" + opt + " -ffreestanding -fno-builtin -fPIC "
                                "-fvisibility=hidden -mno-red-zone -mno-sse -fno-stack-protector -fno-asynchronous-unwind-tables "
                                "-fno-jump-tables -fno-exceptions -fno-rtti -fno-threadsafe-statics -nostdlibinc -S \"" +
                                cpp.string() + "\" -o \"" + s.string() + "\"" + outer;
        const int rc = std::system(cmd.c_str());
        if (cpp != fixes) fs::remove(cpp);
        if (rc != 0) throw std::runtime_error("clang++ failed");
        std::istringstream as(read_all(s));
        fs::remove(s);
        std::string block = std::string(BEGIN) + "\n__asm__(\n", line;
        size_t lines = 0;
        std::string section = ".text";   // clang's output starts in .text
        while (std::getline(as, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::string t = clean(line);
            if (t.empty()) continue;
            const size_t a = t.find_first_not_of(" \t");
            const std::string d = t.substr(a);
            if (d == ".text") { section = ".text"; continue; }   // not passed on: it would move the C part's code
            if (d.rfind(".section", 0) == 0) {
                size_t p = d.find_first_not_of(" \t", 8), q = d.find_first_of(", \t", p);
                section = d.substr(p, q == std::string::npos ? std::string::npos : q - p);
            }
            if (d.rfind(".type", 0) == 0 && d.find("@function") != std::string::npos && section != ".text.ext" &&
                section != ".text.pl01a" && !(d_section(section) && section.rfind(".text.d", 0) == 0))
                throw std::runtime_error("a function outside .text.ext / .text.pl01a / .text.d (missing U3X_FN?): " + d);
            if (t.find("GOTPCREL") != std::string::npos || t.find("@PLT") != std::string::npos ||
                t.find("memset") != std::string::npos || t.find("memcpy") != std::string::npos)
                throw std::runtime_error("the C++ part needs something the helper link cannot resolve: " + t);
            if (t.find(".section") != std::string::npos && t.find(".text.ext") == std::string::npos &&
                t.find(".rodata.ext") == std::string::npos && t.find(".bss.u3ext.") == std::string::npos &&
                t.find(".text.pl01a") == std::string::npos && t.find(".rodata.pl01a") == std::string::npos &&
                !(d.rfind(".section", 0) == 0 && d_section(section)))
                throw std::runtime_error("the C++ part uses a section outside .text.ext / .rodata.ext / .bss.u3ext.* / "
                                         ".text.pl01a / .rodata.pl01a / .text.d / .rodata.d: " + t);
            block +=" " + c_string(t) + "\n";
            lines++;
        }
        block += " \"\\t.text\\n\");\n" + std::string(END) + "\n";
        std::string src = read_all(c);
        const size_t b = src.find(BEGIN), e = src.find(END);
        if (b == std::string::npos) {
            if (!src.empty() && src.back() != '\n') src += '\n';
            src += block;
        } else {
            if (e == std::string::npos || e < b) throw std::runtime_error("u3x begin marker without end marker");
            size_t ee = e + std::string(END).size();
            if (ee < src.size() && src[ee] == '\n') ee++;
            src = src.substr(0, b) + block + src.substr(ee);
        }
        write_all(c, src);
        std::cout << "u3x_splice: " << lines << " assembly lines from u3x_fixes.cpp" << (args.size() == 2 ? " + the private file" : "")
                  << " into u3_lan_profiles.c (-" << opt << ")\n";
        return 0;
    } catch (const std::exception &x) {
        std::cerr << "u3x_splice: " << x.what() << "\n";
        return 1;
    }
}
