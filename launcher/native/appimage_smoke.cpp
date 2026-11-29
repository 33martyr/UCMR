// appimage_smoke.cpp - the AppImage's first start questions (appimage.cpp) end to end, for the CI: what is offered,
// installing in ~/Applications, and taking over a tar.gz install's data. The CI sets HOME, APPIMAGE (a copy of the
// AppImage, "running") and UNCHARTED_DATA_ROOT as the AppImage's runtime and start script do, and checks the restart
// after this program ends.
//   appimage_smoke <libuncharted_native.so> install <where it must go>
//   appimage_smoke <libuncharted_native.so> takeover <the tar.gz install>
// Prints one line per check; the exit code is the number of checks that failed.
#include "json.h"
#include "port.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace {

namespace fs = std::filesystem;
int failed = 0;

void check(bool ok, const char *what, const std::string &detail = "") {
    std::printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    if (!ok) ++failed;
}

template <typename Call> std::string text(Call call) {
    std::string out(1 << 16, '\0');
    int status = call(&out[0], (int)out.size());
    if (status < 0) {
        out.assign((size_t)-status, '\0');
        status = call(&out[0], (int)out.size());
    }
    out.resize(std::char_traits<char>::length(out.c_str()));
    return out;
}

std::string field(const json::Value &v, const char *key) {
    const json::Value *f = v.get(key);
    return f && f->kind == json::Value::String ? f->s : "";
}

}  // namespace

int main(int argc, char **argv) {
    const std::string mode = argc == 4 ? argv[2] : "";
    if (mode != "install" && mode != "takeover") {
        std::fprintf(stderr, "usage: appimage_smoke <libuncharted_native.so> install|takeover <path>\n");
        return 2;
    }
    void *lib = port::load_library(port::path_utf8(argv[1]));
    if (!lib) {
        std::printf("FAIL the core does not load: %s\n", argv[1]);
        return 1;
    }
    auto offer = (int (*)(const char *, const char *, char *, int))port::symbol(lib, "un_appimage_offer");
    auto install = (int (*)(const char *, int, char *, int))port::symbol(lib, "un_appimage_install");
    auto takeover = (int (*)(const char *, const char *, char *, int))port::symbol(lib, "un_appimage_takeover");
    check(offer && install && takeover, "the installer's functions are there");
    if (failed) return failed;
    std::string data, image;
    port::env("UNCHARTED_DATA_ROOT", data);
    port::env("APPIMAGE", image);
    const std::string user = data + "/analysis/uncharted-user", path = argv[3];

    json::Value offered;
    const std::string asked = text([&](char *o, int c) { return offer(data.c_str(), user.c_str(), o, c); });
    check(json::parse(asked, offered) && offered.is_object(), "the first start's questions", asked);
    std::error_code ec;
    if (mode == "install") {
        check(field(offered, "install") == path, "installing in ~/Applications is offered", asked);
        check(field(offered, "takeover").empty(), "no other install to take over", asked);
        const std::string why = text([&](char *o, int c) { return install(user.c_str(), 1, o, c); });
        check(why.empty(), "installed, restart waiting for this program", why);
        check(fs::is_regular_file(path, ec) && access(path.c_str(), X_OK) == 0, "the AppImage is there, executable", path);
        check(!fs::exists(image, ec), "and no longer in the download folder", image);
        check(fs::is_regular_file(user + "/appimage-install.txt", ec), "the answer is remembered");
        return failed;
    }
    check(field(offered, "takeover") == path, "the tar.gz install is offered", asked);
    {   // what the first start writes before the question is answered
        std::ofstream f(data + "/launcher.json");
        f << "{}\n";
    }
    const std::string why = text([&](char *o, int c) { return takeover(data.c_str(), path.c_str(), o, c); });
    check(why.empty(), "taken over, restart waiting for this program", why);
    std::string first;
    {
        std::ifstream f(data + "/uses-install.txt");
        std::getline(f, first);
    }
    check(first == path, "the data folder names it for the start script", first);
    check(fs::is_directory(data, ec) && !fs::is_symlink(data, ec) && fs::is_regular_file(data + "/launcher.json", ec),
          "the data folder itself stays as it is");
    return failed;
}
