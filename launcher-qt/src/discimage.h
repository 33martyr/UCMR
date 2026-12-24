// The PS3 folder choices of the Multiplayer setup, for a player whose game is a disc image (.iso): the launcher core
// asks for a folder, this asks "folder or disc image?" first, unpacks an image (ps3iso.h) beside itself and gives the
// core the unpacked PS3_GAME/USRDIR. The core and the imports know folders only.
#pragma once

#include "ps3iso.h"

#include <QObject>
#include <QTimer>

#include <atomic>
#include <thread>

class DiscImage : public QObject {
    Q_OBJECT
public:
    explicit DiscImage(QObject *parent = nullptr);
    ~DiscImage() override;
    // the core's folder question `title` is for a PS3 game: asks (message) and returns true; the answer comes as chosen
    bool ask(const QString &title);
    bool active() const { return m_step != Step::None; }
    void answer(const QVariant &value);   // the player's answer to the last message

signals:
    void message(const QString &kind, const QString &title, const QString &text);
    void progress(const QString &text);   // new text for the open "progress" message; "": close it
    void folderWanted();                  // the game is a folder: the core's own folder question goes on
    void chosen(const QString &folder);   // "": nothing was chosen

private:
    enum class Step { None, Ask, Pick, Unpack, Failed };
    void pick();
    void give(const QString &folder);   // the end: chosen
    void unpack(const std::filesystem::path &to);
    void poll();
    void fail(const QString &why);
    void finish(const std::filesystem::path &folder);
    QString progressText() const;
    Step m_step = Step::None;
    ps3iso::Game m_game = ps3iso::Game::U3;
    ps3iso::Disc m_disc;
    std::filesystem::path m_to;
    std::thread m_thread;
    std::atomic<uint64_t> m_written{0};
    std::atomic<bool> m_stop{false}, m_ended{false};
    bool m_ok = false;       // written by the thread before m_ended
    std::string m_error;
    QTimer m_poll;
};
