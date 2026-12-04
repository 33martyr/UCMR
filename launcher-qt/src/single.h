// single.h - one launcher per data folder. Two launchers on one data folder both signed in to RPCN with the same
// account, and the server keeps only one of those sessions: the second window showed no friends ("Sign in to see your
// friends") while the first, often forgotten on another desktop, kept the connection. A second start now brings the
// running launcher's window to the front and ends.
#pragma once

#include <functional>

class QObject;

namespace single {

// Called before the launcher core starts. true: a launcher for this data folder is already running and was asked to
// show its window, so this one ends. false: this is the only one; `show` runs whenever a later start asks for the window.
bool alreadyRunning(QObject *owner, std::function<void()> show);

}  // namespace single
