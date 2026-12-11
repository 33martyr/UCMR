// dctools/serverdata.cpp: see serverdata.hpp.
#include "serverdata.hpp"
#include "psarc.hpp"

#include <mutex>

namespace u3::serverdata {
namespace {

const uint32_t LEVEL_LIST = 0x4E45F19F;   // net18.bin's download list: {char *dir, char *name}
const uint32_t ACTOR_LIST = 0x5A4731D2;   // net18.bin's actor list: 0x20-byte entries, name at +8, download flag at +0x1c

std::string cstr(const Bytes &d, uint32_t o) {
    std::string s;
    while (o < d.size() && d[o]) s += char(d[o++]);
    return s;
}
bool safe_part(const std::string &s) { return !s.empty() && s.find("..") == std::string::npos && s.find('\\') == std::string::npos; }

// the table of `sid` in a DC00 file: its count and array offset (false: none)
bool table(const Bytes &d, uint32_t sid, uint32_t &count, uint32_t &array) {
    if (d.size() < 0x18 || std::string(d.begin(), d.begin() + 4) != "DC00") return false;
    const uint32_t n = be32(d, 0x14);
    for (uint32_t i = 0; i < n && 0x24 + uint64_t(i) * 12 <= d.size(); i++) {
        if (be32(d, 0x18 + i * 12) != sid) continue;
        const uint32_t o = be32(d, 0x18 + i * 12 + 8);
        if (uint64_t(o) + 8 > d.size()) return false;
        count = be32(d, o);
        array = be32(d, o + 4);
        return count < 4096;
    }
    return false;
}

}  // namespace

Bytes File::read() const {
    if (!entry) return read_file(upath(archive));
    Psarc p(upath(archive));
    return p.read(entry);
}

std::vector<std::pair<std::string, std::string>> level_list(const Bytes &d) {
    std::vector<std::pair<std::string, std::string>> out;
    uint32_t n = 0, a = 0;
    if (!table(d, LEVEL_LIST, n, a) || uint64_t(a) + uint64_t(n) * 8 > d.size()) return out;
    for (uint32_t k = 0; k < n; k++) {
        const std::string dir = cstr(d, be32(d, a + k * 8)), name = cstr(d, be32(d, a + k * 8 + 4));
        if (safe_part(dir) && safe_part(name) && name.find('/') == std::string::npos) out.emplace_back(dir, name);
    }
    return out;
}

std::vector<std::string> actor_list(const Bytes &d) {
    std::vector<std::string> out;
    uint32_t n = 0, a = 0;
    if (!table(d, ACTOR_LIST, n, a) || uint64_t(a) + uint64_t(n) * 0x20 > d.size()) return out;
    for (uint32_t k = 0; k < n; k++) {
        if (!be32(d, a + k * 0x20 + 0x1c)) continue;
        const std::string name = cstr(d, be32(d, a + k * 0x20 + 8));
        if (safe_part(name) && name.find('/') == std::string::npos) out.push_back(name);
    }
    return out;
}

const std::map<std::string, File> &files(const std::string &usrdir) {
    static std::mutex mu;
    static std::map<std::string, std::map<std::string, File>> made;
    std::lock_guard<std::mutex> lock(mu);
    if (auto it = made.find(usrdir); it != made.end()) return it->second;
    auto &out = made[usrdir];
    if (usrdir.empty() || !fs::is_regular_file(upath(usrdir + "/net18.bin"))) return out;
    const Bytes net18 = read_file(upath(usrdir + "/net18.bin"));
    for (const auto &[dir, name] : level_list(net18)) {
        const std::string pack = usrdir + "/" + dir + "/" + name + "-7.psarc";
        if (!fs::is_regular_file(upath(pack))) continue;   // listed, not served
        Psarc p(upath(pack));
        for (size_t i = 0; i < p.names.size(); i++) {
            std::string m = p.names[i];
            while (!m.empty() && m[0] == '/') m.erase(0, 1);
            if (!m.empty()) out[dir + "/" + m] = {pack, i + 1};
        }
    }
    for (const std::string &a : actor_list(net18)) {
        const std::string rel = "build/main/actor33/" + a + ".pak";
        if (fs::is_regular_file(upath(usrdir + "/" + rel))) out[rel] = {usrdir + "/" + rel, 0};
    }
    return out;
}

std::map<std::string, File> paks(const std::string &usrdir, const std::string &dir) {
    std::map<std::string, File> out;
    const std::string pre = dir + "/";
    for (const auto &[path, f] : files(usrdir))
        if (path.size() > pre.size() + 4 && path.compare(0, pre.size(), pre) == 0 && path.find('/', pre.size()) == std::string::npos &&
            path.compare(path.size() - 4, 4, ".pak") == 0)
            out[path.substr(pre.size(), path.size() - pre.size() - 4)] = f;
    return out;
}

}  // namespace u3::serverdata
