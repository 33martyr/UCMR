cmake_minimum_required(VERSION 3.21)
# The launcher's window in Qt 6, all in C++: Qt Quick's own items (rectangles, texts, mouse areas, positioners) built
# from C++, no QML. Open this folder in Qt Creator to edit it. The launcher itself is native/uncharted_native.dll's core,
# which this program runs (see README.md).
project(UCMRLauncherQt VERSION 1.0 LANGUAGES CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../tools/maintainer_key.cmake")   # official with the maintainer key, else a test build

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Quick Widgets)
# Qt Quick's item classes (QQuickRectangle, QQuickText, ...) are in its private headers; since Qt 6.9 they are a
# package of their own
if (Qt6_VERSION VERSION_GREATER_EQUAL 6.9)
    find_package(Qt6 REQUIRED COMPONENTS QuickPrivate)
endif()
qt_standard_project_setup(REQUIRES 6.5)

qt_add_executable(UCMRLauncher
    src/main.cpp
    src/backend.cpp
    src/backend.h
    src/discimage.cpp
    src/discimage.h
    src/ps3iso.cpp
    src/ps3iso.h
    src/navigator.cpp
    src/navigator.h
    src/effects.cpp
    src/effects.h
    src/theme.h
    src/ui.cpp
    src/ui.h
    src/controls.cpp
    src/controls.h
    src/page.cpp
    src/page.h
    src/window.cpp
    src/window.h
    src/shots.cpp
    src/shots.h
    src/startup.cpp
    src/startup.h
)
target_include_directories(UCMRLauncher PRIVATE native)   # native.h: the core's API types
if (WIN32)
    # a window program, no console; named as players start it (the package's top folder, tools/package_windows.sh)
    set_target_properties(UCMRLauncher PROPERTIES WIN32_EXECUTABLE ON OUTPUT_NAME UCMR_Launcher)
    # version information, manifest and icon (Qt's window icon is the resource named IDI_ICON1)
    include(../tools/winres/ucmr.cmake)
    # The package (tools/package_windows.sh) puts this program in its top folder and Qt in launcher-qt\ beside it; its
    # manifest then names that folder (assets/UCMR_Launcher.manifest). Off for a build run from its own folder.
    option(UCMR_QT_FOLDER "Qt's DLLs are in launcher-qt\\ beside the program (the package's layout)" OFF)
    if (UCMR_QT_FOLDER)
        ucmr_winres(UCMRLauncher "UCMR Launcher" ICON IDI_ICON1 assets/UCMR.ico MANIFEST assets/UCMR_Launcher.manifest)
        # Qt reads :/qt/etc/qt.conf before a file beside the program: its plugins are in launcher-qt\ too
        qt_add_resources(UCMRLauncher "qtconf" PREFIX "/qt/etc" BASE assets FILES assets/qt.conf)
    else()
        ucmr_winres(UCMRLauncher "UCMR Launcher" ICON IDI_ICON1 assets/UCMR.ico)
    endif()
elseif (APPLE)
    # macOS: the window is the app (UCMR.app, tools/package_macos.sh): its Info.plist names it, its icon and the oldest
    # macOS; the package's files go into its Contents/Resources/UCMR (src/main.cpp bundleEnvironment)
    file(READ ../tools/VERSION UCMR_VERSION)
    string(STRIP "${UCMR_VERSION}" UCMR_VERSION)
    # the processor macOS starts the app for (Info.plist LSArchitecturePriority): the one it is built for, x86-64
    # unless CMAKE_OSX_ARCHITECTURES says arm64 (the arm64 package, tools/package_macos.sh)
    if (CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR (NOT CMAKE_OSX_ARCHITECTURES AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm64"))
        set(UCMR_MACOS_ARCH arm64)
    else()
        set(UCMR_MACOS_ARCH x86_64)
    endif()
    set_target_properties(UCMRLauncher PROPERTIES MACOSX_BUNDLE ON
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist.in
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${UCMR_VERSION}" MACOSX_BUNDLE_BUNDLE_VERSION "${UCMR_VERSION}")
else()
    # the package's own Qt libraries first (launcher-qt/lib, tools/package_linux.sh), so no LD_LIBRARY_PATH is needed;
    # the menu entry is written by the launcher core at its first start (native/shortcuts.cpp menu_entry)
    set_target_properties(UCMRLauncher PROPERTIES BUILD_RPATH "\$ORIGIN/lib" INSTALL_RPATH "\$ORIGIN/lib")
endif()

# the window's icon (QApplication::setWindowIcon), the logo on the start screen and in the side bar, the title font
qt_add_resources(UCMRLauncher "assets" PREFIX "/" FILES assets/UCMR.ico assets/logo.png assets/logo_wide.png assets/Base02.ttf)

target_link_libraries(UCMRLauncher PRIVATE Qt6::Core Qt6::Gui Qt6::Quick Qt6::QuickPrivate Qt6::Widgets)

install(TARGETS UCMRLauncher RUNTIME DESTINATION . BUNDLE DESTINATION .)   # (BUNDLE: the macOS app)
