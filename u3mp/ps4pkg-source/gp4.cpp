// gp4.cpp - see gp4.h.
#include "gp4.h"

#include <fstream>
#include <set>
#include <stdexcept>

namespace fs = std::filesystem;

namespace ps4pkg {

namespace {

std::string xml(const std::string &s) {   // an attribute value
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}

// the folders of the update as nested <dir> elements (every parent of a file)
void dirs(std::string &out, const std::set<std::string> &all, const std::string &parent, int depth) {
    for (const std::string &d : all) {
        const size_t cut = d.rfind('/');
        if ((cut == std::string::npos ? std::string() : d.substr(0, cut)) != parent) continue;
        const std::string name = cut == std::string::npos ? d : d.substr(cut + 1), pad(size_t(2 * depth), ' ');
        std::string inner;
        dirs(inner, all, d, depth + 1);
        out += pad + "<dir targ_name=\"" + xml(name) + "\"" + (inner.empty() ? "/>\n" : ">\n" + inner + pad + "</dir>\n");
    }
}

}  // namespace

fs::path write_project(const PkgProject &p, const fs::path &dir) {
    std::error_code ec;
    fs::create_directories(dir / "files", ec);
    std::string files;
    std::set<std::string> folders;
    for (const PkgFile &f : p.files) {
        fs::path from = f.source;
        if (from.empty()) {   // made here: written into the project folder
            from = dir / "files" / fs::u8path(f.path);
            fs::create_directories(from.parent_path(), ec);
            std::ofstream o(from, std::ios::binary | std::ios::trunc);
            if (!o.write(reinterpret_cast<const char *>(f.data.data()), std::streamsize(f.data.size())))
                throw std::runtime_error("cannot write " + from.u8string());
        }
        files += "    <file targ_path=\"" + xml(f.path) + "\" orig_path=\"" + xml(fs::absolute(from).make_preferred().u8string()) + "\"/>\n";
        for (size_t cut = f.path.find('/'); cut != std::string::npos; cut = f.path.find('/', cut + 1)) folders.insert(f.path.substr(0, cut));
    }
    std::string tree;
    dirs(tree, folders, "", 2);
    const fs::path gp4 = dir / "project.gp4";
    std::ofstream o(gp4, std::ios::binary | std::ios::trunc);
    o << "<?xml version=\"1.0\" encoding=\"utf-8\" standalone=\"yes\"?>\n"
         "<psproject fmt=\"gp4\" version=\"1000\">\n"
         "  <volume>\n"
         "    <volume_type>pkg_ps4_patch</volume_type>\n"
         "    <volume_id>PS4VOLUME</volume_id>\n"
         "    <volume_ts>2026-01-01 00:00:00</volume_ts>\n"
         "    <package content_id=\"" << xml(p.content_id) << "\" passcode=\"00000000000000000000000000000000\" "
         "storage_type=\"digital50\" app_type=\"full\" app_path=\"\" />\n"
         "  </volume>\n"
         "  <files img_no=\"0\">\n" << files << "  </files>\n"
         "  <rootdir>\n" << tree << "  </rootdir>\n"
         "</psproject>\n";
    if (!o.flush()) throw std::runtime_error("cannot write " + gp4.u8string());
    return gp4;
}

}  // namespace ps4pkg
