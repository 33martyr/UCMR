// startup.cpp - see startup.h. Issue #129: on SteamOS the launcher started in Desktop Mode but closed at once in Gaming
// Mode, where everything runs under gamescope. gamescope offers its programs an X server (Xwayland, DISPLAY) and a
// Wayland socket of its own, and the session says it is a Wayland one (XDG_SESSION_TYPE=wayland), so Qt takes its
// Wayland platform first; gamescope's socket is made for games, not for a desktop window (the likely cause: SteamOS's
// Desktop Mode is an X11 session, where Qt takes X11). Under gamescope the window now takes X11 first (Wayland only
// when X11 does not load), as Steam itself does there. Every start writes what it found to the start log, so a start
// that still fails can be read afterwards.
#include "startup.h"

#include <QByteArray>
#include <QGuiApplication>
#include <QObject>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QString>
#include <QtGlobal>
#ifdef __linux__
#include <QOpenGLContext>
#endif

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>
#ifdef __linux__
#include <fcntl.h>
#include <unistd.h>
#ifdef __GLIBC__
#include <execinfo.h>
#endif
#endif

namespace {

std::FILE *g_log = nullptr;   // the start log (UCMR_START_LOG), appended to; none: nothing is written
std::mutex g_lock;
long g_left = 1L << 20;   // at most about 1 MB of lines per start
QtMessageHandler g_previous = nullptr;
bool g_second = false;   // this is the second try (tryAgain): Qt's plugin messages go into the log too

bool isSet(const char *name)
{
    const char *value = std::getenv(name);
    return value && *value;
}

void logLine(const std::string &text)
{
    std::lock_guard<std::mutex> hold(g_lock);
    if (!g_log || g_left <= 0)
        return;
    char stamp[32] = "";
    const std::time_t now = std::time(nullptr);
    if (const std::tm *tm = std::localtime(&now))
        std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", tm);
    g_left -= std::fprintf(g_log, "%s window: %s\n", stamp, text.c_str());
    std::fflush(g_log);
}

#ifdef __linux__
std::vector<std::string> g_args;   // the program's arguments, for the second try (QApplication takes its own out of argv)
bool g_making = false;             // QApplication is being made: its platform plugin loads
int g_fd = -1;

void writeOut(const char *text)
{
    if (g_fd >= 0 && ::write(g_fd, text, std::strlen(text)) < 0) {}
}

// the program ended by a signal (a crash, or the abort after a fatal Qt error): what a signal handler may use. The signal,
// whether Qt was still starting (QApplication being made: its platform plugin, the display connection, the graphics
// driver), and the stack as the C library lists it (each frame's library and offset), so a crash names its library.
void ended(int signal)
{
    char text[] = "window: ended by signal 00";
    const std::size_t at = sizeof text - 3;
    text[at] = char('0' + signal / 10 % 10);
    text[at + 1] = char('0' + signal % 10);
    writeOut(text);
    writeOut(g_making ? " while Qt was starting (platform plugin, display, graphics driver)\n" : "\n");
#ifdef __GLIBC__
    void *frames[48];
    const int count = backtrace(frames, 48);
    writeOut("window: stack:\n");
    if (g_fd >= 0)
        backtrace_symbols_fd(frames, count, g_fd);
#endif
    std::signal(signal, SIG_DFL);
    std::raise(signal);
}

// Steam starts a game with its runtime's libraries first on the library path and its overlay preloaded: parts of a
// library list (split at any of `separators`) without those
std::string withoutSteam(const char *list, const char *separators)
{
    std::string out, part;
    const std::string all = list ? list : "";
    for (std::size_t i = 0; i <= all.size(); ++i) {
        if (i < all.size() && !std::strchr(separators, all[i])) {
            part += all[i];
            continue;
        }
        const bool steam = part.find("/steam-runtime") != std::string::npos || part.find("/ubuntu12_32") != std::string::npos ||
                           part.find("/ubuntu12_64") != std::string::npos ||
                           part.find("gameoverlayrenderer") != std::string::npos;
        if (!part.empty() && !steam)
            out += (out.empty() ? "" : ":") + part;
        part.clear();
    }
    return out;
}

void setOrUnset(const char *name, const std::string &value)
{
    if (value.empty())
        unsetenv(name);
    else
        setenv(name, value.c_str(), 1);
}

// No Qt platform plugin could be loaded (a fatal error while QApplication is made): the program starts once more in its
// place, without Steam's runtime libraries and overlay (an older copy of a library there can keep a plugin from
// loading), and with Qt's plugin messages in the start log, which then says why a plugin did not load.
void tryAgain()
{
    if (g_second || g_args.empty())
        return;
    setenv("UCMR_SAFE_START", "1", 1);
    setenv("QT_DEBUG_PLUGINS", "1", 1);
    setOrUnset("LD_LIBRARY_PATH", withoutSteam(std::getenv("LD_LIBRARY_PATH"), ":"));
    const char *preload = std::getenv("LD_PRELOAD");
    if (preload && std::strstr(preload, "gameoverlayrenderer"))   // kept for the game, as the starter does
        setenv("UCMR_STEAM_LD_PRELOAD", preload, 1);
    setOrUnset("LD_PRELOAD", withoutSteam(std::getenv("LD_PRELOAD"), ": "));
    logLine("starting once more: without Steam's runtime libraries and overlay, with Qt's plugin messages");
    std::vector<char *> argv;
    for (std::string &arg : g_args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    execv("/proc/self/exe", argv.data());
    logLine(std::string("could not start once more: ") + std::strerror(errno));
}

// gamescope (Steam's Gaming Mode, or a game started through gamescope on a desktop): it sets GAMESCOPE_WAYLAND_DISPLAY
// for the programs it runs, and its session names itself in XDG_CURRENT_DESKTOP (a list split at ':')
bool underGamescope()
{
    if (isSet("GAMESCOPE_WAYLAND_DISPLAY"))
        return true;
    const QList<QByteArray> desktops = qgetenv("XDG_CURRENT_DESKTOP").split(':');
    for (const QByteArray &desktop : desktops)
        if (desktop.trimmed().toLower() == "gamescope")
            return true;
    return false;
}
#endif

void handler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    const char *kind = nullptr;
    switch (type) {
    case QtWarningMsg: kind = "Qt warning"; break;
    case QtCriticalMsg: kind = "Qt error"; break;
    case QtFatalMsg: kind = "Qt fatal error"; break;
    default:   // Qt's debug and info lines only on the second try (the plugin messages)
        if (g_second)
            kind = "Qt";
        break;
    }
    if (kind)
        logLine(std::string(kind) + ": " + message.toStdString());
#ifdef __linux__
    if (type == QtFatalMsg && g_making)
        tryAgain();
#endif
    if (g_previous)
        g_previous(type, context, message);
}

const char *apiName(QSGRendererInterface::GraphicsApi api)
{
    switch (api) {
    case QSGRendererInterface::Software: return "software renderer";
    case QSGRendererInterface::OpenGL: return "OpenGL";
    case QSGRendererInterface::Vulkan: return "Vulkan";
    default: return "other renderer";
    }
}

}

