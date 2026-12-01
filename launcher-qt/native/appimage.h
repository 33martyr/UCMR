// appimage.h - the AppImage package (tools/package_appimage.sh) as the launcher core sees it; Linux only
// (appimage.cpp). Its update is in updater.cpp; the installing at the first start is in appimage.cpp.
#pragma once
#ifndef _WIN32
#include <string>

namespace appimage {

// The AppImage the launcher runs from: $APPIMAGE (set by the AppImage's runtime; the file itself when it is reached
// through a link) when the AppImage's start script gave the launcher a data folder of its own (UNCHARTED_DATA_ROOT,
// tools/linux_starter); else "" (the tarball's folder).
std::string running();

// Starts `image` once this process has ended (the launcher closes after this); false with `error` when it can't.
bool restart(const std::string &image, std::string &error);

}  // namespace appimage
#endif
