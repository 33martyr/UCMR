#include "window.h"

#include "backend.h"
#include "controls.h"
#include "effects.h"
#include "page.h"
#include "theme.h"

#include <QDir>
#include <QGuiApplication>
#include <QQuickGraphicsConfiguration>
#include <QImageReader>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QPainter>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QWheelEvent>

#include <QPainterPath>
#include <QRegion>
#include <QSurfaceFormat>
#include <QtQuick/private/qquickclipnode_p.h>   // Linux and macOS: the rounded corners (ownCorners)

#include <algorithm>
#include <cmath>
#include <memory>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ui {

namespace {

using theme::sansSemi;

// The window has no system frame (its title buttons are its own): a press on an empty part of the header or the side
// bar's logo moves it through the window system (Windows, X11, Wayland and macOS alike), a double click maximizes it.
class WindowDragArea : public QQuickItem {
public:
    explicit WindowDragArea(QQuickItem *parent) : QQuickItem(parent) { setAcceptedMouseButtons(Qt::LeftButton); }
protected:
    void mousePressEvent(QMouseEvent *e) override {
        if (QQuickWindow *w = window()) w->startSystemMove();
        e->accept();
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        if (QQuickWindow *w = window())
            w->visibility() == QWindow::Maximized ? w->showNormal() : w->showMaximized();
        e->accept();
    }
};

// a thin strip along an edge (or a corner) that resizes the window through the window system (X11, Wayland, macOS;
// on Windows the edges are the system's own: LauncherWindow::nativeEvent, so a press never reaches these there)
class ResizeGrip : public QQuickItem {
public:
    ResizeGrip(QQuickItem *parent, Qt::Edges edges) : QQuickItem(parent), m_edges(edges) {
        setAcceptedMouseButtons(Qt::LeftButton);
        const bool h = edges & (Qt::LeftEdge | Qt::RightEdge), v = edges & (Qt::TopEdge | Qt::BottomEdge);
        const bool main = (edges == (Qt::TopEdge | Qt::LeftEdge)) || (edges == (Qt::BottomEdge | Qt::RightEdge));
        setCursor(h && v ? (main ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor) : h ? Qt::SizeHorCursor : Qt::SizeVerCursor);
        setZ(2000);
    }
protected:
    void mousePressEvent(QMouseEvent *e) override {
        if (QQuickWindow *w = window()) w->startSystemResize(m_edges);
        e->accept();
    }
private:
    Qt::Edges m_edges;
};

// Windows: the window keeps a sizing frame (WS_THICKFRAME) that takes no room (WM_NCCALCSIZE: all of it is the page),
// and its edges answer the system's hit test as resize edges (WM_NCHITTEST). Windows then resizes it itself, drawing
// it at every step (a window without that frame could only be resized by moving its edge by hand, and it showed black
// until the mouse stopped), and snapping and the maximize animation work as for any window.
void systemFrame(QWindow *w)
{
#ifdef _WIN32
    const HWND h = reinterpret_cast<HWND>(w->winId());
    const LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
    const LONG_PTR want = style | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;
    if (want != style) {
        SetWindowLongPtrW(h, GWL_STYLE, want);
        SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
#else
    (void)w;
#endif
}

// Rounded window corners. Windows 11 rounds a window's corners itself when asked (DwmSetWindowAttribute,
// DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_ROUND: smooth edges, square again when maximized). Asked each time the
// window is shown (LauncherWindow::event: the native window must exist by then). Returns false where the system does
// not (Windows 10, Linux, macOS). Linux and macOS round them in the window itself instead (ownCorners). No window
// shape (mask) is used: a shape kept the size it was made at, a resized window was then drawn only inside it, and
// Wayland takes a shape for input only.
bool systemRoundsCorners(QWindow *w)
{
#ifdef _WIN32
    using SetAttribute = long(__stdcall *)(HWND, DWORD, const void *, DWORD);
    static const auto set = reinterpret_cast<SetAttribute>(
        reinterpret_cast<void *>(GetProcAddress(LoadLibraryW(L"dwmapi.dll"), "DwmSetWindowAttribute")));
    const DWORD round = 2;   // DWMWCP_ROUND
    return set && set(reinterpret_cast<HWND>(w->winId()), 33, &round, sizeof round) >= 0;
#else
    (void)w;
    return false;
#endif
}

// Linux and macOS (X11, Wayland, Cocoa): the corners Windows 11 draws, made by the window itself. The window is
// transparent (an alpha channel, the background colour drawn by an item instead) and its whole content is clipped to
// a rounded rectangle: Qt Quick's own clip node of the root item, given a radius (QQuickDefaultClipNode::setRadius),
// which the scene graph then clips with through the stencil buffer. Square while maximized or full screen, as on
// Windows 11. Must run before the native window exists (the constructor): the alpha channel is part of its format.
void ownCorners(QQuickWindow *w, qreal *radius)
{
#ifndef _WIN32
    QSurfaceFormat f = w->format();
    f.setAlphaBufferSize(8);
    w->setFormat(f);
    w->setColor(Qt::transparent);
    w->contentItem()->setClip(true);
    // the scene graph is synchronized with the window's items here (the window's thread waits meanwhile): the root
    // item's clip node exists by then, and its rectangle (kept up to date by Qt Quick) is made again with the radius
    QObject::connect(w, &QQuickWindow::afterSynchronizing, w, [w, radius] {
        if (QQuickDefaultClipNode *n = QQuickItemPrivate::get(w->contentItem())->clipNode(); n && n->radius() != *radius) {
            n->setRadius(*radius);
            n->update();
        }
    }, Qt::DirectConnection);
    auto square = [w, radius] {
        *radius = w->visibility() == QWindow::Maximized || w->visibility() == QWindow::FullScreen ? 0 : 8;   // DWM's 8 px
        w->update();
    };
    QObject::connect(w, &QWindow::visibilityChanged, w, square);
    square();
#else
    (void)w;
    (void)radius;
#endif
}

// "SETUP" -> "Setup"
QString titleCase(const QString &s) { return s.isEmpty() ? s : s.left(1).toUpper() + s.mid(1).toLower(); }

// the window's keys and the message box's: arrows, Tab, Enter / Space, Escape, Delete drive it like a controller
class KeyItem : public QQuickItem {
public:
    using QQuickItem::QQuickItem;
protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        event->setAccepted(context().navigator->key(event->key(), int(event->modifiers())));
    }
};

// Binding capture for CONTROLS: while a slot is armed, this layer lies over the whole window and hands whatever comes
// first (a key press, a mouse click or a scroll of the wheel) to Backend::capture, which passes it on to pages.cpp
// act_controls.
class CaptureLayer : public QQuickItem {
public:
    CaptureLayer(QQuickItem *parent, Backend *backend) : QQuickItem(parent), m_backend(backend)
    {
        setAcceptedMouseButtons(Qt::AllButtons);
    }
protected:
    // Qt key -> the Tk keysym the page's capture expects (controls.cpp TK_TO_SDL)
    static QString keysym(const QKeyEvent *event)
    {
        const int k = event->key();
        switch (k) {
        case Qt::Key_Space: return "space";
        case Qt::Key_Return: return "Return";
        case Qt::Key_Enter: return "KP_Enter";
        case Qt::Key_Escape: return "Escape";
        case Qt::Key_Tab: return "Tab";
        case Qt::Key_Backspace: return "BackSpace";
        case Qt::Key_Up: return "Up";
        case Qt::Key_Down: return "Down";
        case Qt::Key_Left: return "Left";
        case Qt::Key_Right: return "Right";
        case Qt::Key_Insert: return "Insert";
        case Qt::Key_Delete: return "Delete";
        case Qt::Key_Home: return "Home";
        case Qt::Key_End: return "End";
        case Qt::Key_PageUp: return "Prior";
        case Qt::Key_PageDown: return "Next";
        case Qt::Key_CapsLock: return "Caps_Lock";
        case Qt::Key_Comma: return "comma";
        case Qt::Key_Period: return "period";
        case Qt::Key_Slash: return "slash";
        case Qt::Key_Semicolon: return "semicolon";
        case Qt::Key_Apostrophe: return "apostrophe";
        case Qt::Key_BracketLeft: return "bracketleft";
        case Qt::Key_BracketRight: return "bracketright";
        case Qt::Key_Backslash: return "backslash";
        case Qt::Key_Minus: return "minus";
        case Qt::Key_Equal: return "equal";
        case Qt::Key_QuoteLeft: return "grave";
        case Qt::Key_Shift: return event->nativeScanCode() == 0x36 ? "Shift_R" : "Shift_L";
        case Qt::Key_Control: return event->nativeScanCode() == 0x11d ? "Control_R" : "Control_L";
        case Qt::Key_Alt: return event->nativeScanCode() == 0x138 ? "Alt_R" : "Alt_L";
        default: break;
        }
        if (k >= Qt::Key_F1 && k <= Qt::Key_F24)
            return "F" + QString::number(k - Qt::Key_F1 + 1);
        if (k >= Qt::Key_A && k <= Qt::Key_Z)
            return QString(QChar(k)).toLower();
        if (k >= Qt::Key_0 && k <= Qt::Key_9)
            return QString(QChar(k));
        return event->text();
    }
    void keyPressEvent(QKeyEvent *event) override
    {
        event->accept();
        if (!event->isAutoRepeat())
            m_backend->capture(keysym(event), "");
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        const char *name = nullptr;
        switch (event->button()) {
        case Qt::LeftButton: name = "left"; break;
        case Qt::RightButton: name = "right"; break;
        case Qt::MiddleButton: name = "middle"; break;
        case Qt::BackButton: name = "x1"; break;
        case Qt::ForwardButton: name = "x2"; break;
        default: break;
        }
        event->accept();
        if (name)
            m_backend->capture("", name);
    }
    void wheelEvent(QWheelEvent *event) override
    {
        event->accept();
        m_backend->capture("", event->angleDelta().y() > 0 ? "wheel_up" : "wheel_down");
    }
private:
    Backend *m_backend;
};

// under a modal message box: takes every press, move, wheel step and hover, so the window under it stays still
class Blocker : public QQuickItem {
public:
    explicit Blocker(QQuickItem *parent) : QQuickItem(parent)
    {
        setAcceptedMouseButtons(Qt::AllButtons);
        setAcceptHoverEvents(true);
    }
protected:
    void mousePressEvent(QMouseEvent *event) override { event->accept(); }
    void wheelEvent(QWheelEvent *event) override { event->accept(); }
    void hoverEnterEvent(QHoverEvent *event) override { event->accept(); }
    void hoverMoveEvent(QHoverEvent *event) override { event->accept(); }
};

int jsRoundInt(qreal v)
{
    return int(std::floor(v + 0.5));
}

} // namespace

