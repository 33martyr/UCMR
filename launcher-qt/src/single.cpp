// single.cpp - see single.h. A local socket (Unix: a socket file in the temporary folder; Windows: a named pipe) named
// after the data folder: the first launcher listens on it, a later one connects, sends "show" and ends. Every update
// restart starts the new launcher only after the old one has ended (native/appimage.cpp restart, the macOS and Windows
// installers), so it never meets itself here.
#include "single.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QString>

#include <cstdlib>

namespace {

// The data folder as the launcher core takes it (native/port.h data_root): UNCHARTED_DATA_ROOT when the AppImage's start
// script or the macOS app set it (never on Windows), else the program's own package.
QString dataFolder()
{
#ifndef _WIN32
    const char *data = std::getenv("UNCHARTED_DATA_ROOT");
    if (data && data[0] == '/')
        return QFileInfo(QString::fromUtf8(data)).canonicalFilePath();
#endif
    return QDir(QCoreApplication::applicationDirPath()).canonicalPath();
}

QString socketName()
{
    // short and free of path characters: a hash of the folder (a Unix socket path has room for about 100 bytes)
    const QByteArray hash = QCryptographicHash::hash(dataFolder().toUtf8(), QCryptographicHash::Sha256).toHex().left(24);
    return "UCMR-launcher-" + QString::fromLatin1(hash);
}

bool askToShow(const QString &name)
{
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(1000))
        return false;
    socket.write("show\n");
    socket.flush();
    socket.waitForBytesWritten(1000);
    socket.disconnectFromServer();
    return true;
}

}  // namespace

namespace single {

bool alreadyRunning(QObject *owner, std::function<void()> show)
{
    const QString name = socketName();
    if (askToShow(name))
        return true;
    auto *server = new QLocalServer(owner);
    server->setSocketOptions(QLocalServer::UserAccessOption);   // only this user's launchers
    if (!server->listen(name)) {
        // a socket file left by a launcher that did not end cleanly (Unix): nobody answers on it, so it goes
        QLocalServer::removeServer(name);
        if (!server->listen(name)) {
            delete server;   // the window still works; it is only not found by a later start
            return false;
        }
    }
    QObject::connect(server, &QLocalServer::newConnection, server, [server, show] {
        while (QLocalSocket *socket = server->nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            const auto read = [socket, show] {
                if (socket->readAll().contains("show"))
                    show();
            };
            QObject::connect(socket, &QLocalSocket::readyRead, socket, read);
            if (socket->bytesAvailable())   // already here before the connection above
                read();
        }
    });
    return false;
}

}  // namespace single
