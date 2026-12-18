#include "page.h"

#include "backend.h"
#include "controls.h"
#include "effects.h"
#include "navigator.h"
#include "theme.h"

#include <QFontMetricsF>
#include <QImageReader>
#include <QPainter>
#include <QSettings>

#include <algorithm>
#include <cmath>
#include <memory>

namespace ui {

namespace {

using theme::sans;
using theme::sansSemi;

Backend *backend()
{
    return context().backend;
}

// a node's text as QML's String(): absent or null is ""
QString textOf(const QVariantMap &n, const char *key)
{
    const QVariant v = n.value(QLatin1String(key));
    return v.isValid() && !v.isNull() ? v.toString() : QString();
}

// removes an item and what it holds (at the next turn of the event loop, as Qt Quick's repeaters do)
void discard(QQuickItem *item)
{
    item->setParentItem(nullptr);
    item->deleteLater();
}

void clearChildren(QQuickItem *parent)
{
    for (QQuickItem *child : parent->childItems())
        discard(child);
}

// A rounded card holding one section of a page: a heading with a yellow mark, a note, then its rows.
QQuickRectangle *sectionCard(QQuickItem *parent, const QVariantMap &node)
{
    auto *card = rect(parent, theme::card);
    card->setRadius(theme::radiusCard);
    border(card, theme::cardLine);
    auto *body = column(card, 8);
    body->setPosition(QPointF(22, 20));
    auto width = [card, body] { body->setWidth(card->width() - 44); };
    width();
    QObject::connect(card, &QQuickItem::widthChanged, body, width);
    const QString title = textOf(node, "title"), note = textOf(node, "note");
    QQuickItem *headingItem = nullptr;
    if (!title.isEmpty()) {
        auto *heading = row(body, 10);
        headingItem = heading;
        auto *mark = rect(heading, theme::gold);
        mark->setSize(QSizeF(4, 18));
        mark->setRadius(2);
        vcenter(mark, heading);
        text(heading, title, theme::text, theme::fontSection, sansSemi);
    }
    if (!note.isEmpty()) {
        auto *t = text(body, note, theme::muted, theme::fontSmall);
        t->setWrapMode(QQuickText::Wrap);
        t->setWidth(body->width());
        QObject::connect(body, &QQuickItem::widthChanged, t, [t, body] { t->setWidth(body->width()); });
    }
    if (!title.isEmpty())
        item(body)->setSize(QSizeF(1, 2));
    // a box that folds away under its title ("fold"; "folded": closed until opened once, then remembered)
    QQuickItem *holder = body;
    if (has(node, "fold") && headingItem) {
        auto *content = column(body, 8);
        holder = content;
        content->setWidth(body->width());
        QObject::connect(body, &QQuickItem::widthChanged, content, [content, body] { content->setWidth(body->width()); });
        auto open = std::make_shared<bool>(true);
        {
            QSettings remembered;
            remembered.beginGroup(QStringLiteral("folded"));
            *open = remembered.value(title, has(node, "folded") ? QStringLiteral("false") : QStringLiteral("true")).toString() != "false";
        }
        auto *button = rect(card, theme::field);
        button->setSize(QSizeF(30, 30));
        button->setRadius(15);
        button->setPosition(QPointF(card->width() - 52, 14));
        QObject::connect(card, &QQuickItem::widthChanged, button, [button, card] { button->setX(card->width() - 52); });
        auto *chevron = new QQuickText(button);
        chevron->setText(QStringLiteral("▾"));
        chevron->setColor(theme::gold);
        chevron->setFont(font(chevron->font(), 15));
        centerIn(chevron, button);
        auto *hit = item(card);   // the whole title line opens / closes
        hit->setPosition(QPointF(0, 0));
        hit->setHeight(56);
        hit->setWidth(card->width());
        QObject::connect(card, &QQuickItem::widthChanged, hit, [hit, card] { hit->setWidth(card->width()); });
        auto *m = mouseArea(hit, true, Qt::PointingHandCursor);
        auto apply = [content, chevron, open] {
            content->setVisible(*open);
            chevron->setRotation(*open ? 0 : -90);
        };
        apply();
        auto toggle = [open, title, apply] {
            *open = !*open;
            QSettings remembered;
            remembered.beginGroup(QStringLiteral("folded"));
            remembered.setValue(title, *open ? QStringLiteral("true") : QStringLiteral("false"));
            apply();
        };
        QObject::connect(m, &QQuickMouseArea::hoveredChanged, button,
                         [button, m] { animate(button, "color", m->hovered() ? theme::fieldHi : theme::field, 120); });
        QObject::connect(m, &QQuickMouseArea::clicked, card, toggle);
        navTarget(hit, "fold:" + title, toggle);
        focusRing(hit, -2, 12);
    }
    for (const QVariant &v : node.value("items").toList()) {
        auto *n = new NodeView(holder, v.toMap());
        n->setWidth(holder->width());
        QObject::connect(holder, &QQuickItem::widthChanged, n, [n, holder] { n->setWidth(holder->width()); });
    }
    card->setImplicitHeight(body->implicitHeight() + 40);
    QObject::connect(body, &QQuickItem::implicitHeightChanged, card, [card, body] { card->setImplicitHeight(body->implicitHeight() + 40); });
    return card;
}

QQuickItem *picture(QQuickItem *parent, const QString &path, qreal height);

// One setting: its name and explanation, and its control on the right, or under the text when the control is too wide
// to sit beside it (a long row of choices in a narrow card). A row with no name (a setup step's: the step's heading
// names it) shows only its explanation, in the name's place and in the text colour. "icon": a picture file left of the
// text (a trophy's), faded when the row is "dim" (a trophy not earned yet).
QQuickItem *settingRow(QQuickItem *parent, const QVariantMap &node)
{
    auto *r = item(parent);
    constexpr qreal iconSize = 48;
    QQuickItem *icon = nullptr;
    if (!textOf(node, "icon").isEmpty()) {
        icon = picture(r, textOf(node, "icon"), iconSize);
        icon->setWidth(iconSize);   // a square box whatever the file's size, so the names line up
        icon->setOpacity(truthy(node.value("dim")) ? 0.35 : 1);
    }
    const qreal indent = textOf(node, "icon").isEmpty() ? 0 : iconSize + 14;
    auto *texts = column(r, 3);
    QQuickText *title = nullptr;
    if (!textOf(node, "title").isEmpty()) {
        title = text(texts, textOf(node, "title"), theme::text, theme::fontRowTitle, sansSemi);
        title->setWrapMode(QQuickText::Wrap);
    }
    QQuickText *hint = nullptr;
    if (has(node, "hint")) {
        hint = text(texts, textOf(node, "hint"), title ? theme::muted : theme::text, theme::fontSmall);
        hint->setWrapMode(QQuickText::Wrap);
        hint->setLineHeight(1.15);
    }
    const QVariant control = node.value("control");
    auto *ctl = new NodeView(r, truthy(control) ? control.toMap() : QVariantMap());
    auto busy = std::make_shared<bool>(false);
    auto layout = [r, icon, indent, texts, title, hint, ctl, busy] {
        if (*busy)
            return;
        *busy = true;
        const qreal controlWidth = ctl->naturalWidth();
        const bool stacked = controlWidth > r->width() * 0.46;
        ctl->setWidth(std::min(controlWidth, r->width()));
        const qreal tw = (stacked ? r->width() : (r->width() - ctl->width()) - 20) - indent;
        texts->setX(indent);
        texts->setWidth(tw);
        if (title)
            title->setWidth(tw);
        if (hint)
            hint->setWidth(tw);
        const qreal th = std::max(texts->implicitHeight(), icon ? icon->height() : 0), ch = ctl->height();
        const qreal h = stacked ? th + 10 + ch + 8 : std::max(th, ch) + 10;
        r->setImplicitHeight(h);
        texts->setY(stacked ? 4 + (th - texts->implicitHeight()) / 2 : (h - texts->implicitHeight()) / 2);
        if (icon)
            icon->setPosition(QPointF(0, stacked ? 4 : (h - icon->height()) / 2));
        ctl->setPosition(QPointF(stacked ? 0 : r->width() - ctl->width(), stacked ? th + 14 : (h - ch) / 2));
        *busy = false;
    };
    layout();
    QObject::connect(r, &QQuickItem::widthChanged, r, layout);
    QObject::connect(ctl, &NodeView::naturalWidthChanged, r, layout);
    QObject::connect(ctl, &QQuickItem::heightChanged, r, layout);
    QObject::connect(texts, &QQuickItem::implicitHeightChanged, r, layout);
    return r;
}

// A box that folds away to its title: click the title row or the chevron. Open / closed is remembered.
QQuickRectangle *collapsibleGroup(QQuickItem *parent, const QVariantMap &node)
{
    const QString title = textOf(node, "title");
    auto *group = rect(parent, QColor("#12ffffff"));   // glass, like the cards around it
    group->setRadius(14);
    border(group, theme::cardLine);
    group->setClip(true);
    auto open = std::make_shared<bool>(true);
    if (!title.isEmpty()) {   // a group the page marks "folded" starts closed until the player opens it
        QSettings remembered;
        remembered.beginGroup(QStringLiteral("folded"));
        *open = remembered.value(title, has(node, "folded") ? QStringLiteral("false") : QStringLiteral("true")).toString() != "false";
    }
    auto *header = item(group);
    header->setHeight(50);
    std::function<void()> toggle;
    navTarget(header, "group:" + title, {});   // A / Enter folds or opens the group (set below)
    focusRing(header, -2, 12);   // inside: the group clips its edges
    auto *label = text(header, title, theme::text, theme::fontRowTitle, sansSemi);
    left(label, header, QQuickAnchors::LeftAnchor, 18);
    vcenter(label, header);
    auto *button = rect(header, theme::field);
    right(button, header, QQuickAnchors::RightAnchor, 12);
    vcenter(button, header);
    button->setSize(QSizeF(32, 32));
    button->setRadius(16);
    auto *chevronText = new QQuickText(button);
    chevronText->setText(QStringLiteral("▾"));
    chevronText->setColor(theme::gold);
    chevronText->setFont(font(chevronText->font(), 16));
    centerIn(chevronText, button);
    chevronText->setRotation(*open ? 0 : -90);
    auto *m = mouseArea(header, true, Qt::PointingHandCursor);
    QObject::connect(m, &QQuickMouseArea::hoveredChanged, button,
                     [button, m] { animate(button, "color", m->hovered() ? theme::fieldHi : theme::field, 120); });

    auto *body = item(group);
    top(body, header, QQuickAnchors::BottomAnchor);
    body->setClip(true);
    auto *content = column(body, 6);
    content->setX(18);
    for (const QVariant &v : node.value("items").toList()) {
        auto *n = new NodeView(content, v.toMap());
        n->setWidth(content->width());
        QObject::connect(content, &QQuickItem::widthChanged, n, [n, content] { n->setWidth(content->width()); });
    }
    auto width = [group, header, body, content] {
        header->setWidth(group->width());
        body->setWidth(group->width());
        content->setWidth(body->width() - 36);
    };
    width();
    QObject::connect(group, &QQuickItem::widthChanged, body, width);
    auto height = [group, header, body] { group->setImplicitHeight(header->height() + body->height() + 2); };
    QObject::connect(body, &QQuickItem::heightChanged, group, height);
    // height and opacity follow open / closed, animated (as the content is laid out the first time too)
    auto look = [body, content, open](bool animated) {
        animate(body, "height", *open ? content->implicitHeight() + 16 : 0.0, 260, QEasingCurve::OutCubic, animated);
        animate(body, "opacity", *open ? 1.0 : 0.0, 200, QEasingCurve::Linear, animated);
    };
    look(false);
    height();
    // the content growing (laid out, a new page) follows at once; only opening / closing animates (a hidden window,
    // as for --screenshots, runs no animations: the body stayed at its first, tiny height)
    QObject::connect(content, &QQuickItem::implicitHeightChanged, body, [look] { look(false); });
    toggle = [open, title, look, chevronText] {
        *open = !*open;
        QSettings remembered;
        remembered.beginGroup(QStringLiteral("folded"));
        remembered.setValue(title.isEmpty() ? QStringLiteral("group") : title, *open ? QStringLiteral("true") : QStringLiteral("false"));
        look(true);
        animate(chevronText, "rotation", *open ? 0.0 : -90.0, 220, QEasingCurve::OutCubic);
    };
    navHook(header)->activate = toggle;
    QObject::connect(m, &QQuickMouseArea::clicked, group, [toggle] { toggle(); });
    return group;
}

// a picture file shown at a height, its width to scale (a Controls slot's image)
QQuickItem *picture(QQuickItem *parent, const QString &path, qreal height)
{
    QImageReader reader(path);
    const QSize size = reader.size();
    auto image = std::make_shared<QImage>(reader.read());
    auto *p = new PaintedItem(parent, [image](QPainter *painter, qreal w, qreal h) {
        if (!image->isNull())
            painter->drawImage(QRectF(0, 0, w, h), *image);
    });
    p->setSize(QSizeF(size.height() > 0 ? height * size.width() / size.height() : 0, height));
    return p;
}

} // namespace

// --- NodeView -------------------------------------------------------------------------------------------------------

NodeView::NodeView(QQuickItem *parent, const QVariantMap &node) : QQuickItem(parent), m_node(node), m_kind(textOf(node, "t"))
{
    m_item = build();
    if (m_item) {
        m_item->setWidth(width());
        setImplicitHeight(m_item->implicitHeight());
        connect(m_item, &QQuickItem::implicitHeightChanged, this, [this] { setImplicitHeight(m_item->implicitHeight()); });
        if (!m_measure)
            connect(m_item, &QQuickItem::implicitWidthChanged, this, &NodeView::measure);
    }
    measure();
}

void NodeView::geometryChange(const QRectF &now, const QRectF &before)
{
    QQuickItem::geometryChange(now, before);
    if (m_item && now.width() != before.width())
        m_item->setWidth(now.width());
    // a panel in a grid row is stretched to the row's height, a card to its line's tallest card (its plate follows; its
    // content stays at the top)
    if (m_item && (m_kind == "panel" || m_kind == "card") && now.height() != before.height())
        m_item->setHeight(std::max(now.height(), m_item->implicitHeight()));
}

void NodeView::measure()
{
    qreal w;
    if (truthy(m_node.value("w")))
        w = m_node.value("w").toDouble();
    else if (m_measure)
        w = m_measure();
    else
        w = m_item ? m_item->implicitWidth() : 0;
    if (w == m_natural)
        return;
    m_natural = w;
    setImplicitWidth(w);
    emit naturalWidthChanged();
}

QQuickItem *NodeView::build()
{
    const QVariantMap &n = m_node;
    const QString id = textOf(n, "id");
    Backend *b = backend();
    if (m_kind == "section")
        return sectionCard(this, n);
    if (m_kind == "row")
        return settingRow(this, n);
    if (m_kind == "box") {
        QQuickItem *made = textOf(n, "dir") == "h" ? buildHBox() : buildVBox();
        // "click": the whole line acts as that button (a step of the setup's list: its mark and its title), with a soft
        // highlight under the mouse; controls in the line keep their own clicks
        if (const QString target = textOf(n, "click"); !target.isEmpty()) {
            auto *glow = rect(this, QColor(Qt::transparent));
            fill(glow, this, -4);
            glow->setRadius(10);
            glow->setZ(-2);
            auto *m = mouseArea(this, true, Qt::PointingHandCursor);
            m->setZ(-1);
            connect(m, &QQuickMouseArea::clicked, this, [b, target] { b->act(target, "button"); });
            connect(m, &QQuickMouseArea::hoveredChanged, glow, [glow, m] {
                glow->setColor(m->hovered() ? QColor("#1effffff") : QColor(Qt::transparent));
            });
        }
        return made;
    }
    if (m_kind == "label")
        return has(n, "slot") || has(n, "image") || has(n, "pad") ? buildSlot() : buildLabel();
    if (m_kind == "button") {
        const QVariant kind = n.value("kind");
        return pillButton(this, textOf(n, "text"), kind.isValid() && !kind.isNull() ? kind.toString() : "secondary", false, id,
                          [b, id] { b->act(id, "button"); }, !has(n, "disabled"));
    }
    if (m_kind == "toggle")
        return toggleSwitch(this, truthy(n.value("v")), id, [b, id](bool v) { b->act(id, "toggle", v); });
    if (m_kind == "choice") {
        const QVariant en = n.value("en");
        return choiceBar(this, n.value("opts").toList(), textOf(n, "v"), en.isValid() ? truthy(en) : true, id,
                         [b, id](const QString &v) { b->act(id, "choice", v); });
    }
    if (m_kind == "slider")
        return sliderBar(this, n.value("v").toInt(), n.value("min").toInt(), n.value("max").toInt(), textOf(n, "unit"), id,
                         [b, id](int v) { b->act(id, "slider", v); });
    if (m_kind == "dropdown")
        return dropdownBox(this, n.value("opts").toList(), textOf(n, "v"), textOf(n, "label"), id,
                           [b, id](const QString &v) { b->act(id, "dropdown", v); });
    if (m_kind == "chip")
        return chipButton(this, textOf(n, "text"), truthy(n.value("v")), id, [b, id](bool v) { b->act(id, "chip", v); });
    if (m_kind == "entry") {
        const QVariantMap button = n.value("button").toMap();
        const QString buttonId = textOf(button, "id");
        InputHandlers on;
        on.edited = [b, id](const QString &v) { b->act(id, "entry", v); };
        on.submitted = [b, id] { b->act(id, "enter"); };
        on.buttonClicked = [b, buttonId] { b->act(buttonId, "button"); };
        on.editing = [b](bool editing) { b->setEditing(editing); };
        return inputField(this, textOf(n, "v"), has(n, "secret"), id, has(n, "button") ? textOf(button, "text") : QString(), on);
    }
    if (m_kind == "log")
        return logView(this, textOf(n, "text"));
    if (m_kind == "progress")
        return new ProgressLine(this, n.value("v").toDouble(), theme::field, theme::gold, id);   // grows on across rebuilds
    if (m_kind == "card")
        return presetCard(this, n);
    if (m_kind == "list")
        return buildList();
    if (m_kind == "sep") {
        auto *sep = item(this);
        sep->setImplicitHeight(9);
        auto *l = rect(sep, theme::cardLine);
        l->setY(4);
        l->setHeight(1);
        l->setWidth(sep->width());
        connect(sep, &QQuickItem::widthChanged, l, [l, sep] { l->setWidth(sep->width()); });
        return sep;
    }
    if (m_kind == "dot") {
        auto *dot = item(this);
        dot->setImplicitWidth(14);
        dot->setImplicitHeight(14);
        auto *d = rect(dot, has(n, "color") ? QColor::fromString(textOf(n, "color")) : theme::dim);
        centerIn(d, dot);
        d->setSize(QSizeF(10, 10));
        d->setRadius(5);
        return dot;
    }
    if (m_kind == "group")
        return collapsibleGroup(this, n);
    if (m_kind == "panel")
        return buildPanel();
    if (m_kind == "grid")
        return buildGrid();
    if (m_kind == "gap") {   // empty room between parts of a page
        auto *gap = item(this);
        gap->setImplicitHeight(n.value("h").toDouble() > 0 ? n.value("h").toDouble() : 8);
        return gap;
    }
    if (m_kind == "status") {   // a setup step's mark: a green check, a red X, or its number (gold now, dim later)
        const QString state = textOf(n, "state");
        const int number = n.value("n").toInt();
        auto *mark = new PaintedItem(this, [state, number](QPainter *p, qreal w, qreal h) {
            p->setRenderHint(QPainter::Antialiasing);
            const QRectF circle(1, 1, w - 2, h - 2);
            const QPointF c = circle.center();
            if (state == "ok" || state == "bad") {
                p->setPen(Qt::NoPen);
                p->setBrush(state == "ok" ? theme::green : theme::red);
                p->drawEllipse(circle);
                p->setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p->setBrush(Qt::NoBrush);
                const qreal r = circle.width() / 2;
                if (state == "ok")
                    p->drawPolyline(QPolygonF({c + QPointF(-0.42 * r, 0.02 * r), c + QPointF(-0.1 * r, 0.34 * r),
                                               c + QPointF(0.45 * r, -0.3 * r)}));
                else {
                    p->drawLine(c + QPointF(-0.33 * r, -0.33 * r), c + QPointF(0.33 * r, 0.33 * r));
                    p->drawLine(c + QPointF(0.33 * r, -0.33 * r), c + QPointF(-0.33 * r, 0.33 * r));
                }
                return;
            }
            const QColor ring = state == "now" ? theme::gold : theme::dim;
            p->setPen(QPen(ring, 1.6));
            p->setBrush(state == "now" ? QColor("#22e8b23e") : QColor(Qt::transparent));
            p->drawEllipse(circle.adjusted(0.8, 0.8, -0.8, -0.8));
            if (number > 0) {
                QFont f(theme::sansSemi);
                f.setPixelSize(int(h * 0.5));
                p->setFont(f);
                p->setPen(ring);
                p->drawText(circle, Qt::AlignCenter, QString::number(number));
            } else if (state == "now" && number == 0) {   // a check under way: three dots (-1: an empty ring)
                p->setPen(Qt::NoPen);
                p->setBrush(ring);
                for (int i = -1; i <= 1; ++i) p->drawEllipse(c + QPointF(i * 4.5, 0), 1.6, 1.6);
            }
        });
        mark->setImplicitWidth(24);
        mark->setImplicitHeight(24);
        mark->setSize(QSizeF(24, 24));
        if (has(n, "click")) {   // a done step's check: a click goes back to that step
            auto *m = mouseArea(mark, true, Qt::PointingHandCursor);
            connect(m, &QQuickMouseArea::clicked, mark, [b, id] { b->act(id, "button"); });
            connect(m, &QQuickMouseArea::hoveredChanged, mark, [mark, m] { mark->setScale(m->hovered() ? 1.12 : 1.0); });
            navTarget(mark, id, [b, id] { b->act(id, "button"); });
            focusRing(mark, 2, 14);
        }
        return mark;
    }
    return nullptr;
}

QQuickItem *NodeView::buildLabel()
{
    const QVariantMap &n = m_node;
    const QString id = textOf(n, "id");
    const bool goldBg = textOf(n, "bg").toLower() == "#e8b23e", click = has(n, "click");
    auto *t = new QQuickText(this);
    t->setText(textOf(n, "text"));
    t->setWrapMode(QQuickText::Wrap);
    QColor c;
    if (goldBg)
        t->setColor(theme::ink);
    else if (n.contains("fg") && theme::mapColor(textOf(n, "fg"), &c))
        t->setColor(c);
    const bool serif = has(n, "serif"), bold = has(n, "bold");
    t->setFont(font(t->font(), px(n.value("size")),
                    has(n, "mono") ? QStringLiteral("Consolas") : (serif ? theme::serif : (bold ? sansSemi : sans)),
                    serif && bold));
    t->setTextFormat(QQuickText::PlainText);
    // "lineh": as tall as that line (a step's 24 px mark), the text centred in it
    if (const qreal line = n.value("lineh").toDouble(); line > 0) {
        const qreal pad = std::max<qreal>(0, (line - QFontMetricsF(t->font()).height()) / 2);
        t->setTopPadding(pad);
        t->setBottomPadding(pad);
    }
    if (goldBg) {
        t->setPadding(3);
        t->setLeftPadding(6);
        t->setRightPadding(6);
    }
    // the text's one-line width (implicitWidth follows the wrapped width once a width is set)
    auto *probe = new QQuickText(t);
    probe->setVisible(false);
    probe->setText(t->text());
    probe->setFont(t->font());
    probe->setTextFormat(QQuickText::PlainText);
    if (goldBg) {
        auto *bg = rect(t, theme::gold);
        fill(bg, t);
        bg->setZ(-1);
        bg->setRadius(bg->height() / 2);
        connect(bg, &QQuickItem::heightChanged, bg, [bg] { bg->setRadius(bg->height() / 2); });
    }
    auto *m = mouseArea(t, false, click ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (!click)
        m->setEnabled(false);
    Backend *b = backend();
    connect(m, &QQuickMouseArea::clicked, t, [b, id] { b->act(id, "click"); });
    navTarget(t, id, [b, id] { b->act(id, "click"); });
    setNavEnabled(t, click);
    focusRing(t);
    m_measure = [t, probe] { return probe->implicitWidth() + t->leftPadding() + t->rightPadding() + 2; };
    connect(probe, &QQuickItem::implicitWidthChanged, this, &NodeView::measure);
    return t;
}

// a Controls slot (a key / mouse binding or a controller button): click to rebind, right-click to clear
QQuickItem *NodeView::buildSlot()
{
    const QVariantMap &n = m_node;
    const QString id = textOf(n, "id");
    const bool waiting = textOf(n, "fg").toLower() == "#e8b23e", click = has(n, "click"), rclick = has(n, "rclick");
    auto *slot = rect(this);
    slot->setImplicitWidth(118);
    slot->setImplicitHeight(30);
    slot->setRadius(9);
    border(slot, waiting ? theme::gold : theme::line);
    if (has(n, "pad")) {   // a controller button drawn here
        auto *icon = padIcon(slot, n.value("pad").toMap(), 22);
        centerIn(icon, slot);
    }
    if (has(n, "image")) {
        auto *image = picture(slot, textOf(n, "image"), 22);
        centerIn(image, slot);
    }
    if (!has(n, "image") && !has(n, "pad")) {
        auto *t = text(slot, textOf(n, "text"), waiting ? theme::gold : theme::text, theme::fontSmall);
        centerIn(t, slot);
        t->setWidth(slot->width() - 10);
        connect(slot, &QQuickItem::widthChanged, t, [t, slot] { t->setWidth(slot->width() - 10); });
        t->setHAlign(QQuickText::AlignHCenter);
        t->setElideMode(QQuickText::ElideRight);
    }
    auto *m = mouseArea(slot, true, click ? Qt::PointingHandCursor : Qt::ArrowCursor);
    m->setAcceptedButtons(Qt::LeftButton | Qt::RightButton);
    if (!click && !rclick)
        m->setEnabled(false);
    auto color = [slot, m, waiting, click] {
        slot->setColor(waiting ? QColor("#2a2416") : (m->hovered() && click ? theme::fieldHi : theme::field));
    };
    color();
    connect(m, &QQuickMouseArea::hoveredChanged, slot, color);
    Backend *b = backend();
    connect(m, &QQuickMouseArea::clicked, slot, [b, id](QQuickMouseEvent *mouse) {
        b->act(id, mouse->button() == Qt::RightButton ? "rclick" : "click");
    });
    // controller / keyboard focus: A / Enter rebinds (a click), X / Delete clears (right-click)
    navTarget(slot, id, [b, id, click] { if (click) b->act(id, "click"); },
              [b, id, rclick] { if (rclick) b->act(id, "rclick"); });
    setNavEnabled(slot, click || rclick);
    focusRing(slot);
    return slot;
}

// One line: buttons, chips and controls keep their size; a text takes what is left and wraps. What the launcher packs on
// the right (a friend's Cancel) sits at the right edge; the rest wraps when it does not fit.
QQuickItem *NodeView::buildHBox()
{
    const QVariantMap &n = m_node;
    constexpr qreal spacing = 10;
    auto *hbox = item(this);
    QVariantList lefts, rights;
    for (const QVariant &v : n.value("items").toList())
        (v.toMap().value("side").toString() == "right" ? rights : lefts).append(v);
    auto *hrow = flow(hbox, spacing);
    auto *rightRow = row(hbox, spacing);
    right(rightRow, hbox, QQuickAnchors::RightAnchor);
    QList<NodeView *> leftCells, rightCells;
    for (const QVariant &v : lefts)
        leftCells << new NodeView(hrow, v.toMap());
    for (const QVariant &v : rights)
        rightCells << new NodeView(rightRow, v.toMap());
    const qreal maxw = truthy(n.value("maxw")) ? n.value("maxw").toDouble() : 100000;
    const bool center = has(n, "center");
    // a cell's width: cards side by side and boxes marked "share" (the Controls columns) share the line; boxes, logs
    // and progress bars fill it; a text takes its own width up to the room left (at least 40); the rest keep theirs
    auto cellWidth = [](NodeView *cell, qreal room, int count) {
        const QVariantMap &m = cell->node();
        const QString t = textOf(m, "t");
        const bool grows = t == "label", fills = t == "box" || t == "log" || t == "progress";
        const bool shares = t == "card" || m.value("share").toBool();
        if (t == "card") {   // cards: all on one line while each keeps 150 px (whole words), else even rows (5 -> 3 + 2)
            constexpr qreal minCard = 150;
            int each = count;
            while (each > 1 && (room - spacing * (each - 1)) / each < minCard)
                --each;
            const int rows = (count + each - 1) / each;
            each = (count + rows - 1) / rows;
            return (room - spacing * (each - 1)) / each;
        }
        if (shares)
            return (room - spacing * (count - 1)) / count;
        if (fills)
            return room;
        if (grows && truthy(m.value("w")))
            return std::min(m.value("w").toDouble(), room);
        if (grows)
            return std::max<qreal>(40, std::min(cell->naturalWidth(), room));
        return std::min(cell->naturalWidth(), room);
    };
    auto busy = std::make_shared<bool>(false);
    auto layout = [this, hbox, hrow, rightRow, leftCells, rightCells, maxw, center, cellWidth, busy] {
        if (*busy)
            return;
        *busy = true;
        for (NodeView *cell : rightCells)
            cell->setWidth(cellWidth(cell, width() / 2, 1));
        const bool anyRight = !rightCells.isEmpty();
        const qreal rightWidth = anyRight ? rightRow->implicitWidth() : 0;
        hrow->setWidth(std::max<qreal>(40, std::min(maxw, width() - (anyRight ? rightWidth + spacing : 0))));
        hrow->setX(center ? std::max<qreal>(0, (width() - hrow->width()) / 2) : 0);
        for (NodeView *cell : leftCells)
            cell->setWidth(cellWidth(cell, hrow->width(), int(leftCells.size())));
        hbox->setImplicitHeight(std::max(hrow->height(), rightRow->height()));
        *busy = false;
        measure();
    };
    m_measure = [hrow, rightRow, leftCells, rightCells] {
        qreal w = 0;
        for (NodeView *cell : leftCells)
            w += cell->naturalWidth();
        w += std::max<qreal>(0, leftCells.size() - 1) * spacing;
        return w + (rightCells.isEmpty() ? 0 : rightRow->width() + spacing);
    };
    // cards side by side (the setup's quality levels) all get the tallest one's height, so the line is even whatever
    // text each card carries (a second line, the RECOMMENDED tag)
    QList<NodeView *> cards;
    for (NodeView *cell : leftCells)
        if (textOf(cell->node(), "t") == "card")
            cards << cell;
    if (cards.size() > 1) {
        auto even = [cards] {
            qreal tallest = 0;
            for (NodeView *card : cards)
                tallest = std::max(tallest, card->implicitHeight());
            for (NodeView *card : cards)
                card->setHeight(tallest);
        };
        for (NodeView *card : cards)
            connect(card, &QQuickItem::implicitHeightChanged, hbox, even);
        even();
    }
    layout();
    connect(this, &QQuickItem::widthChanged, hbox, layout);
    connect(rightRow, &QQuickItem::widthChanged, hbox, layout);
    connect(rightRow, &QQuickItem::implicitWidthChanged, hbox, layout);
    connect(hrow, &QQuickItem::heightChanged, hbox, layout);
    connect(rightRow, &QQuickItem::heightChanged, hbox, layout);
    for (NodeView *cell : leftCells + rightCells)
        connect(cell, &NodeView::naturalWidthChanged, hbox, layout);
    return hbox;
}

// A rounded inner panel inside a section (a setup step, a part of a page): a slightly lighter plate with a thin
// border, its items one under the other with room around them. "accent": the gold border of the step under way;
// "dim": a darker plate for what comes later.
QQuickItem *NodeView::buildPanel()
{
    const bool accent = has(m_node, "accent"), dim = has(m_node, "dim"), lit = has(m_node, "lit");
    // lit: a setting card whose switch is on (a warm gold tint and edge)
    auto *plate = rect(this, lit ? QColor("#30e8b23e") : dim ? QColor("#70101014") : QColor("#a01c1c22"));
    plate->setRadius(14);
    border(plate, accent ? QColor("#b0e8b23e") : lit ? QColor("#80e8b23e") : QColor("#2affffff"), accent ? 1.5 : 1);
    constexpr qreal pad = 14;
    auto *col = column(plate, 7);
    col->setPosition(QPointF(pad, pad));
    QList<NodeView *> cells;
    for (const QVariant &v : m_node.value("items").toList()) {
        auto *cell = new NodeView(col, v.toMap());
        cells << cell;
    }
    connect(plate, &QQuickItem::widthChanged, col, [plate, col, cells] {
        col->setWidth(std::max<qreal>(0, plate->width() - 2 * pad));
        for (NodeView *cell : cells)
            cell->setWidth(col->width());
    });
    auto height = [plate, col] { plate->setImplicitHeight(col->implicitHeight() + 2 * pad); };
    height();
    connect(col, &QQuickItem::implicitHeightChanged, plate, height);
    return plate;
}

// Items side by side in columns ("weights": each column's share of the width, default equal), wrapping into rows
// when there are more items than columns. Every cell of a row is as tall as the tallest, so panels end level.
QQuickItem *NodeView::buildGrid()
{
    QList<double> weights;
    for (const QVariant &w : m_node.value("weights").toList()) weights << std::max(0.1, w.toDouble());
    const QVariantList items = m_node.value("items").toList();
    if (weights.isEmpty())
        for (int i = 0; i < std::max<qsizetype>(1, items.size()); ++i) weights << 1.0;
    const qreal gap = m_node.value("gap").toDouble() > 0 ? m_node.value("gap").toDouble() : 12;
    auto *area = item(this);
    QList<NodeView *> cells;
    for (const QVariant &v : items) cells << new NodeView(area, v.toMap());
    auto place = [area, cells, weights, gap] {
        const int cols = int(weights.size());
        double total = 0;
        for (double w : weights) total += w;
        const qreal room = std::max<qreal>(0, area->width() - gap * (cols - 1));
        qreal y = 0;
        for (int start = 0; start < cells.size(); start += cols) {
            qreal x = 0, tallest = 0;
            for (int c = 0; c < cols && start + c < cells.size(); ++c) {
                NodeView *cell = cells[start + c];
                cell->setPosition(QPointF(x, y));
                cell->setWidth(room * weights[c] / total);
                tallest = std::max(tallest, cell->implicitHeight());
                x += cell->width() + gap;
            }
            for (int c = 0; c < cols && start + c < cells.size(); ++c) cells[start + c]->setHeight(tallest);
            y += tallest + (start + cols < cells.size() ? gap : 0);
        }
        area->setImplicitHeight(y);
    };
    connect(area, &QQuickItem::widthChanged, area, place);
    for (NodeView *cell : cells) connect(cell, &QQuickItem::implicitHeightChanged, area, place);
    place();
    return area;
}

QQuickItem *NodeView::buildVBox()
{
    auto *col = column(this, 6);
    QList<NodeView *> cells;
    for (const QVariant &v : m_node.value("items").toList()) {
        auto *cell = new NodeView(col, v.toMap());
        cells << cell;
        connect(cell, &NodeView::naturalWidthChanged, this, &NodeView::measure);
    }
    connect(col, &QQuickItem::widthChanged, col, [col, cells] {
        for (NodeView *cell : cells)
            cell->setWidth(col->width());
    });
    // as wide as its widest item needs (a framed text box: the box's own width)
    m_measure = [cells] {
        qreal w = 0;
        for (NodeView *cell : cells)
            w = std::max(w, cell->naturalWidth());
        return w;
    };
    return col;
}

QQuickItem *NodeView::buildList()
{
    const QVariantMap &n = m_node;
    const QString id = textOf(n, "id");
    auto *list = rect(this, theme::field);
    list->setRadius(theme::radiusField);
    border(list, theme::line);
    list->setClip(true);
    auto *col = column(list, 0);
    col->setPosition(QPointF(6, 6));
    const QVariantList sel = n.value("sel").toList();
    const QVariantList items = n.value("items").toList();
    Backend *b = backend();
    QList<QQuickItem *> lines;
    for (int i = 0; i < items.size(); ++i) {
        bool selected = false;
        for (const QVariant &s : sel)
            selected = selected || s.toInt() == i;
        auto *line = rect(col, theme::transparent);
        line->setHeight(28);
        line->setRadius(8);
        navTarget(line, id + "#" + QString::number(i), [b, id, i] { b->act(id, "list", QVariantList{i}); });
        focusRing(line, 0);
        auto *t = text(line, items.at(i).toString(), selected ? theme::ink : theme::text, theme::fontSmall);
        vcenter(t, line);
        t->setX(10);
        auto *m = mouseArea(line, true);
        auto color = [line, m, selected] { line->setColor(selected ? theme::gold : (m->hovered() ? theme::fieldHi : theme::transparent)); };
        color();
        connect(m, &QQuickMouseArea::hoveredChanged, line, color);
        connect(m, &QQuickMouseArea::clicked, line, [b, id, i] { b->act(id, "list", QVariantList{i}); });
        lines << line;
    }
    auto width = [list, col, lines] {
        col->setWidth(list->width() - 12);
        for (QQuickItem *line : lines)
            line->setWidth(col->width());
    };
    width();
    connect(list, &QQuickItem::widthChanged, list, width);
    list->setImplicitHeight(std::min<qreal>(220, col->implicitHeight() + 12));
    connect(col, &QQuickItem::implicitHeightChanged, list,
            [list, col] { list->setImplicitHeight(std::min<qreal>(220, col->implicitHeight() + 12)); });
    return list;
}

// --- PageView -------------------------------------------------------------------------------------------------------

namespace {

// a section's rough height, to put each in the shorter column (rows count most, long notes and logs too)
double weight(const QVariantMap &n)
{
    const QString t = textOf(n, "t");
    if (t == "row")
        return 3 + (has(n, "hint") ? textOf(n, "hint").size() / 110.0 : 0);
    if (t == "log")
        return 9;
    if (t == "label")
        return 1 + textOf(n, "text").size() / 120.0;
    if (t == "sep")
        return 0.3;
    if (has(n, "items")) {
        double w = t == "section" ? 2.5 : 0;
        for (const QVariant &c : n.value("items").toList())
            w += weight(c.toMap());
        return w;
    }
    return 2;
}

} // namespace

PageView::PageView(QQuickItem *parent, FrostedImage *backdrop, const QColor &backdropTint) : QQuickFlickable(parent)
{
    setProperty("navZone", 3);   // controller / keyboard navigation's band
    setClip(true);
    // Where the page meets the tabs and the PLAY bar, the cards curve away (rounded corners per column) instead of being
    // cut straight: outside these shapes the window background is drawn over the page (MaskCover). Where a full-width
    // card touches the top or the bottom edge, that edge is rounded across the whole width instead, so the card has no
    // notch at the column gap.
    m_mask = item(this);   // the Flickable itself, not its scrolling content
    m_mask->setVisible(false);
    m_middle = rect(m_mask);   // the middle (the gap between the columns too, so a full-width card has no seam)
    m_topStrip = rect(m_mask);
    m_topStrip->setRadius(theme::radiusCard);
    m_bottomStrip = rect(m_mask);
    m_bottomStrip->setRadius(theme::radiusCard);
    m_barShape = rect(m_mask);   // the scroll bar
    auto *cover = new MaskCover(this);   // the window background over everything outside the mask's shapes
    fill(cover, this);
    cover->setZ(1);
    cover->setBackdrop(backdrop);
    cover->setBase(theme::bg);
    cover->setTint(backdropTint);
    cover->setMaskItem(m_mask);
    QQuickItemPrivate::get(this)->layer()->setEnabled(true);   // the page is drawn through a layer, as it always was
    setContentWidth(width());
    setBoundsBehavior(QQuickFlickable::StopAtBounds);
    new ScrollBar(this, this, 10, true);

    m_content = column(contentItem(), 16);
    m_content->setX(theme::gutter);
    m_wideBlock = column(m_content, 16);   // a page's intro (the multiplayer banner, a note): a full-width card of its own
    m_wideBlock->setProperty("navColumn", true);   // up / down stay in a column first (navigator.cpp)
    m_split = row(m_content, 16);
    m_belowBlock = column(m_content, 16);   // full-width sections under the columns (the Controls bindings)
    m_belowBlock->setProperty("navColumn", true);
    connect(m_content, &QQuickItem::implicitHeightChanged, this, [this] { setContentHeight(m_content->implicitHeight() + 24); });
    setContentHeight(m_content->implicitHeight() + 24);
    connect(this, &QQuickFlickable::contentYChanged, this, [this] {
        if (m_shownTab == m_tab && m_settled)
            m_positions[m_tab] = contentY();
        updateMask();
    });
    connect(m_wideBlock, &QQuickItem::yChanged, this, &PageView::updateMask);
    connect(m_wideBlock, &QQuickItem::heightChanged, this, &PageView::updateMask);
    connect(m_belowBlock, &QQuickItem::yChanged, this, &PageView::updateMask);
    // a tab opens at its own place (the top the first time), once its page has been laid out
    m_settle.setSingleShot(true);
    m_settle.setInterval(150);
    connect(&m_settle, &QTimer::timeout, this, [this] {
        setContentY(m_positions.value(m_tab, 0));
        m_settled = true;
    });
    m_settle.start();
    layout();
}

void PageView::geometryChange(const QRectF &now, const QRectF &before)
{
    QQuickFlickable::geometryChange(now, before);
    if (now.size() != before.size())
        layout();
}

void PageView::setPage(const QVariantList &items, const QString &tab)
{
    m_items = items;   // a new page every time (the items binding of the QML window did the same)
    rebuild();
    itemsChanged();
    if (tab != m_tab) {
        m_tab = tab;
        tabChanged();
    }
}

// a page that changes keeps its scroll position; another tab opens where it was left (at the top the first time)
void PageView::itemsChanged()
{
    if (m_tab != m_shownTab) {
        m_shownTab = m_tab;
        m_keep = m_positions.value(m_tab, 0);
    } else {
        m_keep = contentY();
    }
    QMetaObject::invokeMethod(this, [this] {
        setContentY(std::max<qreal>(0, std::min(m_keep, contentHeight() - height())));
    }, Qt::QueuedConnection);
}

void PageView::tabChanged()
{
    m_settled = false;
    m_settle.start();
}

void PageView::rebuild()
{
    m_wide.clear();
    m_below.clear();
    QVariantList columned;
    for (const QVariant &v : m_items) {
        const QVariantMap n = v.toMap();
        if (textOf(n, "t") != "section")
            continue;
        (textOf(n, "column") == "wide" ? m_below : columned).append(v);
    }
    // one section alone (Setup) takes the whole width
    const bool single = columned.size() == 1 && m_below.isEmpty();
    for (const QVariant &v : m_items)
        if (textOf(v.toMap(), "t") != "section" || single)
            m_wide.append(v);
    // a section can ask for the right column (RPCN with its friend list, Cheats' Unlocks); the others stack on the left
    bool pinned = false;
    for (const QVariant &v : columned)
        pinned = pinned || textOf(v.toMap(), "column") == "right";
    m_full.clear();
    m_sections.clear();
    if (!single)
        for (const QVariant &v : columned) {
            const QVariantMap n = v.toMap();
            const bool full = pinned ? textOf(n, "column") == "right" : weight(n) >= 40;
            (full ? m_full : m_sections).append(v);
        }

    clearChildren(m_wideBlock);
    for (const QVariant &v : m_wide) {
        QVariantMap n = v.toMap();
        if (textOf(n, "t") != "section")
            n = QVariantMap{{"t", "section"}, {"title", ""}, {"note", ""}, {"items", QVariantList{v}}};
        sectionCard(m_wideBlock, n);
    }
    m_wideBlock->setVisible(!m_wide.isEmpty());
    clearChildren(m_belowBlock);
    for (const QVariant &v : m_below)
        new NodeView(m_belowBlock, v.toMap());
    m_belowBlock->setVisible(!m_below.isEmpty());
    rebuildColumns();
    layout();
}

void PageView::rebuildColumns()
{
    const int n = columns();
    m_builtColumns = n;
    QList<QVariantList> split;
    if (!m_full.isEmpty() && n == 2) {
        split = {m_sections, m_full};
    } else if (!m_full.isEmpty()) {
        split = {m_sections + m_full};
    } else {
        QList<double> load;
        for (int i = 0; i < n; ++i) {
            split.append(QVariantList());
            load.append(0);
        }
        for (const QVariant &s : m_sections) {
            int k = 0;
            for (int i = 1; i < n; ++i)
                if (load[i] < load[k])
                    k = i;
            split[k].append(s);
            load[k] += weight(s.toMap());
        }
    }
    clearChildren(m_split);
    bool any = false;
    for (const QVariantList &c : split) {
        auto *col = column(m_split, 16);
        col->setProperty("navColumn", true);
        for (const QVariant &v : c)
            new NodeView(col, v.toMap());
        any = any || !c.isEmpty();
    }
    m_split->setVisible(any);
}

void PageView::layout()
{
    if (columns() != m_builtColumns)
        rebuildColumns();
    setContentWidth(width());
    const qreal inner = innerWidth(), colWidth = columnWidth();
    m_content->setWidth(inner);
    m_wideBlock->setWidth(inner);
    for (QQuickItem *card : m_wideBlock->childItems())
        card->setWidth(inner);
    m_belowBlock->setWidth(inner);
    for (QQuickItem *node : m_belowBlock->childItems())
        node->setWidth(inner);
    for (QQuickItem *col : m_split->childItems()) {
        col->setWidth(colWidth);
        for (QQuickItem *node : col->childItems())
            node->setWidth(colWidth);
    }
    // the mask's shapes
    const int n = columns();
    while (m_columnShapes.size() < n) {
        auto *shape = rect(m_mask);
        shape->setRadius(theme::radiusCard);
        m_columnShapes << shape;
    }
    while (m_columnShapes.size() > n)
        discard(m_columnShapes.takeLast());
    for (int i = 0; i < n; ++i) {
        QQuickRectangle *shape = m_columnShapes.at(i);
        shape->setX(theme::gutter + i * (colWidth + 16));
        shape->setWidth(n == 1 ? inner : colWidth);
        shape->setHeight(height());
    }
    m_middle->setPosition(QPointF(theme::gutter, theme::radiusCard));
    m_middle->setSize(QSizeF(inner + 6, std::max<qreal>(0, height() - 2 * theme::radiusCard)));
    m_barShape->setPosition(QPointF(width() - 14, 0));
    m_barShape->setSize(QSizeF(14, height()));
    updateMask();
}

void PageView::updateMask()
{
    const qreal r = theme::radiusCard, viewBottom = contentY() + height();
    const bool wide = m_wideBlock->isVisible(), below = m_belowBlock->isVisible();
    const bool topWide = (wide && contentY() < m_wideBlock->y() + m_wideBlock->height())
                         || (below && contentY() >= m_belowBlock->y() - 16);
    const bool bottomWide = (wide && viewBottom <= m_wideBlock->y() + m_wideBlock->height() + 16)
                            || (below && viewBottom > m_belowBlock->y());
    m_topStrip->setX(theme::gutter);
    m_topStrip->setWidth(innerWidth());
    m_topStrip->setHeight(topWide ? 2 * r : 0);
    m_bottomStrip->setPosition(QPointF(theme::gutter, height() - 2 * r));
    m_bottomStrip->setWidth(innerWidth());
    m_bottomStrip->setHeight(bottomWide ? 2 * r : 0);
}

} // namespace ui