namespace startup {

void beforeApplication(int argc, char **argv)
{
    g_second = isSet("UCMR_SAFE_START");
    const char *path = std::getenv("UCMR_START_LOG");   // tools/linux_starter/UCMR_Launcher.sh
    if (path && *path)
        g_log = std::fopen(path, "a");
    if (g_log)
        g_previous = qInstallMessageHandler(handler);
#ifdef __linux__
    for (int i = 0; i < argc; ++i)
        g_args.emplace_back(argv[i]);
    if (g_log) {
        g_fd = fileno(g_log);
        fcntl(g_fd, F_SETFD, FD_CLOEXEC);   // not handed on to the programs the launcher starts
        for (int signal : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT})
            std::signal(signal, ended);
#ifdef __GLIBC__
        void *frame[1];
        backtrace(frame, 1);   // its first call loads the unwinder: done here, not inside the signal handler
#endif
    }
    // The starter started this window without Steam's overlay (tools/linux_starter/UCMR_Launcher.sh: it is made for
    // games, and in Gaming Mode it crashed the window as Qt started) and kept Steam's LD_PRELOAD in
    // UCMR_STEAM_LD_PRELOAD. It goes back into this process's environment, which every program the launcher starts
    // takes (the game, its tools, an update's restart, which goes through the starter again); this window already has
    // its libraries loaded, so the overlay does not load into it.
    if (const char *steam = std::getenv("UCMR_STEAM_LD_PRELOAD")) {
        if (*steam)
            setenv("LD_PRELOAD", steam, 1);
        unsetenv("UCMR_STEAM_LD_PRELOAD");
        logLine("Steam's overlay is not in this window; the game gets it");
    }
    // Under gamescope X11 (Xwayland) first, Wayland only when X11 does not load; a platform the player set stays. The
    // game runtime (SDL) the same way: X11 first. Both only when the variable is not set already.
    if (underGamescope() && isSet("DISPLAY")) {
        if (!isSet("QT_QPA_PLATFORM")) {
            setenv("QT_QPA_PLATFORM", "xcb;wayland", 1);
            logLine("gamescope (Steam's Gaming Mode): X11 through Xwayland first (QT_QPA_PLATFORM=xcb;wayland)");
        }
        if (!isSet("SDL_VIDEO_DRIVER"))
            setenv("SDL_VIDEO_DRIVER", "x11,wayland", 1);
    }
    g_making = true;
#else
    (void)argc;
    (void)argv;
#endif
}

void afterApplication()
{
#ifdef __linux__
    g_making = false;
    if (g_second) {   // not handed on to a later start (the launcher restarting after its update) or the game
        unsetenv("UCMR_SAFE_START");
        unsetenv("QT_DEBUG_PLUGINS");
    }
#endif
    logLine(std::string("Qt ") + qVersion() + ", platform " + QGuiApplication::platformName().toStdString());
#ifdef __linux__
    // Qt Quick draws with OpenGL here; when no OpenGL context can be made (no working driver for this display), it
    // would stop with a fatal error at the first frame: its software renderer then draws the window instead. A renderer
    // the player chose stays; the offscreen platform (the package checks) is left to Qt as before.
    if (!isSet("QT_QUICK_BACKEND") && !isSet("QSG_RHI_BACKEND") && QGuiApplication::platformName() != "offscreen") {
        QOpenGLContext context;
        if (!context.create()) {
            QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
            logLine("no OpenGL context could be made: the window draws with Qt Quick's software renderer");
        }
    }
#endif
}

void windowMade(QQuickWindow *window)
{
    if (!g_log)
        return;
    QObject::connect(window, &QQuickWindow::frameSwapped, window, [window] {
        logLine(std::string("first frame shown (") + apiName(window->rendererInterface()->graphicsApi()) + ")");
    }, Qt::SingleShotConnection);
}

void finished(int code)
{
    logLine("closed with exit code " + std::to_string(code));
}

void note(const QString &text)
{
    logLine(text.toStdString());
}

}
