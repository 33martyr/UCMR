// web.h - plain downloads through the launcher's HTTP code (updater.cpp: WinHTTP on Windows, libcurl elsewhere), for
// files whose content the caller checks against a hash it already holds (core.cpp: RPCS3's key files by SHA-256, Sony's
// PS3 update packages by SHA-1). Plain http is accepted for that reason only.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace web {

// The body of url, up to `limit` bytes.
bool get(const std::string &url, std::string &body, std::string &error, uint64_t limit = 16 << 20);

// Saves url as `file` (size bytes), through file + ".part": a part from an earlier try is continued (HTTP Range), and a
// connection that hangs or drops is made again. progress(done, size) is called as bytes arrive.
bool download(const std::string &url, const std::filesystem::path &file, uint64_t size,
              const std::function<void(uint64_t, uint64_t)> &progress, std::string &error);

}  // namespace web
