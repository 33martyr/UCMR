#include "window.h"

#include "backend.h"
#include "controls.h"
#include "effects.h"
#include "page.h"
#include "theme.h"

#include <QGuiApplication>
#include <QImageReader>
#include <QKeyEvent>
#include <QLinearGradient>
#include <QPainter>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace ui {

namespace {

using theme::sansSemi;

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

// PreserveAspectFit with only the width given: scaled down to the width, never up
void ArtItem::updatePainted()
{
    qreal pw = 0, ph = 0;
    if (!m_image.isNull()) {
        const qreal iw = m_image.width(), ih = m_image.height(), scale = width() / iw;
        if (scale <= 1.0) {
            pw = width();
            ph = scale * ih;
        } else {
            pw = iw;
            ph = ih;
        }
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

void MessageDialog::reply(const QVariant &value)
{
    if (m_popup) {   // closes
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
    m_backend->answer(m_now.id, value);
    if (!m_queue.isEmpty()) {
        const Question q = m_queue.takeFirst();
        ask(q.id, q.kind, q.title, q.message, q.detail);
    }
}

void MessageDialog::open()
{
    const QString kind = m_now.kind;
    const bool question = kind != "info" && kind != "warning" && kind != "error";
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
    auto *markText = text(mark, kind == "error" ? "!" : (question ? "?" : "i"), theme::ink, 17, theme::serif, true);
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
    message->setLineHeight(1.15);
    auto *bar = new ScrollBar(view, view, 10, false);
    // the buttons
    QList<QQuickRectangle *> buttons;
    if (question)
        buttons << pillButton(content, kind == "yesno" || kind == "yesnocancel" ? "No" : "Cancel", "secondary", false,
                              "dialog:no", [this] { reply(false); });
    if (kind == "yesnocancel")
        buttons << pillButton(content, "Cancel", "secondary", false, "dialog:cancel", [this] { reply(QVariant()); });
    auto *ok = pillButton(content, question ? (kind == "okcancel" ? "OK" : (kind == "retrycancel" ? "Retry" : "Yes")) : "OK",
                          "primary", false, "dialog:ok", [this] { reply(true); });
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
    setMinimumSize(QSize(980, 640));
    const int available = screen() ? screen()->availableVirtualGeometry().height() : 980;
    resize(theme::windowWidth, std::min(940, available - 40));
    const QColor backgroundTint("#9a0b0b0d");   // over the frosted picture
    QQuickItem *root = contentItem();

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
    connect(m_hero, &QQuickItem::widthChanged, m_art, [this, artHolder] {
        artHolder->setWidth(m_hero->width());
        m_art->setWidth(m_hero->width());
        m_art->setY(-m_hero->width() * 0.0113);   // the same crop as the old Tk window (about 2 % into the picture)
    });
    // what is drawn: the picture, erased along a smooth vertical gradient (solid at the top, fully transparent at the
    // bottom), so it melts into the blurred background behind the window with no edge
    m_picture = new PaintedItem(m_hero, [this](QPainter *p, qreal w, qreal h) {
        if (m_art->image().isNull() || m_art->paintedHeight() <= 0)
            return;
        // as the window's Canvas drew it: scaled to whole pixels (nearest pixel), placed at a whole pixel
        const QImage scaled = m_art->image().scaled(int(w), int(m_art->paintedHeight()));
        p->drawImage(0, int(m_art->y()), scaled);
        p->setCompositionMode(QPainter::CompositionMode_DestinationOut);
        // full transparency before the very bottom, so no single pixel row survives as a thin line
        QLinearGradient fade(0, h * 0.40, 0, h * 0.94);
        fade.setColorAt(0.0, QColor(0, 0, 0, 0));
        fade.setColorAt(0.55, QColor(0, 0, 0, 153));
        fade.setColorAt(1.0, QColor(0, 0, 0, 255));
        p->fillRect(QRectF(-2, -2, w + 4, h + 4), fade);
    });
    fill(m_picture, m_hero);
    connect(m_art, &ArtItem::paintedGeometryChanged, m_picture, [this] { m_picture->update(); });
    connect(m_art, &ArtItem::sourceChanged, m_picture, [this] { m_picture->update(); });
    auto *titles = column(m_hero, 2);
    titles->setPosition(QPointF(theme::gutter + 8, 34));
    text(titles, QStringLiteral("UNCHARTED"), QColor("#3b2914"), 52, theme::serif, true);
    auto *subtitle = text(titles, QStringLiteral("T H E   N A T H A N   D R A K E   C O L L E C T I O N"), QColor("#8a6326"),
                          14, sansSemi);
    subtitle->setX(3);
    auto *underline = rect(titles, QColor("#b98d45"));
    underline->setX(3);
    underline->setSize(QSizeF(330, 2));
    underline->setRadius(1);
    m_cards = row(m_hero, 12);
    right(m_cards, m_hero, QQuickAnchors::RightAnchor, theme::gutter);
    top(m_cards, m_hero, QQuickAnchors::TopAnchor, 42);   // level with the top of the UNCHARTED letters

    // the tabs: pills in a rounded strip; the shown one is yellow, LAUNCHER at the right end
    m_tabStrip = rect(m_layout, theme::panel);
    m_tabStrip->setProperty("navZone", 2);
    border(m_tabStrip, theme::cardLine);
    m_leftTabs = row(m_tabStrip, 4);
    left(m_leftTabs, m_tabStrip, QQuickAnchors::LeftAnchor, 6);
    vcenter(m_leftTabs, m_tabStrip);
    m_rightTabs = row(m_tabStrip, 4);
    right(m_rightTabs, m_tabStrip, QQuickAnchors::RightAnchor, 6);
    vcenter(m_rightTabs, m_tabStrip);

    m_page = new PageView(m_layout, m_background, backgroundTint);
    buildFooter();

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
    connect(backend, &Backend::pageChanged, this, [this] { m_page->setPage(m_backend->page(), m_backend->tab()); });
    connect(backend, &Backend::messageRequested, this,
            [this](int dialog, const QString &kind, const QString &title, const QString &message, const QString &detail) {
                m_dialog->ask(dialog, kind, title, message, detail);
            });
    navigator->setup(m_layout, m_dialog);   // controller and keyboard navigation (navigator.cpp)
    layout();
    chrome();
    m_page->setPage(backend->page(), backend->tab());
}

// The window's column: header art (168), the tabs, the page (the rest), the floating PLAY bar with a gap under it.
void LauncherWindow::layout()
{
    const qreal w = contentItem()->width(), h = contentItem()->height();
    m_hero->setPosition(QPointF(0, 0));
    m_hero->setSize(QSizeF(w, 168));
    m_tabStrip->setPosition(QPointF(theme::gutter, 168));
    m_tabStrip->setSize(QSizeF(w - 2 * theme::gutter, 50));
    m_tabStrip->setRadius(25);
    const qreal pageHeight = std::max<qreal>(0, h - 168 - 50 - 14 - 10 - 76 - 16);
    m_page->setPosition(QPointF(0, 232));
    m_page->setSize(QSizeF(w, pageHeight));
    m_footer->setPosition(QPointF(theme::gutter, 232 + pageHeight + 10));
    m_footer->setSize(QSizeF(w - 2 * theme::gutter, 76));
    updateFooter();
}

void LauncherWindow::chrome()
{
    const QVariantMap c = m_backend->chrome();
    const QString title = c.value("title").toString();
    setTitle(title.isEmpty() ? QStringLiteral("UCMR") : title);
    const QUrl hero = QUrl(m_backend->fileUrl(c.value("hero").toString()));
    m_background->setSource(hero);
    m_art->setSource(hero);
    buildCards(c.value("games").toList());
    buildTabs(c.value("tabs").toList());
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

void LauncherWindow::buildTabs(const QVariantList &tabs)
{
    for (QQuickItem *r : {static_cast<QQuickItem *>(m_leftTabs), static_cast<QQuickItem *>(m_rightTabs)})
        for (QQuickItem *child : r->childItems()) {
            child->setParentItem(nullptr);
            child->deleteLater();
        }
    for (const QVariant &v : tabs) {
        const QVariantMap tab = v.toMap();
        const QString name = tab.value("name").toString();
        const bool selected = truthy(tab.value("selected"));
        auto *pill = rect(name == "launcher" ? m_rightTabs : m_leftTabs);
        const QVariant shown = tab.value("visible");
        pill->setVisible(!shown.isValid() || shown.isNull() || truthy(shown));
        pill->setHeight(38);
        pill->setRadius(19);
        auto *label = text(pill, tab.value("label").toString(), selected ? theme::ink : theme::muted, theme::fontBody, sansSemi);
        centerIn(label, pill);
        pill->setWidth(pill->isVisible() ? label->implicitWidth() + 36 : 0);
        auto *m = mouseArea(pill, true, Qt::PointingHandCursor);
        auto look = [pill, label, m, selected](bool animated) {
            const bool hover = m->hovered();
            animate(pill, "color", selected ? theme::gold : (hover ? theme::field : theme::transparent), 120,
                    QEasingCurve::Linear, animated);
            label->setColor(selected ? theme::ink : (hover ? theme::text : theme::muted));
        };
        look(false);
        connect(m, &QQuickMouseArea::hoveredChanged, pill, [look] { look(true); });
        connect(m, &QQuickMouseArea::clicked, pill, [this, name] { m_backend->showTab(name); });
        navTarget(pill, "tab:" + name, [this, name] { m_backend->showTab(name); });
        focusRing(pill);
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
    const bool blocked = label == "UPDATING...", running = label == "STOP";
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
    if (QScreen *s = screen()) {
        const QRect g = s->geometry(), avail = s->availableVirtualGeometry();
        if (sx >= g.x() - 50 && sx <= g.x() + avail.width() - 200 && sy >= g.y() && sy <= g.y() + avail.height() - 200)
            setPosition(sx, sy);
    }
    if (maximized)
        setWindowStates(Qt::WindowMaximized);
    if (show)
        setVisible(true);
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
    }
    saved.sync();
}

bool LauncherWindow::event(QEvent *event)
{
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
