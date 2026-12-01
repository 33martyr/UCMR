// startup.h - the window's start on Linux: the Qt platform it takes under gamescope (Steam's Gaming Mode), a renderer
// that works, one more try when no Qt platform plugin loads, and the start log the starter names (UCMR_START_LOG).
// Windows and macOS start as before: their starters set no start log, and the Linux parts are not built there.
#pragma once

class QQuickWindow;
class QString;

namespace startup {

// before QApplication: the start log, the platform choice under gamescope (QT_QPA_PLATFORM, SDL_VIDEO_DRIVER for the game)
void beforeApplication(int argc, char **argv);
// after QApplication: the platform Qt took into the log; Qt Quick's software renderer when no OpenGL context can be made
void afterApplication();
// the window: its first frame into the log
void windowMade(QQuickWindow *window);
// a line of the launcher's own into the log (the core's state)
void note(const QString &text);
// the program's end, with its exit code, into the log
void finished(int code);

}