// --- ArtItem --------------------------------------------------------------------------------------------------------

ArtItem::ArtItem(QQuickItem *parent) : QQuickItem(parent)
{
}

void ArtItem::setSource(const QUrl &url)
{
    if (url == m_source)
        return;
    m_source = url;
    m_image = QImage();
    if (url.isLocalFile()) {
        QImageReader reader(url.toLocalFile());
        m_image = reader.read();
    }
    emit sourceChanged(url);
    updatePainted();
}

void ArtItem::geometryChange(const QRectF &now, const QRectF &before)
{
    QQuickItem::geometryChange(now, before);
    if (now.width() != before.width())
        updatePainted();
}

// scaled to the width, up or down, keeping the picture's shape
void ArtItem::updatePainted()
{
    qreal pw = 0, ph = 0;
    if (!m_image.isNull()) {
        pw = width();
        ph = width() * m_image.height() / m_image.width();
    }
    setImplicitHeight(ph);
    if (pw != m_paintedWidth || ph != m_paintedHeight) {
        m_paintedWidth = pw;
        m_paintedHeight = ph;
        emit paintedGeometryChanged();
    }
}

// --- MessageDialog --------------------------------------------------------------------------------------------------

MessageDialog::MessageDialog(QQuickItem *overlay, Backend *backend, Navigator *navigator)
    : QObject(overlay), m_overlay(overlay), m_backend(backend), m_navigator(navigator)
{
    connect(overlay, &QQuickItem::widthChanged, this, &MessageDialog::place);
    connect(overlay, &QQuickItem::heightChanged, this, &MessageDialog::place);
}

void MessageDialog::ask(int id, const QString &kind, const QString &title, const QString &message, const QString &detail)
{
    if (m_popup) {
        m_queue.append({id, kind, title, message, detail});
        return;
    }
    m_now = {id, kind, title, message, detail};
    open();
}

void MessageDialog::cancel()   // B / Escape: Cancel, No, or OK for a plain message
{
    const QString kind = m_now.kind;
    const bool question = kind != "info" && kind != "warning" && kind != "error";
    reply(question ? (kind == "yesnocancel" ? QVariant() : QVariant(false)) : QVariant(true));
}

void MessageDialog::progress(const QString &text)
{
    if (!m_popup || m_now.kind != "progress")
        return;
    if (!text.isEmpty()) {
        m_message->setText(text);
        return;
    }
    close();
    next();
}

void MessageDialog::close()
{
    if (m_popup) {
        for (QQuickItem *i : {m_dim.data(), m_popup.data()}) {
            i->setParentItem(nullptr);
            i->deleteLater();
        }
        m_dim = m_popup = nullptr;
        m_content = nullptr;
        m_navigator->dialogClosed();
        if (QQuickWindow *w = m_overlay->window())
            w->contentItem()->setFocus(true);
    }
}

void MessageDialog::reply(const QVariant &value)
{
    close();
    m_backend->answer(m_now.id, value);
    next();
}

void MessageDialog::next()
{
    if (!m_queue.isEmpty()) {
        const Question q = m_queue.takeFirst();
        ask(q.id, q.kind, q.title, q.message, q.detail);
    }
}

void MessageDialog::open()
{
    const QString kind = m_now.kind;
    const bool question = kind != "info" && kind != "warning" && kind != "error", progress = kind == "progress";
    auto *dim = new Blocker(m_overlay);
    fill(dim, m_overlay);
    auto *shade = rect(dim, QColor("#a0000000"));
    fill(shade, dim);
    m_dim = dim;
    auto *popup = item(m_overlay);
    m_popup = popup;
    auto *bg = rect(popup, theme::panel);
    fill(bg, popup);
    bg->setRadius(20);
    border(bg, theme::line);
    auto *content = new KeyItem(popup);
    m_content = content;
    content->setPosition(QPointF(26, 26));

    // the heading: a round mark and the title
    auto *mark = rect(content, kind == "error" ? theme::red : theme::gold);
    mark->setSize(QSizeF(30, 30));
    mark->setRadius(15);
    auto *markText = text(mark, kind == "error" ? "!" : (question && !progress ? "?" : "i"), theme::ink, 17, theme::serif, true);
    centerIn(markText, mark);
    auto *title = text(content, m_now.title.isEmpty() ? QStringLiteral("Uncharted Launcher") : m_now.title, theme::text,
                       theme::fontSection, sansSemi);
    title->setElideMode(QQuickText::ElideRight);
    // the message, scrolling when it is long
    auto *view = new QQuickFlickable(content);
    view->setClip(true);
    auto *message = text(view->contentItem(), m_now.message + (m_now.detail.isEmpty() ? QString() : "\n\n" + m_now.detail),
                         theme::muted, theme::fontBody);
    message->setWrapMode(QQuickText::Wrap);
    m_message = message;
    message->setLineHeight(1.15);
    auto *bar = new ScrollBar(view, view, 10, false);
    // the buttons
    QList<QQuickRectangle *> buttons;
    if (question)
        buttons << pillButton(content, kind == "yesno" || kind == "yesnocancel" ? "No" : "Cancel", "secondary", false,
                              "dialog:no", [this] { reply(false); });
    if (kind == "yesnocancel")
        buttons << pillButton(content, "Cancel", "secondary", false, "dialog:cancel", [this] { reply(QVariant()); });
    if (kind == "disc")   // DiscImage: what the player's PS3 game is
        buttons << pillButton(content, "Disc image (.iso)", "secondary", false, "dialog:iso", [this] { reply("iso"); });
    QQuickRectangle *ok = progress ? buttons.first() : kind == "disc"
        ? pillButton(content, "Folder", "primary", false, "dialog:folder", [this] { reply("folder"); })
        : pillButton(content, question ? (kind == "okcancel" ? "OK" : (kind == "retrycancel" ? "Retry" : "Yes")) : "OK",
                     "primary", false, "dialog:ok", [this] { reply(true); });
    if (!progress)
        buttons << ok;

    auto arrange = [this, popup, content, mark, title, view, message, bar, buttons] {
        const qreal w = std::min<qreal>(560, m_overlay->width() - 80), inner = w - 52;
        popup->setWidth(w);
        content->setWidth(inner);
        // heading row: the mark, then the title in the rest of the width, both centred in its height
        title->setWidth(inner - 42);
        const qreal rowH = std::max<qreal>(30, title->implicitHeight());
        mark->setPosition(QPointF(0, jsRoundInt((rowH - 30) / 2)));
        title->setPosition(QPointF(42, jsRoundInt((rowH - title->implicitHeight()) / 2)));
        message->setWidth(inner);
        const qreal viewH = std::min<qreal>(360, message->implicitHeight());
        // the rows as Qt Quick Layouts snap them to whole pixels: each row's height rounded up, then the spacing
        const qreal viewY = std::ceil(rowH) + 14;
        view->setPosition(QPointF(0, viewY));
        view->setSize(QSizeF(inner, viewH));
        view->setContentWidth(message->implicitWidth());
        view->setContentHeight(message->implicitHeight());
        bar->place(inner - bar->width(), 0, viewH);
        // buttons at the right, centred in a row as high as the tallest
        qreal total = 0, rowHeight = 0;
        for (QQuickRectangle *b : buttons) {
            total += b->implicitWidth();
            rowHeight = std::max(rowHeight, b->implicitHeight());
        }
        total += 10 * (buttons.size() - 1);
        const qreal buttonsY = viewY + std::ceil(viewH) + 14;
        qreal x = jsRoundInt(inner - total);
        for (QQuickRectangle *b : buttons) {
            b->setPosition(QPointF(jsRoundInt(x), buttonsY + jsRoundInt((rowHeight - b->implicitHeight()) / 2)));
            x += b->implicitWidth() + 10;
        }
        const qreal h = buttonsY + rowHeight;
        content->setHeight(h);
        popup->setHeight(h + 52);
        place();
    };
    arrange();
    connect(message, &QQuickItem::implicitHeightChanged, popup, arrange);
    connect(title, &QQuickItem::implicitHeightChanged, popup, arrange);
    connect(m_overlay, &QQuickItem::widthChanged, popup, arrange);
    content->forceActiveFocus();
    m_navigator->dialogOpened(ok);
}

