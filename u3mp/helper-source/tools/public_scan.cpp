// public_scan: fails when a private item appears in a public file. Maintainer tool.
//
//   public_scan <items file> <file or folder>...      a folder is scanned recursively (".git" folders are skipped)
//   git ls-files | public_scan <items file> -          "-" reads the paths (one per line) from standard input
//
// The items file is private and never committed (the maintainer keeps it locally). One item per line, "#" starts a
// comment line:
//   <kind> num <value>     a number, 0x hex or decimal: found as a number token in any base (hex, decimal, negative
//                          decimal as the generated assembly writes it; with or without u / l suffixes), compared as a
//                          64-bit and as a 32-bit value, and as its raw little- and big-endian bytes (binary files)
//   <kind> word <value>    the same number, as a number token only (no raw-byte search)
//   <kind> text <text>     a text, found case-insensitively anywhere in a line
// The tool never prints an item: only "<file>:<line>: kind <kind>" per hit and the counts per kind at the end.
// Exit code: 0 no hit, 1 at least one hit, 2 usage or read error.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct Item {
    int kind;
    bool number, raw;
    uint64_t value;
    std::string text;   // lower case
};

static std::string lower(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

static bool ident(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static bool read_file(const fs::path &p, std::string &out) {
    std::ifstream f(p, std::ios::binary);
#ifdef _WIN32
    if (!f) {   // a path above the Windows length limit: again with the long-path prefix
        std::error_code ec;
        const fs::path a = fs::absolute(p, ec);
        if (ec || a.native().rfind(L"\\\\?\\", 0) == 0) return false;
        f.open(fs::path(L"\\\\?\\" + a.lexically_normal().make_preferred().native()), std::ios::binary);
    }
#endif
    if (!f) return false;
    std::ostringstream s;
    s << f.rdbuf();
    out = s.str();
    return true;
}

static std::vector<Item> read_items(const fs::path &p) {
    std::string all;
    if (!read_file(p, all)) throw std::runtime_error("cannot read the items file");
    std::vector<Item> items;
    std::istringstream in(all);
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        n++;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream l(line);
        Item it{};
        std::string type;
        if (!(l >> it.kind >> type)) throw std::runtime_error("items file line " + std::to_string(n) + ": bad line");
        std::string rest;
        std::getline(l, rest);
        const size_t a = rest.find_first_not_of(" \t");
        rest = a == std::string::npos ? "" : rest.substr(a);
        if (type == "num" || type == "word") {
            char *end = nullptr;
            it.number = true;
            it.raw = type == "num";
            it.value = std::strtoull(rest.c_str(), &end, 0);
            if (rest.empty() || (*end && *end != ' ' && *end != 'u' && *end != 'U'))
                throw std::runtime_error("items file line " + std::to_string(n) + ": bad number");
        } else if (type == "text") {
            if (rest.empty()) throw std::runtime_error("items file line " + std::to_string(n) + ": empty text");
            it.text = lower(rest);
        } else {
            throw std::runtime_error("items file line " + std::to_string(n) + ": type must be num, word or text");
        }
        items.push_back(it);
    }
    if (items.empty()) throw std::runtime_error("the items file holds no item");
    return items;
}

struct Scan {
    std::vector<Item> items;
    std::map<int, uint64_t> hits_per_kind;
    uint64_t files = 0, hit_files = 0;
    bool error = false;

    bool number_matches(const Item &it, uint64_t v, bool negative) const {
        if (negative) v = 0 - v;   // the two's complement word the assembly means
        return v == it.value || (it.value <= 0xffffffffu && (v & 0xffffffffu) == it.value);
    }

    static uint64_t line_at(const std::string &d, size_t off) {
        uint64_t line = 1;
        for (size_t i = 0; i < off; i++)
            if (d[i] == '\n') line++;
        return line;
    }

    void hit(const fs::path &p, uint64_t line, int kind, bool &file_hit) {
        std::cout << p.generic_string() << ":" << line << ": kind " << kind << "\n";
        hits_per_kind[kind]++;
        file_hit = true;
    }

    void file(const fs::path &p) {
        std::string d;
        if (!read_file(p, d)) {
            std::cerr << "public_scan: cannot read " << p.generic_string() << "\n";
            error = true;
            return;
        }
        files++;
        bool file_hit = false;
        // number tokens
        uint64_t line = 1;
        for (size_t i = 0; i < d.size();) {
            const unsigned char c = d[i];
            if (c == '\n') { line++; i++; continue; }
            if (!(c >= '0' && c <= '9')) {
                if (ident(c)) { while (i < d.size() && ident(d[i])) i++; } else i++;
                continue;
            }
            const bool negative = i > 0 && d[i - 1] == '-';
            uint64_t v = 0;
            size_t j = i;
            if (c == '0' && j + 1 < d.size() && (d[j + 1] == 'x' || d[j + 1] == 'X')) {
                j += 2;
                for (; j < d.size(); j++) {
                    const char h = d[j];
                    int x = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
                    if (x < 0) break;
                    v = v << 4 | static_cast<uint64_t>(x);
                }
            } else {
                for (; j < d.size() && d[j] >= '0' && d[j] <= '9'; j++) v = v * 10 + static_cast<uint64_t>(d[j] - '0');
            }
            for (const Item &it : items)
                if (it.number && number_matches(it, v, negative)) hit(p, line, it.kind, file_hit);
            while (j < d.size() && ident(d[j])) j++;   // suffixes and the rest of the token
            i = j;
        }
        // raw bytes of the numbers, texts
        const std::string low = lower(d);
        for (const Item &it : items) {
            if (it.number && it.raw) {
                const int width = it.value <= 0xffffffffu ? 4 : 8;
                std::string le, be;
                for (int k = 0; k < width; k++) le += static_cast<char>(it.value >> (8 * k));
                for (int k = width - 1; k >= 0; k--) be += static_cast<char>(it.value >> (8 * k));
                for (const std::string *pat : {&le, &be})
                    for (size_t at = d.find(*pat); at != std::string::npos; at = d.find(*pat, at + 1)) hit(p, line_at(d, at), it.kind, file_hit);
            } else if (!it.number) {
                for (size_t at = low.find(it.text); at != std::string::npos; at = low.find(it.text, at + 1)) hit(p, line_at(d, at), it.kind, file_hit);
            }
        }
        if (file_hit) hit_files++;
    }

    void path(const fs::path &p) {
        std::error_code ec;
        if (fs::is_directory(p, ec)) {
            for (auto it = fs::recursive_directory_iterator(p, ec); it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) break;
                if (it->is_directory() && it->path().filename() == ".git") { it.disable_recursion_pending(); continue; }
                if (it->is_regular_file()) file(it->path());
            }
            if (ec) { std::cerr << "public_scan: cannot list " << p.generic_string() << "\n"; error = true; }
        } else if (fs::is_regular_file(p, ec)) {
            file(p);
        } else {
            std::cerr << "public_scan: not found: " << p.generic_string() << "\n";
            error = true;
        }
    }
};

int main(int argc, char **argv) {
    try {
        if (argc < 3) {
            std::cerr << "usage: public_scan <items file> <file or folder>... | -\n";
            return 2;
        }
        Scan s;
        s.items = read_items(argv[1]);
        const fs::path items_file = fs::weakly_canonical(argv[1]);
        auto one = [&](const fs::path &p) {
            if (fs::weakly_canonical(p) != items_file) s.path(p);   // never report the list itself
        };
        for (int a = 2; a < argc; a++) {
            if (std::string(argv[a]) == "-") {
                std::string line;
                while (std::getline(std::cin, line)) {
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    if (!line.empty()) one(line);
                }
            } else {
                one(argv[a]);
            }
        }
        uint64_t total = 0;
        for (const auto &k : s.hits_per_kind) total += k.second;
        std::cout << "public_scan: " << s.files << " files, " << total << " hits in " << s.hit_files << " files";
        for (const auto &k : s.hits_per_kind) std::cout << "; kind " << k.first << ": " << k.second;
        std::cout << "\n";
        if (s.error) return 2;
        return total ? 1 : 0;
    } catch (const std::exception &x) {
        std::cerr << "public_scan: " << x.what() << "\n";
        return 2;
    }
}
