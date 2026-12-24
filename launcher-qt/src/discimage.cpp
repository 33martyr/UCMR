#include "discimage.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QVariant>

namespace fs = std::filesystem;

namespace {

QString text(const fs::path &p) { return QString::fromStdU16String(p.generic_u16string()); }
fs::path path(const QString &s) { return QFileInfo(s).filesystemFilePath(); }
QString gigabytes(uint64_t bytes) { return QString::number(double(bytes) / 1e9, 'f', 1) + QStringLiteral(" GB"); }

// room for the disc (and a little more) in a folder that can be written to
bool fits(const fs::path &folder, uint64_t bytes)
{
    std::error_code ec;
    const auto space = fs::space(folder, ec);
    if (ec || space.available < bytes + (uint64_t(1) << 29))
        return false;
    const fs::path probe = folder / "ucmr-write-test";
    const bool made = fs::create_directory(probe, ec);
    fs::remove(probe, ec);
    return made;
}

}  // namespace

DiscImage::DiscImage(QObject *parent) : QObject(parent)
{
    m_poll.setInterval(200);
    connect(&m_poll, &QTimer::timeout, this, &DiscImage::poll);
}

DiscImage::~DiscImage()
{
    m_stop = true;
    if (m_thread.joinable())
        m_thread.join();
}

bool DiscImage::ask(const QString &title)
{
    // the core's folder questions for a PS3 game (launcher-qt/native/core.cpp ask_path), by their titles: the core
    // of a Windows release may be an older one, so they are not told apart any other way
    if (active() || !(title.contains("PS3 Uncharted ") || title.contains("Uncharted 3 disc dump")))
        return false;
    m_game = title.contains("Uncharted 2") ? ps3iso::Game::U2 : ps3iso::Game::U3;
    m_step = Step::Ask;
    emit message("disc", "Your PS3 copy of the game",
                 "Is it a folder or a disc image (.iso)?\n\nA disc image is unpacked once, into a folder beside it.");
    return true;
}

void DiscImage::answer(const QVariant &value)
{
    if (m_step == Step::Unpack) {   // Cancel: poll() goes on when the thread has stopped and tidied up
        m_stop = true;
        return;
    }
    const QString said = m_step == Step::Ask ? value.toString() : QString();
    m_step = Step::Pick;
    // a file box runs its own event loop: it opens when the click on the message's button is over, not inside it
    if (said == "folder")
        QTimer::singleShot(0, this, [this] { m_step = Step::None; emit folderWanted(); });
    else if (said == "iso")
        QTimer::singleShot(0, this, &DiscImage::pick);
    else
        give({});
}

void DiscImage::give(const QString &folder)
{
    m_step = Step::None;
    emit chosen(folder);
}

void DiscImage::pick()
{
    const QString file = QFileDialog::getOpenFileName(nullptr, "Pick the disc image of your PS3 game", {},
                                                      "PS3 disc image (*.iso *.ISO)");
    if (file.isEmpty()) {
        give({});
        return;
    }
    std::string error;
    if (!ps3iso::open(path(file), m_game, m_disc, error)) {
        fail(QString::fromStdString(error));
        return;
    }
    fs::path parent = m_disc.image.parent_path();
    for (;;) {
        bool done = false;
        const fs::path to = ps3iso::place(m_disc, parent, done);
        if (done) {
            finish(to);
            return;
        }
        if (fits(parent, m_disc.bytes)) {
            unpack(to);
            return;
        }
        const QString other = QFileDialog::getExistingDirectory(
            nullptr, "Not enough room here: pick a folder with " + gigabytes(m_disc.bytes) + " free for the unpacked disc", text(parent));
        if (other.isEmpty()) {
            give({});
            return;
        }
        parent = path(other);
    }
}

void DiscImage::unpack(const fs::path &to)
{
    m_step = Step::Unpack;
    m_to = to;
    m_written = 0;
    m_stop = m_ended = false;
    m_thread = std::thread([this] {
        m_ok = ps3iso::unpack(m_disc, m_to, [this](uint64_t n) { m_written = n; return !m_stop; }, m_error);
        m_ended = true;
    });
    m_poll.start();
    emit message("progress", "Unpacking the disc image", progressText());
}

QString DiscImage::progressText() const
{
    const uint64_t n = m_written;
    return QString("%1 % (%2 of %3)\n\n%4").arg(m_disc.bytes ? n * 100 / m_disc.bytes : 0).arg(gigabytes(n), gigabytes(m_disc.bytes), text(m_to));
}

void DiscImage::poll()
{
    if (!m_ended) {
        if (!m_stop)
            emit progress(progressText());
        return;
    }
    m_poll.stop();
    m_thread.join();
    if (!m_stop)
        emit progress({});
    if (m_ok)   // also when Cancel came after the last file: the folder is there and complete
        finish(m_to);
    else if (m_error.empty())
        give({});
    else
        fail(QString::fromStdString(m_error));
}

void DiscImage::fail(const QString &why)
{
    m_step = Step::Failed;
    emit message("error", "The disc image can't be used", why);
}

void DiscImage::finish(const fs::path &folder) { give(text(folder / "PS3_GAME" / "USRDIR")); }