void MessageDialog::place()   // centred in the window
{
    if (m_popup)
        m_popup->setPosition(QPointF((m_overlay->width() - m_popup->width()) / 2, (m_overlay->height() - m_popup->height()) / 2));
}

// --- LauncherWindow -------------------------------------------------------------------------------------------------

LauncherWindow::LauncherWindow(Backend *backend, Navigator *navigator) : m_backend(backend), m_navigator(navigator)
{
    context().backend = backend;
    context().navigator = navigator;
    setColor(theme::bg);
    setTitle(QStringLiteral("UCMR"));
    setFlags(flags() | Qt::FramelessWindowHint);   // the title buttons are the window's own (buildTitleButtons)
    // Qt Quick's shader pipeline cache: in the launcher's own folder, never Qt's default place in the user's profile
    // (%LOCALAPPDATA%, ~/.cache, ~/Library/Caches); without a data folder there is no cache on disk at all
    {
        QQuickGraphicsConfiguration config = graphicsConfiguration();
        config.setAutomaticPipelineCache(false);
        if (!backend->dataFolder().isEmpty()) {
            const QString cache = QDir(backend->dataFolder()).filePath("analysis/uncharted-user/pipeline-cache.bin");
            config.setPipelineCacheLoadFile(cache);
            config.setPipelineCacheSaveFile(cache);
        }
        setGraphicsConfiguration(config);
    }
    // 1180 x 640, or the screen's free area when that is smaller (a 1280 x 800 screen at 125%: the title buttons and
    // PLAY stay on the screen; this window has no system frame to fall back on)
    if (QScreen *s = screen())
        setMinimumSize(QSize(std::min(1180, s->availableGeometry().width()), std::min(640, s->availableGeometry().height())));
    else
        setMinimumSize(QSize(1180, 640));
    const int available = screen() ? screen()->availableVirtualGeometry().height() : 980;
    resize(theme::windowWidth, std::min(940, available - 40));
    const QColor backgroundTint("#9a0b0b0d");   // over the frosted picture
    QQuickItem *root = contentItem();
#ifndef _WIN32
    ownCorners(this, &m_cornerRadius);   // the window is transparent now: its colour is drawn here, under everything
    fill(rect(root, theme::bg), root);
#endif

    // Frosted background: the cover art across the whole window (cropped, top-aligned), blurred and darkened, so text on
    // it stays readable (FrostedImage: effects.cpp). The page's rounded edges draw it again (PageView).
    m_background = new FrostedImage(root);
    fill(m_background, root);
    m_background->setBlurMax(64);
    m_background->setBlur(0.85);
    m_background->setSaturation(-0.2);
    auto *tint = rect(root, backgroundTint);
    fill(tint, root);

    m_layout = new KeyItem(root);
    fill(m_layout, root);
    m_layout->setFocus(true);

    // header art carrying the title and one card per game: the picture fades out into the frosted background
    m_hero = item(m_layout);
    m_hero->setClip(true);
    m_hero->setProperty("navZone", 1);
    auto *artHolder = item(m_hero);   // the picture the game cards' glass samples; not drawn (its holder has no height)
    artHolder->setClip(true);
    m_art = new ArtItem(artHolder);
    connect(m_hero, &QQuickItem::widthChanged, artHolder, [this, artHolder] { artHolder->setWidth(m_hero->width()); });
    // what is drawn: the picture, erased along a smooth vertical gradient (solid at the top, fully transparent at the
    // bottom), so it melts into the blurred background behind the window with no edge
    m_picture = new PaintedItem(m_hero, [this](QPainter *p, qreal w, qreal h) {
        if (m_art->image().isNull() || m_art->paintedHeight() <= 0)
            return;
        // as the window's Canvas drew it: scaled to whole pixels (nearest pixel), placed at a whole pixel
        const QImage scaled = m_art->image().scaled(int(m_art->width()), int(m_art->paintedHeight()));
        p->drawImage(int(m_art->x()), int(m_art->y()), scaled);
        p->setCompositionMode(QPainter::CompositionMode_DestinationOut);
        // full transparency before the very bottom, so no single pixel row survives as a thin line
        QLinearGradient fade(0, h * 0.40, 0, h * 0.94);
        fade.setColorAt(0.0, QColor(0, 0, 0, 0));
        fade.setColorAt(0.55, QColor(0, 0, 0, 153));
        fade.setColorAt(1.0, QColor(0, 0, 0, 255));
        p->fillRect(QRectF(-2, -2, w + 4, h + 4), fade);
    });
    fill(m_picture, m_hero);
    // a dark veil over the picture where text and buttons sit (the left with the game title, the top right with the
    // title buttons), so they stay readable on a bright cover
    auto *veil = new PaintedItem(m_hero, [](QPainter *p, qreal w, qreal h) {
        QLinearGradient left(0, 0, w * 0.55, 0);
        left.setColorAt(0.0, QColor(0, 0, 0, 170));
        left.setColorAt(0.6, QColor(0, 0, 0, 90));
        left.setColorAt(1.0, QColor(0, 0, 0, 0));
        p->fillRect(QRectF(0, 0, w, h), left);
        QRadialGradient corner(QPointF(w, 0), 260);
        corner.setColorAt(0.0, QColor(0, 0, 0, 150));
        corner.setColorAt(1.0, QColor(0, 0, 0, 0));
        p->fillRect(QRectF(0, 0, w, h), corner);
        // faded out toward the bottom, as the picture itself is: no edge where the header ends
        p->setCompositionMode(QPainter::CompositionMode_DestinationIn);
        QLinearGradient down(0, 0, 0, h);
        down.setColorAt(0.0, QColor(0, 0, 0, 255));
        down.setColorAt(0.45, QColor(0, 0, 0, 255));
        down.setColorAt(0.92, QColor(0, 0, 0, 0));
        p->fillRect(QRectF(0, 0, w, h), down);
    });
    fill(veil, m_hero);
    connect(m_art, &ArtItem::paintedGeometryChanged, m_picture, [this] { m_picture->update(); });
    connect(m_art, &QQuickItem::xChanged, m_picture, [this] { m_picture->update(); });
    connect(m_art, &ArtItem::sourceChanged, m_picture, [this] { m_picture->update(); });
    // the empty part of the header moves the window (it has no system title bar); a double click maximizes it
    auto *drag = new WindowDragArea(m_hero);
    fill(drag, m_hero);
    // the selected game on the picture: "Uncharted 2" over its title, and over both, in small letters, the launcher's,
    // recipe's and helper's versions (the column starts that line higher, so the game's name stays where it was)
    auto *titles = column(m_hero, 2);
    m_heroVersions = text(titles, QString(), theme::muted, 11, theme::sans);
    m_heroVersions->setElideMode(QQuickText::ElideRight);
    auto placeTitles = [this, titles] { titles->setPosition(QPointF(theme::gutter, 52 - m_heroVersions->height() - 2)); };
    connect(m_heroVersions, &QQuickItem::heightChanged, titles, placeTitles);
    placeTitles();
    m_heroSub = text(titles, QString(), theme::gold, 15, sansSemi);
    m_heroTitle = text(titles, QString(), theme::text, 30, theme::serif, true);
    m_heroTitle->setWrapMode(QQuickText::WordWrap);
    m_heroTitle->setMaximumLineCount(2);
    m_heroTitle->setElideMode(QQuickText::ElideRight);
    m_cards = row(m_hero, 12);
    right(m_cards, m_hero, QQuickAnchors::RightAnchor, theme::gutter);
    top(m_cards, m_hero, QQuickAnchors::TopAnchor, 52);

    buildSidebar();
    buildTitleButtons();

    m_sectionCard = rect(m_layout, theme::card);   // the shown page's own sections (showPage)
    m_sectionCard->setRadius(theme::radiusCard);
    border(m_sectionCard, theme::cardLine);
    m_sectionCard->setZ(1);   // over the page's empty left edge, which draws the window background
    m_sectionCard->setWidth(theme::sectionsWidth);
    m_sectionList = column(m_sectionCard, 4);
    m_sectionList->setPosition(QPointF(8, 8));
    m_sectionList->setProperty("navZone", 3);
    m_sectionList->setProperty("navColumn", true);
    connect(m_sectionList, &QQuickItem::implicitHeightChanged, m_sectionCard,
            [this] { m_sectionCard->setHeight(m_sectionList->implicitHeight() + 16); });
    m_page = new PageView(m_layout, m_background, backgroundTint);
    buildFooter();
    buildGrips();

    // starting: the launcher core gets ready (a second or two)
    m_starting = rect(root, theme::bg);
    fill(m_starting, root);
    auto *startColumn = column(m_starting, 14);
    centerIn(startColumn, m_starting);
    auto *startTitle = text(startColumn, QStringLiteral("UNCHARTED"), theme::gold, 44, theme::serif, true);
    hcenter(startTitle, startColumn);
    m_startingText = text(startColumn, QStringLiteral("Starting..."), theme::muted, theme::fontBody);
    hcenter(m_startingText, startColumn);
    auto ready = [this] {
        m_starting->setVisible(!m_backend->ready());
        m_startingText->setText(m_backend->error().isEmpty() ? QStringLiteral("Starting...") : m_backend->error());
        m_startingText->setColor(m_backend->error().isEmpty() ? theme::muted : theme::red);
    };
    ready();
    connect(backend, &Backend::readyChanged, this, ready);

    m_capture = new CaptureLayer(root, backend);
    fill(m_capture, root);
    m_capture->setZ(50);
    m_capture->setVisible(false);

    // the window's top layer: an open dropdown list, the message box
    m_overlay = item(root);
    fill(m_overlay, root);
    m_overlay->setZ(1000);
    context().overlay = m_overlay;
    m_dialog = new MessageDialog(m_overlay, backend, navigator);

    // a controller slot waits for its button: Escape cancels it
    m_padEscape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    m_padEscape->setEnabled(false);
    connect(m_padEscape, &QShortcut::activated, this, [this] { m_backend->capture("Escape", ""); });

    // the content follows the window's size (also while it is hidden, as for --play and --screenshots)
    auto resized = [this] {
        contentItem()->setSize(QSizeF(width(), height()));
        layout();
    };
    connect(this, &QWindow::widthChanged, this, resized);
    connect(this, &QWindow::heightChanged, this, resized);
    contentItem()->setSize(QSizeF(width(), height()));
    connect(backend, &Backend::chromeChanged, this, &LauncherWindow::chrome);
    connect(backend, &Backend::pageChanged, this, &LauncherWindow::showPage);
    connect(backend, &Backend::messageRequested, this,
            [this](int dialog, const QString &kind, const QString &title, const QString &message, const QString &detail) {
                m_dialog->ask(dialog, kind, title, message, detail);
            });
    connect(backend, &Backend::messageProgress, this, [this](const QString &text) { m_dialog->progress(text); });
    navigator->setup(m_layout, m_dialog);   // controller and keyboard navigation (navigator.cpp)
    layout();
    chrome();
    showPage();
}

