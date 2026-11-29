// update_smoke.cpp - the launcher's AppImage update (updater.cpp) end to end, for the CI, against a releases list that a
// local web server hands out (UNCHARTED_UPDATE_API, plain http on 127.0.0.1): it must pick the release's AppImage
// (never its tarball), download and check it, put it in place of the running AppImage and start it once this program
// has ended. The CI sets APPIMAGE (the AppImage "running": a copy) and UNCHARTED_DATA_ROOT, as the AppImage's runtime
// and start script do, and checks the restart after this program ends.
//   update_smoke <libuncharted_native.so> <installed version> <the release's version>
// Prints one line per check; the exit code is the number of checks that failed.
#include "native.h"
#include "json.h"
#include "port.h"

#include <cstdio>
#include <string>

namespace {

int failed = 0;

void check(bool ok, const char *what, const std::string &detail = "") {
    std::printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    if (!ok) ++failed;
}

// a text call of the core's convention (native.h)
template <typename Call> std::string text(Call call, int &status) {
    std::string out(1 << 16, '\0');
    status = call(&out[0], (int)out.size());
    if (status < 0) {
        out.assign((size_t)-status, '\0');
        status = call(&out[0], (int)out.size());
    }
    out.resize(std::char_traits<char>::length(out.c_str()));
    return out;
}

}  // namespace

int main(int argc, char **argv) {
    if (argc != 4 && !(argc == 5 && std::string(argv[4]) == "read-only")) {
        std::fprintf(stderr, "usage: update_smoke <libuncharted_native.so> <installed version> <release version> [read-only]\n");
        return 2;
    }
    void *lib = port::load_library(port::path_utf8(argv[1]));
    if (!lib) {
        std::printf("FAIL the core does not load: %s\n", argv[1]);
        return 1;
    }
    auto latest = (int (*)(const char *, int, char *, int))port::symbol(lib, "un_update_latest");
    auto download = (int (*)(const char *, const un_path_char *, char *, int))port::symbol(lib, "un_update_download");
    auto stage = (int (*)(const un_path_char *, const un_path_char *, const char *, char *, int))port::symbol(lib, "un_update_stage");
    auto apply = (int (*)(const un_path_char *, const un_path_char *, char *, int))port::symbol(lib, "un_update_start_apply");
    check(latest && download && stage && apply, "the update's functions are there");
    if (failed) return failed;
    std::string data, image;
    port::env("UNCHARTED_DATA_ROOT", data);
    port::env("APPIMAGE", image);

    int status = 0;
    const std::string found = text([&](char *o, int c) { return latest(argv[2], 30, o, c); }, status);
    json::Value release;
    const bool parsed = status == 0 && json::parse(found, release) && release.is_object();
    check(parsed, "a newer release is found", found);
    if (!parsed) return failed;
    const json::Value *url = release.get("url");
    check(url && url->kind == json::Value::String && url->s.size() > 9 &&
              url->s.compare(url->s.size() - 9, 9, ".AppImage") == 0,
          "the AppImage is the release's file for an AppImage", url && url->kind == json::Value::String ? url->s : "");

    const std::string request = json::dump(release, false);
    const std::string archive = text([&](char *o, int c) { return download(request.c_str(), data.c_str(), o, c); }, status);
    check(status == 0, "downloaded with the release's SHA-256", archive);
    if (status != 0) return failed;

    const std::string staged = text([&](char *o, int c) { return stage(archive.c_str(), data.c_str(), argv[3], o, c); }, status);
    if (argc == 5) {   // the AppImage's folder can't be written to: no update, the download kept where the player sees it
        check(status != 0, "a folder that can't be written to stops the update", staged);
        const std::string kept = data + "/UCMR_linux-" + argv[3] + ".AppImage";
        std::error_code ec;
        check(std::filesystem::is_regular_file(port::path_utf8(kept), ec) && staged.find(kept) != std::string::npos,
              "the download is kept in the data folder and named in the message", kept);
        return failed;
    }
    check(status == 0, "its VERSION is the release's", staged);
    if (status != 0) return failed;

    const std::string answer = text([&](char *o, int c) { return apply(data.c_str(), staged.c_str(), o, c); }, status);
    check(status == 0, "put in place of the running AppImage, restart waiting for this program", answer);
    std::error_code ec;
    check(!port::path_utf8(image).empty() && std::filesystem::is_regular_file(port::path_utf8(image), ec),
          "the AppImage is there", image);
    return failed;
}
