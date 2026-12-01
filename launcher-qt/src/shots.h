// shots.h - `--screenshots <folder>`: a maintainer check that saves the window for every game and tab (shots.cpp)
#pragma once

#include <QString>

class Backend;
class Navigator;
class QQuickWindow;

void startScreenshots(QQuickWindow *window, Backend *backend, Navigator *navigator, const QString &dir);