// A window that is still shown when the program ends (an exit that does not go through Backend::finished, which hides
// it first) is hidden here, while it is whole. Otherwise Qt hides it in QWindow's destructor, after this class's items
// and the content item are gone, and the handlers of that change (layout()) used them: a crash while closing, seen on
// macOS. A window that is hidden already, or was never shown (--play), is left as it is.
LauncherWindow::~LauncherWindow()
{
    if (isVisible())
        hide();
}

// The window: the side bar on the left (full height), and right of it the header art (168) with the selected game
// and the game cards, the page (the rest; a page's own sections, when it has some, are listed on its left) and the
// floating PLAY bar with a gap under it. The title buttons sit in the top right corner; thin grips along the edges
// resize the window (none while it is maximized).
void LauncherWindow::layout()
{
    const qreal w = contentItem()->width(), h = contentItem()->height(), s = sidebarWidth();
    m_sidebar->setPosition(QPointF(0, 0));
    m_sidebar->setSize(QSizeF(s, h));
    m_hero->setPosition(QPointF(s, 0));
    m_hero->setSize(QSizeF(w - s, 168));
    const qreal pageTop = 176;
    const qreal pageHeight = std::max<qreal>(0, h - pageTop - 10 - 76 - 16);
    // the page's own sections, when it has some: the same gap to the side bar as to the page's cards (which start one
    // gutter into the page)
    constexpr qreal gap = 16;
    const qreal beside = m_sections.isEmpty() ? 0 : gap + theme::sectionsWidth + gap - theme::gutter;
    m_sectionCard->setVisible(!m_sections.isEmpty());
    m_sectionCard->setPosition(QPointF(s + gap, pageTop));
    m_page->setPosition(QPointF(s + beside, pageTop));
    m_page->setSize(QSizeF(w - s - beside, pageHeight));
    m_footer->setPosition(QPointF(s + theme::gutter, pageTop + pageHeight + 10));
    m_footer->setSize(QSizeF(w - s - 2 * theme::gutter, 76));
    m_titleButtons->setPosition(QPointF(w - 3 * 40 - 2 * 4 - 10, 8));   // three 40 px buttons, 4 apart
    // the selected game's title: as wide as the room left of the game cards
    const qreal room = std::max<qreal>(120, (w - s) - theme::gutter - 3 * 172 - 2 * 12 - theme::gutter - 24);
    m_heroVersions->setWidth(room);
    m_heroSub->setWidth(room);
    m_heroTitle->setWidth(room);
    const bool maximized = visibility() == QWindow::Maximized || visibility() == QWindow::FullScreen;
    for (QQuickItem *g : m_grips) g->setVisible(!maximized);
    if (m_maxIcon) m_maxIcon->update();
    placeArt();
    updateFooter();
}

// The header's picture lies exactly where the frosted background has it (FrostedImage: the whole window covered,
// centred across, the top kept), so the sharp top part and the blurred rest are one picture at one size, as the
// cover art itself is; only the window's size picks how much of it shows.
void LauncherWindow::placeArt()
{
    const QImage &picture = m_art->image();
    const qreal w = contentItem()->width(), h = contentItem()->height();
    if (picture.isNull() || w <= 0 || h <= 0)
        return;
    const qreal scale = std::max(w / picture.width(), h / picture.height());
    const qreal shown = picture.width() * scale;
    m_art->setWidth(shown);
    m_art->setPosition(QPointF((w - shown) / 2 - m_hero->x(), -m_hero->y()));
}

void LauncherWindow::chrome()
{
    const QVariantMap c = m_backend->chrome();
    const QString title = c.value("title").toString();
    setTitle(title.isEmpty() ? QStringLiteral("UCMR") : title);
    m_heroVersions->setText(c.value("versions").toString());
    const QUrl hero = QUrl(m_backend->fileUrl(c.value("hero").toString()));
    m_background->setSource(hero);
    m_art->setSource(hero);
    placeArt();
    // the game cards (with their blur) and the side bar are made again only when they changed, not for every new
    // model (a status line somewhere changes several times a second)
    if (const QVariantList games = c.value("games").toList(); games != m_games || m_cards->childItems().isEmpty()) {
        m_games = games;
        buildCards(games);
    }
    if (const QVariantList tabs = c.value("tabs").toList(); tabs != m_tabs) {
        m_tabs = tabs;
        buildTabs(tabs);
    }
    for (const QVariant &g : c.value("games").toList()) {   // the selected game, big on the picture
        const QVariantMap game = g.toMap();
        if (!truthy(game.value("selected")))
            continue;
        m_heroSub->setText(game.value("subtitle").toString().split(QStringLiteral("•")).value(0).trimmed());
        m_heroTitle->setText(game.value("title").toString());
    }
    m_setupNote->setText(truthy(c.value("setup_required"))
                             ? QStringLiteral("Finish the setup step by step: the other tabs open when it is done.")
                             : QString());
    updateFooter();
    const bool capturing = truthy(c.value("capturing"));
    if (capturing != m_capture->isVisible()) {
        m_capture->setVisible(capturing);
        if (capturing)
            m_capture->forceActiveFocus();
        else
            m_capture->setFocus(false);
    }
    m_padEscape->setEnabled(truthy(c.value("padCapturing")));
}

// one card per game, on frosted glass over the cover art: click selects it, double-click plays it
void LauncherWindow::buildCards(const QVariantList &games)
{
    for (QQuickItem *child : m_cards->childItems()) {
        child->setParentItem(nullptr);
        child->deleteLater();
    }
    for (const QVariant &g : games) {
        const QVariantMap game = g.toMap();
        const QString key = game.value("key").toString();
        const bool selected = truthy(game.value("selected"));
        auto *card = item(m_cards);
        card->setSize(QSizeF(172, 92));
        auto *glass = item(card);   // the glass: what lies behind it blurred, inside rounded corners, under a dark tint
        fill(glass, card);
        auto *blur = new GlassBlur(glass);
        fill(blur, glass, -48);
        blur->setBackdrop(m_art);
        blur->setBlurMax(48);
        blur->setBlur(1.0);
        blur->setRadius(18);
        auto *tint = rect(glass);
        fill(tint, glass);
        tint->setRadius(18);
        auto *outline = rect(card, theme::transparent);   // yellow when selected
        fill(outline, card);
        outline->setRadius(18);
        if (selected)
            outline->border()->setWidth(2);
        auto *col = column(card, 5);
        left(col, card, QQuickAnchors::LeftAnchor, 16);
        right(col, card, QQuickAnchors::RightAnchor, 14);
        vcenter(col, card);
        // "Uncharted 1" (the subtitle's first part), then the title
        auto *sub = text(col, game.value("subtitle").toString().split(QStringLiteral("•")).value(0).trimmed(),
                         selected ? theme::gold : QColor("#d6d1c6"), 16, sansSemi);
        sub->setElideMode(QQuickText::ElideRight);
        auto *name = text(col, game.value("title").toString(), theme::text, 15, theme::serif, true);
        name->setWrapMode(QQuickText::Wrap);
        auto width = [col, sub, name] {
            sub->setWidth(col->width());
            name->setWidth(col->width());
        };
        width();
        connect(col, &QQuickItem::widthChanged, col, width);
        auto *m = mouseArea(card, true, Qt::PointingHandCursor);
        auto look = [tint, outline, m, selected](bool animated) {
            const bool hover = m->hovered();
            tint->setColor(QColor(selected ? "#b81a160f" : (hover ? "#a01d1d22" : "#8c121216")));
            animate(outline->border(), "color", selected ? theme::gold : QColor(hover ? "#60ffffff" : "#30ffffff"), 140,
                    QEasingCurve::Linear, animated);
        };
        look(false);
        connect(m, &QQuickMouseArea::hoveredChanged, card, [look] { look(true); });
        connect(m, &QQuickMouseArea::pressedChanged, card, [card, m] { animate(card, "scale", m->isPressed() ? 0.98 : 1.0, 90); });
        connect(m, &QQuickMouseArea::clicked, card, [this, key] { m_backend->selectGame(key); });
        connect(m, &QQuickMouseArea::doubleClicked, card, [this, key] { m_backend->playGame(key); });
        navTarget(card, "game:" + key, [this, key] { m_backend->selectGame(key); });
        focusRing(card, 3, 18);
    }
}


// The side bar: the Collection's name at the top (it also moves the window), the tabs one under the other, LAUNCHER at
// the bottom. On frosted glass like the rest of the window, a thin line on its right edge.
void LauncherWindow::buildSidebar()
{
    m_sidebar = rect(m_layout, QColor("#b80a0a0c"));
    m_sidebar->setProperty("navZone", 2);
    auto *edge = rect(m_sidebar, QColor("#24ffffff"));
    edge->setWidth(1);
    right(edge, m_sidebar, QQuickAnchors::RightAnchor, 0);
    connect(m_sidebar, &QQuickItem::heightChanged, edge, [this, edge] { edge->setHeight(m_sidebar->height()); });

    auto *logo = item(m_sidebar);
    m_logo = logo;
    logo->setPosition(QPointF(0, 0));
    logo->setSize(QSizeF(theme::sidebarWidth, 104));
    auto *drag = new WindowDragArea(logo);
    fill(drag, logo);
    auto *names = column(logo, 3);
    m_logoNames = names;
    names->setPosition(QPointF(64, 30));   // right of the menu button
    auto *name = text(names, QStringLiteral("UCMR"), theme::gold, 34, theme::serif, true);
    QFont spaced = name->font();
    spaced.setLetterSpacing(QFont::AbsoluteSpacing, 3);
    name->setFont(spaced);
    auto *underline = rect(names, QColor("#b98d45"));
    underline->setSize(QSizeF(theme::sidebarWidth - 88, 1));
    // the menu button (three lines), left of the name: folds the side bar to its icons and back, for more room
    auto *menu = rect(logo, theme::transparent);
    m_menuButton = menu;
    menu->setSize(QSizeF(32, 32));
    menu->setRadius(8);
    menu->setPosition(QPointF(20, 36));
    auto *lines = new PaintedItem(menu, [](QPainter *p, qreal w, qreal h) {
        p->setRenderHint(QPainter::Antialiasing);
        p->setPen(QPen(theme::muted, 2, Qt::SolidLine, Qt::RoundCap));
        for (int i = -1; i <= 1; ++i) p->drawLine(QPointF(w / 2 - 8, h / 2 + 6 * i), QPointF(w / 2 + 8, h / 2 + 6 * i));
    });
    lines->setSize(QSizeF(32, 32));
    auto *menuMouse = mouseArea(menu, true, Qt::PointingHandCursor);
    connect(menuMouse, &QQuickMouseArea::hoveredChanged, menu, [menu, menuMouse] {
        animate(menu, "color", QColor(menuMouse->hovered() ? "#80000000" : "#00000000"), 120, QEasingCurve::Linear, true);
    });
    connect(menuMouse, &QQuickMouseArea::clicked, menu, [this] { setSidebarFolded(!m_folded); });
    navTarget(menu, "sidebar:menu", [this] { setSidebarFolded(!m_folded); });
    focusRing(menu, 2, 10);

    m_navColumn = column(m_sidebar, 4);
    m_navColumn->setPosition(QPointF(12, 118));
    m_navColumn->setWidth(theme::sidebarWidth - 24);
    m_navBottom = column(m_sidebar, 4);
    m_navBottom->setWidth(theme::sidebarWidth - 24);
    left(m_navBottom, m_sidebar, QQuickAnchors::LeftAnchor, 12);
    auto bottom = [this] { m_navBottom->setY(m_sidebar->height() - m_navBottom->implicitHeight() - 16); };
    connect(m_sidebar, &QQuickItem::heightChanged, m_navBottom, bottom);
    connect(m_navBottom, &QQuickItem::implicitHeightChanged, m_navBottom, bottom);
    m_setupNote = text(m_sidebar, QString(), theme::gold, theme::fontSmall);   // under the tabs while setting up
    m_setupNote->setWrapMode(QQuickText::WordWrap);
    m_setupNote->setWidth(theme::sidebarWidth - 48);
    m_setupNote->setX(24);
    connect(m_navColumn, &QQuickItem::implicitHeightChanged, m_setupNote,
            [this] { m_setupNote->setY(m_navColumn->y() + m_navColumn->implicitHeight() + 18); });
    QSettings saved;
    m_folded = saved.value(QStringLiteral("window/sidebar_folded"), false).toBool();
    foldSidebar();   // the rest of the window is placed by layout() later
}

// folded: 72 px with the tabs' icons only (the menu button stays, the name and the setup note hide); unfolded: the
// full side bar. Saved with the window's place.
qreal LauncherWindow::sidebarWidth() const { return m_folded ? 72 : theme::sidebarWidth; }

void LauncherWindow::foldSidebar()
{
    const qreal s = sidebarWidth();
    m_logo->setWidth(s);
    m_logoNames->setVisible(!m_folded);
    m_navColumn->setWidth(s - 24);
    m_navBottom->setWidth(s - 24);
    m_setupNote->setVisible(!m_folded);
}

void LauncherWindow::setSidebarFolded(bool folded)
{
    m_folded = folded;
    foldSidebar();
    QSettings saved;
    saved.setValue(QStringLiteral("window/sidebar_folded"), folded);
    if (!m_tabs.isEmpty()) buildTabs(m_tabs);
    layout();
}

// A tab's icon in a 20 x 20 box, drawn in c (the name's colour): line drawings, the same on every system.
static void paintTabIcon(QPainter *p, const QString &name, const QColor &c)
{
    constexpr qreal kPi = 3.14159265358979323846;
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(QPen(c, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p->setBrush(Qt::NoBrush);
    auto dot = [p, c](qreal x, qreal y, qreal r) {
        p->save();
        p->setPen(Qt::NoPen);
        p->setBrush(c);
        p->drawEllipse(QPointF(x, y), r, r);
        p->restore();
    };
    if (name == "overview") {   // a house
        p->drawPolyline(QPolygonF({{2.5, 9.5}, {10, 3}, {17.5, 9.5}}));
        p->drawPolyline(QPolygonF({{4.5, 8}, {4.5, 17}, {15.5, 17}, {15.5, 8}}));
        p->drawLine(QPointF(10, 17), QPointF(10, 12.5));
    } else if (name == "setup") {   // a tick in a circle: the steps
        p->drawEllipse(QPointF(10, 10), 7.5, 7.5);
        p->drawPolyline(QPolygonF({{6.5, 10.2}, {9, 12.7}, {13.8, 7.6}}));
    } else if (name == "graphics") {   // a screen on its stand
        p->drawRoundedRect(QRectF(2, 3, 16, 11), 1.8, 1.8);
        p->drawLine(QPointF(10, 14), QPointF(10, 17));
        p->drawLine(QPointF(6.5, 17), QPointF(13.5, 17));
    } else if (name == "audio") {   // a speaker with two waves
        p->drawPolygon(QPolygonF({{2.5, 7.5}, {5.5, 7.5}, {9.5, 4}, {9.5, 16}, {5.5, 12.5}, {2.5, 12.5}}));
        p->drawArc(QRectF(8.5, 6.5, 6, 7), -50 * 16, 100 * 16);
        p->drawArc(QRectF(8, 3.5, 10, 13), -55 * 16, 110 * 16);
    } else if (name == "controls") {   // a game pad
        p->drawRoundedRect(QRectF(1.5, 5.5, 17, 10), 5, 5);
        p->drawLine(QPointF(4.5, 10.5), QPointF(8.5, 10.5));
        p->drawLine(QPointF(6.5, 8.5), QPointF(6.5, 12.5));
        dot(13, 9.3, 1.1);
        dot(15, 11.7, 1.1);
    } else if (name == "game") {   // three sliders: the game's settings
        for (const auto &[y, x] : {std::pair{4.5, 13.0}, {10.0, 7.0}, {15.5, 11.5}}) {
            p->drawLine(QPointF(2.5, y), QPointF(17.5, y));
            p->save();
            p->setBrush(QColor("#1c1c20"));
            p->drawEllipse(QPointF(x, y), 2.2, 2.2);
            p->restore();
        }
    } else if (name == "cheats") {   // a star
        QPolygonF star;
        for (int i = 0; i < 10; ++i) {
            const qreal a = -kPi / 2 + i * kPi / 5, r = i % 2 ? 3.4 : 8;
            star << QPointF(10 + r * std::cos(a), 10.6 + r * std::sin(a));
        }
        p->drawPolygon(star);
    } else if (name == "experimental") {   // a flask
        p->drawLine(QPointF(6.5, 2.5), QPointF(13.5, 2.5));
        p->drawPolyline(QPolygonF({{8, 2.5}, {8, 8}, {3, 16.5}, {3.5, 17.5}, {16.5, 17.5}, {17, 16.5}, {12, 8}, {12, 2.5}}));
        p->drawLine(QPointF(5.5, 12.5), QPointF(14.5, 12.5));
    } else if (name == "tools") {   // an open-end wrench: the handle, the ring, its jaw open away from the handle
        p->drawLine(QPointF(3.5, 16.5), QPointF(10.25, 9.75));
        p->drawArc(QRectF(9, 2.5, 8.5, 8.5), 67 * 16, 316 * 16);
        p->drawPolyline(QPolygonF({{14.91, 2.84}, {12.69, 5.05}, {14.95, 7.31}, {17.16, 5.09}}));
    } else if (name == "trophies") {   // a cup: its bowl, two handles, the stem and the base
        p->drawPolygon(QPolygonF({{5, 3}, {15, 3}, {14.6, 6.8}, {12.8, 9.6}, {10, 10.8}, {7.2, 9.6}, {5.4, 6.8}}));
        p->drawArc(QRectF(1.8, 3.6, 5, 5), 90 * 16, 180 * 16);
        p->drawArc(QRectF(13.2, 3.6, 5, 5), -90 * 16, 180 * 16);
        p->drawLine(QPointF(10, 10.8), QPointF(10, 14.5));
        p->drawRoundedRect(QRectF(6.5, 14.5, 7, 3), 1, 1);
    } else if (name == "u3mp" || name == "multiplayer") {   // two players
        p->drawEllipse(QPointF(7.5, 6.5), 2.8, 2.8);
        p->drawArc(QRectF(2, 11, 11, 10), 0, 180 * 16);
        p->drawEllipse(QPointF(14, 7.5), 2.3, 2.3);
        p->drawArc(QRectF(11.5, 11.5, 7.5, 8), 20 * 16, 140 * 16);
    } else if (name == "import") {   // an arrow into a tray
        p->drawLine(QPointF(10, 2.5), QPointF(10, 12));
        p->drawPolyline(QPolygonF({{6.2, 8.4}, {10, 12.2}, {13.8, 8.4}}));
        p->drawPolyline(QPolygonF({{2.5, 12.5}, {2.5, 17}, {17.5, 17}, {17.5, 12.5}}));
    } else if (name == "account") {   // one player
        p->drawEllipse(QPointF(10, 6.5), 3.4, 3.4);
        p->drawArc(QRectF(3.5, 11.8, 13, 12), 10 * 16, 160 * 16);
    } else if (name == "crossplay") {   // two arrows, one each way
        p->drawLine(QPointF(3, 6.5), QPointF(16.5, 6.5));
        p->drawPolyline(QPolygonF({{13.2, 3.2}, {16.5, 6.5}, {13.2, 9.8}}));
        p->drawLine(QPointF(3.5, 13.5), QPointF(17, 13.5));
        p->drawPolyline(QPolygonF({{6.8, 10.2}, {3.5, 13.5}, {6.8, 16.8}}));
    } else if (name == "storage") {   // a stack of disks
        p->drawEllipse(QRectF(3, 2.5, 14, 5));
        p->drawLine(QPointF(3, 5), QPointF(3, 15));
        p->drawLine(QPointF(17, 5), QPointF(17, 15));
        p->drawArc(QRectF(3, 7.5, 14, 5), 180 * 16, 180 * 16);
        p->drawArc(QRectF(3, 12.5, 14, 5), 180 * 16, 180 * 16);
    } else if (name == "discord") {   // a speech bubble
        p->drawPolygon(QPolygonF({{3.5, 3.5}, {16.5, 3.5}, {17.5, 4.5}, {17.5, 13}, {16.5, 14}, {9, 14}, {5, 17.5},
                                  {5.5, 14}, {3.5, 14}, {2.5, 13}, {2.5, 4.5}}));
        dot(7, 8.8, 1.1);
        dot(10, 8.8, 1.1);
        dot(13, 8.8, 1.1);
    } else if (name == "release_notes") {   // a page with lines
        p->drawPolygon(QPolygonF({{4, 2.5}, {12.5, 2.5}, {16, 6}, {16, 17.5}, {4, 17.5}}));
        for (qreal y : {8.0, 11.0, 14.0}) p->drawLine(QPointF(7, y), QPointF(13, y));
    } else {   // LAUNCHER: a gear
        for (int i = 0; i < 8; ++i) {
            const qreal a = i * kPi / 4;
            p->drawLine(QPointF(10 + 5.6 * std::cos(a), 10 + 5.6 * std::sin(a)),
                        QPointF(10 + 8 * std::cos(a), 10 + 8 * std::sin(a)));
        }
        p->drawEllipse(QPointF(10, 10), 5.6, 5.6);
        p->drawEllipse(QPointF(10, 10), 2.2, 2.2);
    }
}

// One entry of a side bar: its icon on the left (paintTabIcon), alone and centred while the bar is folded, then its
// name. The shown one is gold on a gold-tinted plate with a gold bar at its left edge; a locked one (until the setup is
// done) is dim with a small lock and does nothing. open: what a click or A / Enter does.
static void sidebarEntry(QQuickItem *list, qreal width, const QString &name, const QString &title, const QString &navId,
                         bool selected, bool locked, bool folded, const std::function<void()> &open)
{
    // RELEASE NOTES sits over LAUNCHER at the bottom, in the accent colour: a gold name on a faint gold plate (shown:
    // the same as any shown tab, with the gold bar and a stronger plate). DISCORD sits over it the same way in
    // Discord's blue.
    const bool discord = name == "discord", accent = name == "release_notes" || discord;
    auto *plate = rect(list);
    plate->setSize(QSizeF(width, 42));
    plate->setRadius(10);
    auto *bar = rect(plate, discord ? theme::discord : theme::gold);   // the shown entry's mark
    bar->setSize(QSizeF(3, 20));
    bar->setRadius(1.5);
    bar->setPosition(QPointF(folded ? 4 : 9, 11));   // inset from the plate's edge
    bar->setVisible(selected);
    auto color = std::make_shared<QColor>(theme::muted);
    auto *icon = new PaintedItem(plate, [name, color](QPainter *p, qreal, qreal) { paintTabIcon(p, name, *color); });
    icon->setSize(QSizeF(20, 20));
    icon->setX(folded ? (width - 20) / 2 : 22);
    vcenter(icon, plate);
    auto *label = text(plate, title, theme::muted, theme::fontRowTitle, sansSemi);
    left(label, plate, QQuickAnchors::LeftAnchor, 52);
    vcenter(label, plate);
    label->setVisible(!folded);
    if (locked && !folded) {   // a small padlock at the right end
        auto *lock = new PaintedItem(plate, [](QPainter *p, qreal w, qreal h) {
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(QPen(theme::dim, 1.4));
            p->setBrush(Qt::NoBrush);
            p->drawArc(QRectF(w / 2 - 3.5, 1, 7, 8), 0, 180 * 16);
            p->drawLine(QPointF(w / 2 - 3.5, 5), QPointF(w / 2 - 3.5, 7));
            p->drawLine(QPointF(w / 2 + 3.5, 5), QPointF(w / 2 + 3.5, 7));
            p->setBrush(theme::dim);
            p->setPen(Qt::NoPen);
            p->drawRoundedRect(QRectF(w / 2 - 5, 7, 10, h - 8), 1.5, 1.5);
        });
        lock->setSize(QSizeF(12, 15));
        right(lock, plate, QQuickAnchors::RightAnchor, 14);
        vcenter(lock, plate);
    }
    auto *m = mouseArea(plate, true, locked ? Qt::ArrowCursor : Qt::PointingHandCursor);
    auto look = [plate, label, icon, color, m, selected, locked, accent, discord](bool animated) {
        const bool hover = m->hovered() && !locked;
        // hover: a dark plate (the owner preferred it to grey), fading from and to clear black so no grey shows
        if (discord) {   // a blue name on a faint blue plate
            animate(plate, "color", QColor(selected ? "#405865f2" : hover ? "#335865f2" : "#245865f2"), 120,
                    QEasingCurve::Linear, animated);
            label->setColor(hover && !selected ? theme::discordHi : theme::discordText);
            *color = label->color();
            icon->update();
            return;
        }
        const QColor rest = accent ? QColor(hover ? "#1fe8b23e" : "#12e8b23e") : QColor(hover ? "#80000000" : "#00000000");
        animate(plate, "color", selected ? QColor("#26e8b23e") : rest, 120, QEasingCurve::Linear, animated);
        label->setColor(locked ? theme::dim
                        : selected || accent ? (hover && !selected ? theme::goldHi : theme::gold)
                                             : (hover ? theme::text : theme::muted));
        *color = label->color();
        icon->update();
    };
    look(false);
    QObject::connect(m, &QQuickMouseArea::hoveredChanged, plate, [look] { look(true); });
    if (!locked) {
        QObject::connect(m, &QQuickMouseArea::clicked, plate, open);
        navTarget(plate, navId, open);
        focusRing(plate, 2, 12);
    }
}

static void clearEntries(QQuickItem *list)
{
    for (QQuickItem *child : list->childItems()) {
        child->setParentItem(nullptr);
        child->deleteLater();
    }
}

void LauncherWindow::buildTabs(const QVariantList &tabs)
{
    clearEntries(m_navColumn);
    clearEntries(m_navBottom);
    for (const QVariant &v : tabs) {
        const QVariantMap tab = v.toMap();
        const QString name = tab.value("name").toString();
        const QVariant shown = tab.value("visible");
        if (shown.isValid() && !shown.isNull() && !truthy(shown))
            continue;
        const bool atBottom = name == "launcher" || name == "release_notes" || name == "discord";
        sidebarEntry(atBottom ? m_navBottom : m_navColumn, sidebarWidth() - 24, name, titleCase(tab.value("label").toString()),
                     "tab:" + name, truthy(tab.value("selected")), truthy(tab.value("locked")), m_folded,
                     [this, name] { m_backend->showTab(name); });
    }
}

// The shown tab's page. A page with sections of its own (Multiplayer: Import, Account, ...) starts with their list
// ("sections", pages.cpp mp_layout): it becomes a second side bar left of the page, which holds the open one. Each
// section keeps its own scroll position.
void LauncherWindow::showPage()
{
    QVariantList page = m_backend->page();
    QVariantMap sections;
    if (!page.isEmpty() && page.first().toMap().value("t").toString() == "sections")
        sections = page.takeFirst().toMap();
    if (sections != m_sections) {
        m_sections = sections;
        clearEntries(m_sectionList);
        for (const QVariant &v : sections.value("items").toList()) {
            const QVariantMap s = v.toMap();
            const QString id = s.value("id").toString();
            sidebarEntry(m_sectionList, theme::sectionsWidth - 16, s.value("icon").toString(), s.value("title").toString(), id,
                         truthy(s.value("selected")), false, false, [this, id] { m_backend->act(id, "button"); });
        }
        layout();
    }
    m_page->setPage(page, m_backend->tab() + ":" + sections.value("open").toString());
}

// Minimize, maximize (restore when maximized) and close, top right: rounded squares like the cards; close turns red.
void LauncherWindow::buildTitleButtons()
{
    m_titleButtons = row(m_layout, 4);
    m_titleButtons->setZ(900);
    enum Kind { Minimize, Maximize, Close };
    for (Kind kind : {Minimize, Maximize, Close}) {
        auto *b = rect(m_titleButtons, QColor("#8c0c0c0e"));   // a dark plate: visible on any picture
        b->setSize(QSizeF(40, 30));
        b->setRadius(8);
        auto *m = mouseArea(b, true, Qt::PointingHandCursor);
        auto *icon = new PaintedItem(b, [this, kind, m](QPainter *p, qreal w, qreal h) {
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(QPen(m->hovered() && kind == Close ? QColor(Qt::white) : theme::text, 1.4));
            p->setBrush(Qt::NoBrush);
            const qreal cx = w / 2, cy = h / 2;
            if (kind == Minimize) p->drawLine(QPointF(cx - 5, cy), QPointF(cx + 5, cy));
            else if (kind == Close) {
                p->drawLine(QPointF(cx - 5, cy - 5), QPointF(cx + 5, cy + 5));
                p->drawLine(QPointF(cx + 5, cy - 5), QPointF(cx - 5, cy + 5));
            } else if (visibility() == QWindow::Maximized) {   // restore: two squares
                p->drawRoundedRect(QRectF(cx - 5, cy - 3, 8, 8), 1.5, 1.5);
                p->drawPolyline(QPolygonF({QPointF(cx - 2, cy - 5), QPointF(cx + 5, cy - 5), QPointF(cx + 5, cy + 2)}));
            } else
                p->drawRoundedRect(QRectF(cx - 5, cy - 5, 10, 10), 1.5, 1.5);
        });
        fill(icon, b);
        if (kind == Maximize) m_maxIcon = icon;
        connect(m, &QQuickMouseArea::hoveredChanged, b, [b, m, icon, kind] {
            animate(b, "color", m->hovered() ? (kind == Close ? QColor("#c42b1c") : QColor("#d02a2a30")) : QColor("#8c0c0c0e"), 100);
            icon->update();
        });
        connect(m, &QQuickMouseArea::clicked, b, [this, kind] {
            if (kind == Minimize) showMinimized();
            else if (kind == Maximize) visibility() == QWindow::Maximized ? showNormal() : showMaximized();
            else close();
        });
    }
    connect(this, &QWindow::visibilityChanged, this, [this] { layout(); });
}

// the window's edges and corners resize it (6 px strips over everything; hidden while maximized)
void LauncherWindow::buildGrips()
{
    const qreal t = 6;
    for (Qt::Edges edges : {Qt::Edges(Qt::LeftEdge), Qt::Edges(Qt::RightEdge), Qt::Edges(Qt::TopEdge), Qt::Edges(Qt::BottomEdge),
                            Qt::TopEdge | Qt::LeftEdge, Qt::TopEdge | Qt::RightEdge, Qt::BottomEdge | Qt::LeftEdge,
                            Qt::BottomEdge | Qt::RightEdge}) {
        auto *g = new ResizeGrip(contentItem(), edges);
        auto place = [this, g, edges, t] {
            const qreal w = contentItem()->width(), h = contentItem()->height();
            const bool l = edges & Qt::LeftEdge, r = edges & Qt::RightEdge, tp = edges & Qt::TopEdge, b = edges & Qt::BottomEdge;
            const qreal x = r ? w - t : 0, y = b ? h - t : 0;
            const qreal gw = (l || r) ? (tp || b ? 2 * t : t) : w, gh = (tp || b) ? (l || r ? 2 * t : t) : h;
            g->setPosition(QPointF(r && (tp || b) ? w - 2 * t : x, b && (l || r) ? h - 2 * t : y));
            g->setSize(QSizeF(gw, gh));
        };
        place();
        connect(contentItem(), &QQuickItem::widthChanged, g, place);
        connect(contentItem(), &QQuickItem::heightChanged, g, place);
        m_grips.append(g);
    }
}

// The bottom bar: status, UPDATE (a newer release) and PLAY / STOP. A floating rounded bar, centred under the page.
void LauncherWindow::buildFooter()
{
    m_footer = rect(m_layout, theme::panel);
    m_footer->setProperty("navZone", 4);
    border(m_footer, theme::cardLine);
    // an update in progress (multiplayer files or the launcher): one line and a fixed-size bar, in the middle
    m_banner = column(m_footer, 7);
    centerIn(m_banner, m_footer);
    m_bannerTitle = text(m_banner, QString(), theme::gold, theme::fontSmall, sansSemi);
    QFont spaced = m_bannerTitle->font();
    spaced.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
    m_bannerTitle->setFont(spaced);
    hcenter(m_bannerTitle, m_banner);
    m_bannerBar = new ProgressLine(m_banner, 0, QColor("#38ffffff"), theme::gold);
    m_bannerBar->setWidth(260);

    // the status lines, then UPDATE and PLAY: placed by updateFooter, as the bar's row laid them out
    m_statusText = text(m_footer, QString(), theme::text, theme::fontRowTitle, sansSemi);
    m_statusText->setElideMode(QQuickText::ElideRight);
    m_statusDetail = text(m_footer, QString(), theme::muted, theme::fontSmall);
    m_statusDetail->setElideMode(QQuickText::ElideRight);

    m_play = rect(m_footer);
    m_play->setSize(QSizeF(220, 56));
    m_play->setRadius(28);
    m_playLabel = text(m_play, QStringLiteral("PLAY"), theme::ink, 22, theme::serif, true);
    centerIn(m_playLabel, m_play);
    m_playMouse = mouseArea(m_play, true, Qt::PointingHandCursor);
    connect(m_playMouse, &QQuickMouseArea::hoveredChanged, m_play, [this] { updateFooter(); });
    connect(m_playMouse, &QQuickMouseArea::clicked, m_play, [this] { m_backend->play(); });
    navTarget(m_play, QStringLiteral("play"), [this] { m_backend->play(); });
    focusRing(m_play);
    for (QQuickText *t : {m_statusText, m_statusDetail})
        connect(t, &QQuickItem::implicitHeightChanged, m_footer, [this] { updateFooter(); });
    m_play->setColor(theme::gold);
}

void LauncherWindow::updateFooter()
{
    if (!m_play)
        return;
    const QVariantMap c = m_backend->chrome();
    const qreal w = m_footer->width(), h = m_footer->height();
    m_footer->setRadius(h / 2);
    // the update line
    const QVariantMap banner = c.value("banner").toMap();
    const bool hasBanner = truthy(c.value("banner"));
    m_banner->setVisible(hasBanner);
    m_bannerTitle->setText(hasBanner ? banner.value("title").toString() : QString());
    m_bannerBar->setValue(hasBanner ? banner.value("progress").toDouble() : 0);
    // UPDATE
    const QString update = c.value("update").toString();
    if (update != m_updateText || (!update.isEmpty() && !m_update)) {
        m_updateText = update;
        if (m_update) {
            m_update->setParentItem(nullptr);
            m_update->deleteLater();
        }
        m_update = nullptr;
        if (!update.isEmpty()) {
            m_update = pillButton(m_footer, update, "outline", true, "update", [this] { m_backend->installUpdate(); });
            m_update->stackBefore(m_play);
        }
    }
    // PLAY / STOP
    const QString label = c.value("play").toString().isEmpty() ? QStringLiteral("PLAY") : c.value("play").toString();
    // until the setup is done there is nothing to play yet: PLAY is off
    const bool running = label == "STOP", blocked = label == "UPDATING..." || (!running && truthy(c.value("setup_required")));
    m_playLabel->setText(label);
    m_playLabel->setColor(blocked ? theme::muted : (running ? theme::text : theme::ink));
    m_playMouse->setEnabled(!blocked);
    m_playMouse->setCursorShape(blocked ? Qt::ArrowCursor : Qt::PointingHandCursor);
    setNavEnabled(m_play, !blocked);
    border(m_play, blocked ? theme::line : theme::transparent);
    animate(m_play, "color", blocked ? theme::field : (running ? theme::red : (m_playMouse->hovered() ? theme::goldHi : theme::gold)), 120);

    // the row (32 in from the left, 12 from the right, 14 apart): status, room, UPDATE, PLAY; each centred in the height
    const qreal rowRight = w - 12;
    m_play->setPosition(QPointF(jsRoundInt(rowRight - 220), jsRoundInt((h - 56) / 2)));
    qreal end = m_play->x() - 14;
    if (m_update) {
        m_update->setPosition(QPointF(jsRoundInt(end - m_update->implicitWidth()), jsRoundInt((h - m_update->implicitHeight()) / 2)));
        end = m_update->x() - 14;
    }
    qreal statusWidth = std::max<qreal>(0, end - 14 - 32);
    if (hasBanner)
        statusWidth = std::min(statusWidth, (w - 44) / 2 - 190);
    const qreal h1 = m_statusText->implicitHeight(), h2 = m_statusDetail->implicitHeight();
    const qreal top = jsRoundInt((h - (h1 + 2 + h2)) / 2);
    m_statusText->setPosition(QPointF(32, top));
    m_statusText->setWidth(statusWidth);
    m_statusDetail->setPosition(QPointF(32, top + jsRoundInt(h1 + 2)));
    m_statusDetail->setWidth(statusWidth);
    const QVariantMap status = c.value("status").toMap();
    m_statusText->setText(truthy(c.value("status")) ? status.value("text").toString() : QString());
    m_statusDetail->setText(truthy(c.value("status")) ? status.value("detail").toString() : QString());
}

void LauncherWindow::restoreGeometry(bool show)
{
    QSettings saved;
    saved.beginGroup(QStringLiteral("window"));
    const int sw = saved.value("width", 0).toInt(), sh = saved.value("height", 0).toInt();
    const int sx = saved.value("x", -1).toInt(), sy = saved.value("y", -1).toInt();
    const bool maximized = saved.value("maximized", false).toBool();
    if (sw >= minimumWidth() && sh >= minimumHeight())
        resize(sw, sh);
    else   // no usable saved size: the default one, never under the minimum (the window must fit the screen)
        resize(std::max(width(), minimumWidth()), std::max(height(), minimumHeight()));
    // back on the monitor it was on, whichever that is (it used to come back only on the primary one): the screen that
    // holds the top of its title bar; none when that monitor is gone, then the window opens on the primary one
    for (QScreen *s : saved.contains("x") && saved.contains("y") ? QGuiApplication::screens() : QList<QScreen *>()) {
        if (s->availableGeometry().contains(QPoint(sx + 100, sy + 10))) {
            setScreen(s);
            setPosition(sx, sy);
            break;
        }
    }
    // shown first, then maximized as the title button does: a window without a system frame that is shown already
    // maximized never leaves that state on Windows (restoring it did nothing)
    if (show) {
        setVisible(true);
        // the window's screen and scale are known once it is shown: its normal size at least the minimum, at most the
        // screen's free area, and all of it on that screen (an edge off the screen cannot be dragged)
        if (QScreen *s = screen()) {
            const QRect a = s->availableGeometry();
            setMinimumSize(QSize(std::min(1180, a.width()), std::min(640, a.height())));   // the screen it is on
            const int w = std::clamp(width(), minimumWidth(), std::max(minimumWidth(), a.width()));
            const int h = std::clamp(height(), minimumHeight(), std::max(minimumHeight(), a.height()));
            const int x = std::clamp(this->x(), a.left(), std::max(a.left(), a.right() + 1 - w));
            const int y = std::clamp(this->y(), a.top(), std::max(a.top(), a.bottom() + 1 - h));
            if (QRect(x, y, w, h) != geometry()) setGeometry(x, y, w, h);
        }
        if (maximized)
            showMaximized();
    } else if (maximized) {
        setWindowStates(Qt::WindowMaximized);
    }
}

void LauncherWindow::saveGeometry()
{
    QSettings saved;
    saved.beginGroup(QStringLiteral("window"));
    const bool maximized = visibility() == QWindow::Maximized;
    saved.setValue("maximized", maximized);
    if (!maximized) {
        saved.setValue("x", x());
        saved.setValue("y", y());
        saved.setValue("width", width());
        saved.setValue("height", height());
    } else if (QScreen *s = screen()) {
        // maximized: the normal place saved before stays, unless it is on another monitor; then a place on this one,
        // so the window opens maximized on this monitor again
        const QPoint at(saved.value("x", -1).toInt() + 100, saved.value("y", -1).toInt() + 10);
        if (!saved.contains("x") || !saved.contains("y") || !s->availableGeometry().contains(at)) {
            saved.setValue("x", s->availableGeometry().x() + 40);
            saved.setValue("y", s->availableGeometry().y() + 40);
        }
    }
    saved.sync();
}

// Windows: the sizing frame of systemFrame takes no room, and the window's edges (6 px, not while maximized) resize it
bool LauncherWindow::nativeEvent(const QByteArray &type, void *message, qintptr *result)
{
#ifdef _WIN32
    const MSG *msg = static_cast<const MSG *>(message);
    if (msg->message == WM_NCCALCSIZE && msg->wParam) {
        if (IsZoomed(msg->hwnd)) {   // maximized: exactly the work area (the frame would hang over the screen's edges)
            auto *calc = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
            MONITORINFO info{};
            info.cbSize = sizeof info;
            if (GetMonitorInfoW(MonitorFromWindow(msg->hwnd, MONITOR_DEFAULTTONEAREST), &info)) calc->rgrc[0] = info.rcWork;
        }
        *result = 0;
        return true;
    }
    if (msg->message == WM_NCHITTEST && !IsZoomed(msg->hwnd) && visibility() != QWindow::FullScreen) {
        RECT r;
        GetWindowRect(msg->hwnd, &r);
        const int x = short(LOWORD(msg->lParam)), y = short(HIWORD(msg->lParam));
        const int edge = std::max(4, int(std::lround(6 * devicePixelRatio())));
        const bool l = x < r.left + edge, rt = x >= r.right - edge, t = y < r.top + edge, b = y >= r.bottom - edge;
        const LRESULT hit = t && l ? HTTOPLEFT : t && rt ? HTTOPRIGHT : b && l ? HTBOTTOMLEFT : b && rt ? HTBOTTOMRIGHT
                            : l ? HTLEFT : rt ? HTRIGHT : t ? HTTOP : b ? HTBOTTOM : HTNOWHERE;
        if (hit != HTNOWHERE) {
            *result = hit;
            return true;
        }
    }
#endif
    return QQuickWindow::nativeEvent(type, message, result);
}

bool LauncherWindow::event(QEvent *event)
{
    if (event->type() == QEvent::Expose && isExposed() && !m_systemCorners) {
        m_systemCorners = systemRoundsCorners(this);   // once the native window is on screen
        systemFrame(this);
    }
    if (event->type() == QEvent::Close) {
        saveGeometry();
        if (!m_closing && m_backend->ready()) {   // the launcher closes first, then the window
            event->ignore();
            m_closing = true;
            m_backend->close();
            return true;
        }
    } else if (event->type() == QEvent::MouseButtonPress) {
        closePopupOutside(static_cast<QMouseEvent *>(event)->scenePosition());
    }
    return QQuickWindow::event(event);
}

} // namespace ui
