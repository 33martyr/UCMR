#include "controls.h"

#include "backend.h"
#include "navigator.h"
#include "theme.h"

#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <QPauseAnimation>
#include <QPropertyAnimation>
#include <QSequentialAnimationGroup>

#include <QtQuick/private/qquickevents_p_p.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include <QKeyEvent>

namespace ui {

namespace {

using theme::sans;
using theme::sansSemi;

// height / 2 as the corner radius, kept as the height changes
void roundEnds(QQuickRectangle *r)
{
    r->setRadius(r->height() / 2);
    QObject::connect(r, &QQuickItem::heightChanged, r, [r] { r->setRadius(r->height() / 2); });
}

// an option of a choice bar or a dropdown: [value, label]
QString optionValue(const QVariant &o)
{
    return o.toList().value(0).toString();
}
QString optionLabel(const QVariant &o)
{
    return o.toList().value(1).toString();
}

double jsRound(double v)
{
    return std::floor(v + 0.5);
}

} // namespace

// --- PillButton -----------------------------------------------------------------------------------------------------

QQuickRectangle *pillButton(QQuickItem *parent, const QString &label, const QString &kind, bool big, const QString &navId,
                            const std::function<void()> &clicked, bool enabled)
{
    const bool primary = kind == "primary", outline = kind == "outline";
    auto *b = rect(parent);
    if (!enabled) {
        b->setEnabled(false);
        b->setOpacity(0.4);
    }
    b->setImplicitHeight(big ? 50 : (primary ? 40 : 34));
    roundEnds(b);
    border(b, outline ? theme::gold : (primary ? theme::transparent : theme::line), outline ? 1.5 : 1);
    if (label == QStringLiteral("←")) {   // a back button (the steps' header): a round button with a drawn arrow
        b->setImplicitWidth(b->implicitHeight());
        auto *arrow = new PaintedItem(b, [](QPainter *p, qreal w, qreal h) {
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(QPen(theme::text, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const qreal x = w / 2, y = h / 2;
            p->drawLine(QPointF(x - 5.5, y), QPointF(x + 5.5, y));
            p->drawPolyline(QPolygonF({{x - 0.5, y - 5}, {x - 5.5, y}, {x - 0.5, y + 5}}));
        });
        arrow->setSize(QSizeF(20, 20));
        centerIn(arrow, b);
    } else {
        auto *t = text(b, label, primary ? theme::ink : (outline ? theme::gold : theme::text),
                       big || primary ? theme::fontBody : theme::fontSmall, sansSemi);
        centerIn(t, b);
        const qreal pad = big ? 44 : 32;
        b->setImplicitWidth(t->implicitWidth() + pad);
        QObject::connect(t, &QQuickItem::implicitWidthChanged, b, [b, t, pad] { b->setImplicitWidth(t->implicitWidth() + pad); });
    }
    auto *m = mouseArea(b, true, enabled ? Qt::PointingHandCursor : Qt::ArrowCursor);
    auto color = [b, m, primary, outline](bool animated) {
        const bool hover = m->hovered();
        const QColor c = primary ? (hover ? theme::goldHi : theme::gold)
                         : outline ? (hover ? theme::field : theme::transparent)
                                   : (hover ? theme::fieldHi : theme::field);
        animate(b, "color", c, 110, QEasingCurve::Linear, animated);
    };
    color(false);
    QObject::connect(m, &QQuickMouseArea::hoveredChanged, b, [color] { color(true); });
    QObject::connect(m, &QQuickMouseArea::pressedChanged, b,
                     [b, m] { animate(b, "scale", m->isPressed() ? 0.97 : 1.0, 80); });
    QObject::connect(m, &QQuickMouseArea::clicked, b, [clicked] { clicked(); });
    navTarget(b, navId, [b, clicked] { if (b->isEnabled()) clicked(); });
    setNavEnabled(b, enabled);
    focusRing(b);
    return b;
}

// --- ToggleSwitch ---------------------------------------------------------------------------------------------------

QQuickItem *toggleSwitch(QQuickItem *parent, bool checked, const QString &navId, const std::function<void(bool)> &toggled)
{
    auto *t = item(parent);
    t->setImplicitWidth(52);
    t->setImplicitHeight(28);
    auto *track = rect(t, checked ? theme::gold : theme::field);
    fill(track, t);
    roundEnds(track);
    border(track, checked ? theme::gold : theme::line);
    auto *knob = rect(track, checked ? theme::ink : theme::muted);
    knob->setSize(QSizeF(22, 22));
    knob->setRadius(11);
    knob->setY(3);
    auto place = [knob, track, checked](bool animated) {
        animate(knob, "x", checked ? track->width() - knob->width() - 3 : 3.0, 140, QEasingCurve::OutCubic, animated);
    };
    place(false);
    QObject::connect(track, &QQuickItem::widthChanged, knob, [place] { place(true); });
    auto *m = mouseArea(t, false, Qt::PointingHandCursor);
    QObject::connect(m, &QQuickMouseArea::clicked, t, [toggled, checked] { toggled(!checked); });
    navTarget(t, navId, [toggled, checked] { toggled(!checked); });
    focusRing(t, 3, t->height() / 2);
    return t;
}

// --- ChoiceBar ------------------------------------------------------------------------------------------------------

QQuickRectangle *choiceBar(QQuickItem *parent, const QVariantList &options, const QString &value, bool active,
                           const QString &navId, const std::function<void(const QString &)> &picked)
{
    auto *bar = rect(parent, theme::field);
    bar->setImplicitHeight(36);
    roundEnds(bar);
    border(bar, theme::line);
    auto *r = row(bar, 0);
    r->setX(4);
    vcenter(r, bar);
    for (const QVariant &o : options) {
        const QString v = optionValue(o);
        const bool selected = v == value;
        auto *opt = rect(r);
        opt->setHeight(28);
        roundEnds(opt);
        auto *t = text(opt, optionLabel(o), !active ? theme::muted : (selected ? theme::ink : theme::text),
                       theme::fontSmall, selected ? sansSemi : sans);
        centerIn(t, opt);
        opt->setWidth(t->implicitWidth() + 26);
        QObject::connect(t, &QQuickItem::implicitWidthChanged, opt, [opt, t] { opt->setWidth(t->implicitWidth() + 26); });
        auto *m = mouseArea(opt, true, Qt::PointingHandCursor);
        if (!active)
            m->setEnabled(false);
        auto color = [opt, m, selected, active](bool animated) {
            const QColor c = selected ? (active ? theme::gold : theme::fieldHi)
                                      : (m->hovered() && active ? theme::fieldHi : theme::transparent);
            animate(opt, "color", c, 110, QEasingCurve::Linear, animated);
        };
        color(false);
        QObject::connect(m, &QQuickMouseArea::hoveredChanged, opt, [color] { color(true); });
        QObject::connect(m, &QQuickMouseArea::clicked, opt, [picked, v] { picked(v); });
        navTarget(opt, navId + "=" + v, [picked, v] { picked(v); });
        setNavEnabled(opt, active);
        focusRing(opt, 1);
    }
    bar->setImplicitWidth(r->implicitWidth() + 8);
    QObject::connect(r, &QQuickItem::implicitWidthChanged, bar, [bar, r] { bar->setImplicitWidth(r->implicitWidth() + 8); });
    return bar;
}

// --- SliderBar ------------------------------------------------------------------------------------------------------

// GitHub #195: whole numbers from lo to hi. The knob follows the mouse along the track and the value goes to the
// launcher when it is let go; − and + (controller / keyboard focus) step by one.
QQuickItem *sliderBar(QQuickItem *parent, int value, int lo, int hi, const QString &unit, const QString &navId,
                      const std::function<void(int)> &changed)
{
    if (hi <= lo)
        hi = lo + 1;
    value = std::clamp(value, lo, hi);
    auto *r = row(parent, 10);
    auto step = [changed, value, lo, hi](int by) {
        const int next = std::clamp(value + by, lo, hi);
        if (next != value)
            changed(next);
    };
    pillButton(r, QStringLiteral("−"), "secondary", false, navId + "=-", [step] { step(-1); });
    auto *track = item(r);
    track->setImplicitWidth(200);
    track->setImplicitHeight(34);
    auto *rail = rect(track, theme::field);
    rail->setHeight(6);
    rail->setRadius(3);
    border(rail, theme::line);
    auto *filled = rect(rail, theme::gold);
    filled->setHeight(6);
    filled->setRadius(3);
    auto *knob = rect(track, theme::gold);
    knob->setSize(QSizeF(18, 18));
    knob->setRadius(9);
    auto *shown = text(r, QString::number(value) + unit, theme::text, theme::fontBody, sansSemi);
    shown->setWidth(44);
    auto place = [track, rail, filled, knob, shown, lo, hi, unit](int v) {
        const qreal w = track->width() - knob->width();
        const qreal x = w * (v - lo) / qreal(hi - lo);
        rail->setX(knob->width() / 2);
        rail->setWidth(w);
        rail->setY((track->height() - rail->height()) / 2);
        filled->setWidth(x);
        knob->setX(x);
        knob->setY((track->height() - knob->height()) / 2);
        shown->setText(QString::number(v) + unit);
    };
    vcenter(shown, r);
    place(value);
    QObject::connect(track, &QQuickItem::widthChanged, knob, [place, value] { place(value); });
    auto *m = mouseArea(track, true, Qt::PointingHandCursor);
    auto at = [track, knob, m, lo, hi]() {
        const qreal w = track->width() - knob->width();
        const qreal part = w > 0 ? (m->mouseX() - knob->width() / 2) / w : 0;
        return std::clamp(lo + int(jsRound(part * (hi - lo))), lo, hi);
    };
    QObject::connect(m, &QQuickMouseArea::positionChanged, knob, [m, at, place] { if (m->isPressed()) place(at()); });
    QObject::connect(m, &QQuickMouseArea::pressedChanged, knob, [m, at, place, changed, value] {
        const int v = at();
        place(v);
        if (!m->isPressed() && v != value)
            changed(v);
    });
    pillButton(r, QStringLiteral("+"), "secondary", false, navId + "=+", [step] { step(1); });
    return r;
}

// --- DropdownBox ----------------------------------------------------------------------------------------------------

namespace {

// the open list's flickable: the keys go to the navigation
class KeyFlickable : public QQuickFlickable {
public:
    using QQuickFlickable::QQuickFlickable;
protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        event->setAccepted(context().navigator->key(event->key(), int(event->modifiers())));
    }
};

class Dropdown : public QObject, public NavList {
public:
    Dropdown(QQuickRectangle *box, const QVariantList &options, const QString &value,
             const std::function<void(const QString &)> &picked)
        : QObject(box), m_box(box), m_options(options), m_value(value), m_picked(picked) {}
    ~Dropdown() override { close(false); }   // its box is going: only the list goes too

    bool isOpen() const { return m_popup; }
    QQuickItem *popup() const { return m_popup; }
    std::function<void()> changed;   // open / closed: the box's colours

    void open()
    {
        if (m_popup || !context().overlay)
            return;
        QQuickItem *overlay = context().overlay;
        m_popup = item(overlay);
        auto *bg = rect(m_popup, theme::panel);
        fill(bg, m_popup);
        bg->setRadius(theme::radiusField);
        border(bg, theme::line);
        m_list = new KeyFlickable(m_popup);
        m_list->setPosition(QPointF(6, 6));
        m_list->setClip(true);
        auto *col = column(m_list->contentItem(), 0);
        Navigator *nav = context().navigator;
        for (int i = 0; i < m_options.size(); ++i) {
            const QString v = optionValue(m_options.at(i));
            const bool selected = v == m_value;
            auto *line = rect(col, theme::transparent);
            line->setHeight(30);
            line->setRadius(8);
            auto *t = text(line, (selected ? QStringLiteral("✓  ") : QStringLiteral("     ")) + optionLabel(m_options.at(i)),
                           theme::text, theme::fontSmall);
            t->setX(10);
            vcenter(t, line);
            auto *m = mouseArea(line, true);
            auto lit = [this, line, t, m, nav, selected, i] {
                const bool on = m->hovered() || (nav->shown() && i == m_index);
                line->setColor(on ? theme::gold : (selected ? theme::fieldHi : theme::transparent));
                t->setColor(on ? theme::ink : theme::text);
            };
            lit();
            QObject::connect(m, &QQuickMouseArea::hoveredChanged, line, lit);
            QObject::connect(nav, &Navigator::shownChanged, line, lit);
            m_lit.push_back(lit);
            QObject::connect(m, &QQuickMouseArea::clicked, line, [this, v] { choose(v); });
            m_lines.push_back(line);
        }
        const qreal contentHeight = 30.0 * m_options.size();
        m_list->setContentHeight(contentHeight);
        m_popup->setHeight(std::min<qreal>(320, contentHeight + 12));
        auto width = [this, col] {
            if (!m_popup)   // closed, its items deleted a moment later: the box can still change its width before that
                return;
            m_popup->setWidth(m_box->width());
            m_list->setSize(QSizeF(m_popup->width() - 12, m_popup->height() - 12));
            m_list->setContentWidth(m_list->width());
            col->setWidth(m_list->width());
            for (QQuickItem *line : m_lines)
                line->setWidth(m_list->width());
        };
        width();
        QObject::connect(m_box, &QQuickItem::widthChanged, m_popup, width);
        // it stays under its box when the page scrolls or the window resizes
        place();
        for (QQuickItem *p = m_box; p; p = p->parentItem()) {
            QObject::connect(p, &QQuickItem::xChanged, m_popup, [this] { place(); });
            QObject::connect(p, &QQuickItem::yChanged, m_popup, [this] { place(); });
        }
        m_list->forceActiveFocus();
        current() = this;
        if (changed)
            changed();
        nav->listOpened(m_box, this);
    }
    void close() override { close(true); }
    void close(bool notify)
    {
        if (!m_popup)
            return;
        QQuickItem *p = m_popup;
        m_popup = nullptr;
        m_list = nullptr;
        m_lines.clear();
        m_lit.clear();
        p->setParentItem(nullptr);
        p->deleteLater();
        if (current() == this)
            current() = nullptr;
        if (notify && changed)
            changed();
        if (context().navigator)
            context().navigator->listClosed(m_box);
    }
    // the open list, when a press lands outside it (the press goes on to what lies under it)
    static void closeOutside(QPointF scene)
    {
        Dropdown *d = current();
        if (d && d->m_popup) {
            const QRectF r(d->m_popup->mapToScene(QPointF(0, 0)), d->m_popup->size());
            if (!r.contains(scene))
                d->close();
        }
    }

    int count() const override { return int(m_options.size()); }
    int chosen() const override
    {
        for (int i = 0; i < m_options.size(); ++i)
            if (optionValue(m_options.at(i)) == m_value)
                return i;
        return -1;
    }
    int index() const override { return m_index; }
    void setIndex(int index) override
    {
        m_index = index;
        for (const auto &lit : m_lit)
            lit();
    }
    void pick(int index) override { choose(optionValue(m_options.value(index))); }
    void show(int index) override   // ListView.positionViewAtIndex(index, ListView.Contain)
    {
        if (!m_list || index < 0)
            return;
        const qreal top = 30.0 * index, bottom = top + 30, y = m_list->contentY(), h = m_list->height();
        if (top < y)
            m_list->setContentY(top);
        else if (bottom > y + h)
            m_list->setContentY(bottom - h);
    }

private:
    static Dropdown *&current()
    {
        static Dropdown *open = nullptr;
        return open;
    }
    void place()
    {
        if (m_popup)
            m_popup->setPosition(m_box->mapToItem(m_popup->parentItem(), QPointF(0, m_box->height() + 4)));
    }
    void choose(const QString &v)
    {
        close();
        m_picked(v);
    }

    QQuickRectangle *m_box;
    QVariantList m_options;
    QString m_value;
    std::function<void(const QString &)> m_picked;
    QPointer<QQuickItem> m_popup;
    QQuickFlickable *m_list = nullptr;
    std::vector<QQuickItem *> m_lines;
    std::vector<std::function<void()>> m_lit;
    int m_index = -1;
};

} // namespace

void closePopupOutside(QPointF scene)
{
    Dropdown::closeOutside(scene);
}

QQuickRectangle *dropdownBox(QQuickItem *parent, const QVariantList &options, const QString &value, const QString &label,
                             const QString &navId, const std::function<void(const QString &)> &picked)
{
    auto *box = rect(parent, theme::field);
    box->setImplicitHeight(36);
    box->setRadius(theme::radiusField);
    border(box, theme::line);
    QString longest;   // sizes the box for the longest choice
    for (const QVariant &o : options)
        if (optionLabel(o).size() > longest.size())
            longest = optionLabel(o);
    auto *widest = text(box, longest, Qt::black, theme::fontSmall);
    widest->setVisible(false);
    auto *shown = text(box, label, theme::text, theme::fontSmall);
    auto *chevron = new QQuickText(box);
    left(shown, box, QQuickAnchors::LeftAnchor, 14);
    right(shown, chevron, QQuickAnchors::LeftAnchor, 8);
    vcenter(shown, box);
    shown->setElideMode(QQuickText::ElideRight);
    chevron->setColor(theme::gold);
    chevron->setFont(font(chevron->font(), 14));
    chevron->setText(QStringLiteral("▾"));
    right(chevron, box, QQuickAnchors::RightAnchor, 14);
    vcenter(chevron, box);
    box->setImplicitWidth(std::max<qreal>(180, widest->implicitWidth() + 56));
    auto *m = mouseArea(box, true, Qt::PointingHandCursor);
    auto *d = new Dropdown(box, options, value, picked);
    d->changed = [box, m, d] {
        box->setColor(m->hovered() || d->isOpen() ? theme::fieldHi : theme::field);
        box->border()->setColor(d->isOpen() ? theme::gold : theme::line);
    };
    QObject::connect(m, &QQuickMouseArea::hoveredChanged, box, d->changed);
    QObject::connect(m, &QQuickMouseArea::clicked, box, [d] { d->open(); });
    box->setProperty("navCount", int(options.size()));
    navTarget(box, navId, [d] { d->open(); });
    focusRing(box);
    return box;
}

// --- ChipButton -----------------------------------------------------------------------------------------------------

QQuickRectangle *chipButton(QQuickItem *parent, const QString &label, bool checked, const QString &navId,
                            const std::function<void(bool)> &toggled)
{
    auto *chip = rect(parent);
    chip->setImplicitHeight(30);
    roundEnds(chip);
    border(chip, checked ? theme::gold : theme::line);
    auto *t = text(chip, label, checked ? theme::ink : theme::muted, theme::fontSmall);
    centerIn(t, chip);
    chip->setImplicitWidth(t->implicitWidth() + 26);
    QObject::connect(t, &QQuickItem::implicitWidthChanged, chip, [chip, t] { chip->setImplicitWidth(t->implicitWidth() + 26); });
    auto *m = mouseArea(chip, true, Qt::PointingHandCursor);
    auto color = [chip, m, checked](bool animated) {
        animate(chip, "color", checked ? theme::gold : (m->hovered() ? theme::fieldHi : theme::field), 110,
                QEasingCurve::Linear, animated);
    };
    color(false);
    QObject::connect(m, &QQuickMouseArea::hoveredChanged, chip, [color] { color(true); });
    QObject::connect(m, &QQuickMouseArea::clicked, chip, [toggled, checked] { toggled(!checked); });
    navTarget(chip, navId, [toggled, checked] { toggled(!checked); });
    focusRing(chip);
    return chip;
}

// --- InputField -----------------------------------------------------------------------------------------------------

QQuickRectangle *inputField(QQuickItem *parent, const QString &value, bool secret, const QString &navId,
                            const QString &buttonText, const InputHandlers &on)
{
    auto *field = rect(parent, theme::field);
    field->setImplicitWidth(240);
    field->setImplicitHeight(36);
    field->setRadius(theme::radiusField);
    border(field, theme::line);
    auto *input = new QQuickTextInput(field);
    fill(input, field);
    anchors(input)->setLeftMargin(12);
    anchors(input)->setRightMargin(12);
    input->setVAlign(QQuickTextInput::AlignVCenter);
    input->setColor(theme::text);
    input->setSelectionColor(theme::gold);
    input->setSelectedTextColor(theme::ink);
    input->setFont(font(input->font(), theme::fontBody));
    if (secret)
        input->setEchoMode(QQuickTextInput::Password);
    input->setClip(true);
    // The launcher's value while the box is not typed in. The box keeps what was typed for the next time it is typed
    // in (and starts empty the first time), as the window always did.
    auto typed = std::make_shared<QString>();
    input->setText(value);
    auto editing = std::make_shared<bool>(false);
    QObject::connect(input, &QQuickItem::activeFocusChanged, field, [field, input, value, typed, editing, on](bool focus) {
        field->border()->setColor(focus ? theme::gold : theme::line);
        if (focus) {
            input->setText(*typed);
        } else {
            *typed = input->text();
            input->setText(value);
        }
        if (*editing != focus) {
            *editing = focus;
            if (on.editing)
                on.editing(focus);
        }
    });
    QObject::connect(field, &QObject::destroyed, [editing, on] {
        if (*editing && on.editing)
            on.editing(false);
    });
    QObject::connect(input, &QQuickTextInput::textEdited, field, [input, on] {
        if (on.edited)
            on.edited(input->text());
    });
    // Enter: the action, then the box lets the focus go so the page shows what it did
    QObject::connect(input, &QQuickTextInput::accepted, field, [input, on] {
        if (on.submitted)
            on.submitted();
        input->setFocus(false);
    });
    if (!buttonText.isEmpty()) {
        auto *inner = pillButton(field, buttonText, "primary", false, navId + ":button", [input, on] {
            if (on.buttonClicked)
                on.buttonClicked();
            input->setFocus(false);
        });
        right(inner, field, QQuickAnchors::RightAnchor, 5);
        vcenter(inner, field);
        inner->setHeight(field->height() - 10);
        QObject::connect(field, &QQuickItem::heightChanged, inner, [inner, field] { inner->setHeight(field->height() - 10); });
        anchors(input)->setRightMargin(inner->width() + 18);
        QObject::connect(inner, &QQuickItem::widthChanged, input, [input, inner] { anchors(input)->setRightMargin(inner->width() + 18); });
    }
    navTarget(field, navId, [input] { input->forceActiveFocus(); });
    focusRing(field);
    return field;
}

// --- LogView --------------------------------------------------------------------------------------------------------

QQuickRectangle *logView(QQuickItem *parent, const QString &s)
{
    auto *log = rect(parent, QColor("#101013"));
    log->setImplicitHeight(170);
    log->setRadius(theme::radiusField);
    border(log, theme::line);
    log->setClip(true);
    auto *flick = new QQuickFlickable(log);
    fill(flick, log, 10);
    flick->setBoundsBehavior(QQuickFlickable::StopAtBounds);
    new ScrollBar(flick, flick, 8, false);
    auto *body = text(flick->contentItem(), s, theme::muted, 11, QStringLiteral("Consolas"));
    body->setTextFormat(QQuickText::PlainText);
    auto size = [flick, body] {
        flick->setContentWidth(body->implicitWidth());
        flick->setContentHeight(body->implicitHeight());
    };
    QObject::connect(flick, &QQuickFlickable::contentHeightChanged, flick,
                     [flick] { flick->setContentY(std::max<qreal>(0, flick->contentHeight() - flick->height())); });
    size();
    QObject::connect(body, &QQuickItem::implicitWidthChanged, flick, size);
    QObject::connect(body, &QQuickItem::implicitHeightChanged, flick, size);
    return log;
}

// --- ProgressLine ---------------------------------------------------------------------------------------------------

namespace {
// what the bars with a key show, by key, and which bar is the newest of its key (a rebuilt page's old bar lives on
// until the event loop deletes it; only the newest one notes where its key's bar is)
struct ShownBar {
    qreal shown = 0;
    const ProgressLine *owner = nullptr;
};
QHash<QString, ShownBar> &shownBars()
{
    static auto *bars = new QHash<QString, ShownBar>();   // never destroyed: a bar may still go after static destruction
    return *bars;
}
} // namespace

ProgressLine::ProgressLine(QQuickItem *parent, qreal value, const QColor &track, const QColor &fillColor, const QString &key)
    : QQuickRectangle(parent), m_key(key)
{
    setColor(track);
    setImplicitHeight(8);
    roundEnds(this);
    m_fill = rect(this, fillColor);
    m_grow = new QVariantAnimation(this);
    m_grow->setDuration(200);
    m_grow->setEasingCurve(QEasingCurve::Linear);
    QObject::connect(m_grow, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) { show(v.toReal()); });
    qreal from = value;   // the first bar of its key: its value at once
    if (!m_key.isEmpty()) {
        auto it = shownBars().find(m_key);
        if (it != shownBars().end())
            from = it->shown;   // the page was rebuilt: on from where the bar of before was
        else
            it = shownBars().insert(m_key, ShownBar());
        it->owner = this;
    }
    show(from);
    setValue(value);
    // a size change (the layout placing the bar) keeps the share shown, and a running growth goes on
    QObject::connect(this, &QQuickItem::widthChanged, m_fill, [this] { show(m_shown); });
    QObject::connect(this, &QQuickItem::heightChanged, m_fill, [this] { show(m_shown); });
}

ProgressLine::~ProgressLine()
{
    if (m_key.isEmpty())
        return;
    auto it = shownBars().find(m_key);
    if (it != shownBars().end() && it->owner == this)
        it->owner = nullptr;   // what it showed stays for the next bar of its key
}

void ProgressLine::setValue(qreal value)
{
    value = std::clamp<qreal>(value, 0, 1);
    if (value == m_value)
        return;
    m_value = value;
    m_grow->stop();
    if (value <= m_shown) {   // the same or lower (a new run starts): at once
        show(value);
        return;
    }
    m_grow->setStartValue(m_shown);
    m_grow->setEndValue(value);
    m_grow->start();
}

void ProgressLine::show(qreal shown)
{
    m_shown = shown;
    if (!m_key.isEmpty()) {
        ShownBar &bar = shownBars()[m_key];
        if (bar.owner == this)
            bar.shown = shown;
    }
    m_fill->setWidth(std::max<qreal>(shown > 0 ? height() : 0, width() * shown));
    m_fill->setHeight(height());
    m_fill->setRadius(radius());
}

// --- PresetCard -----------------------------------------------------------------------------------------------------

QQuickRectangle *presetCard(QQuickItem *parent, const QVariantMap &node)
{
    const bool selected = has(node, "selected"), click = has(node, "click");
    const QString id = str(node, "id");
    auto *card = rect(parent);
    card->setImplicitWidth(340);
    card->setRadius(theme::radiusCard);
    auto *col = column(card, 6);
    col->setPosition(QPointF(20, 16));
    col->setWidth(card->width() - 40);
    QObject::connect(card, &QQuickItem::widthChanged, col, [card, col] { col->setWidth(card->width() - 40); });
    for (const QVariant &v : node.value("texts").toList()) {
        const QVariantMap m = v.toMap();
        const bool serif = has(m, "serif"), bold = has(m, "bold");
        auto *t = new QQuickText(col);
        t->setWidth(col->width());
        QObject::connect(col, &QQuickItem::widthChanged, t, [t, col] { t->setWidth(col->width()); });
        t->setText(str(m, "text"));
        t->setWrapMode(QQuickText::Wrap);
        QColor c;
        if (m.contains("fg") && theme::mapColor(str(m, "fg"), &c))
            t->setColor(c);
        t->setFont(font(t->font(), int(jsRound((truthy(m.value("size")) ? m.value("size").toDouble() : 9) * 1.333)),
                        serif ? theme::serif : (bold ? sansSemi : sans), serif && bold));
    }
    card->setImplicitHeight(col->implicitHeight() + 32);
    QObject::connect(col, &QQuickItem::implicitHeightChanged, card, [card, col] { card->setImplicitHeight(col->implicitHeight() + 32); });
    auto *m = mouseArea(card, true, Qt::PointingHandCursor);
    if (!click)
        m->setEnabled(false);
    auto look = [card, m, selected](bool animated) {
        const bool hover = m->hovered();
        animate(card, "color", selected ? QColor("#1c1a17") : (hover ? theme::fieldHi : theme::card), 110,
                QEasingCurve::Linear, animated);
        card->border()->setColor(selected ? theme::gold : (hover ? theme::line : theme::cardLine));
        card->border()->setWidth(selected ? 2 : 1);
    };
    look(false);
    QObject::connect(m, &QQuickMouseArea::hoveredChanged, card, [look] { look(true); });
    Backend *backend = context().backend;
    QObject::connect(m, &QQuickMouseArea::clicked, card, [backend, id] { backend->act(id, "click"); });
    const bool dclick = has(node, "dclick");
    QObject::connect(m, &QQuickMouseArea::doubleClicked, card, [backend, id, dclick] {
        if (dclick)
            backend->act(id, "dclick");
    });
    navTarget(card, id, [backend, id] { backend->act(id, "click"); });
    setNavEnabled(card, click);
    focusRing(card);
    return card;
}

// --- PadIcon --------------------------------------------------------------------------------------------------------

namespace {

// Canvas-style drawing (as the window's QML Canvas drew it): paths, fills and strokes with a line width
struct Pen2D {
    QPainter *p;
    qreal lineWidth = 1;
    QColor fillStyle = Qt::black, strokeStyle = Qt::black;
    QPainterPath path;

    void beginPath() { path = QPainterPath(); }
    QPen pen() const
    {
        QPen pen(strokeStyle, lineWidth, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin);
        pen.setMiterLimit(10);
        return pen;
    }
    void fill() { path.setFillRule(Qt::WindingFill); p->fillPath(path, fillStyle); }
    void stroke() { p->strokePath(path, pen()); }
    void filled(const QColor &c) { fillStyle = c; fill(); }
    void outlined(const QColor &c) { strokeStyle = c; stroke(); }
    void fillRect(qreal x, qreal y, qreal w, qreal h) { p->fillRect(QRectF(x, y, w, h), fillStyle); }
    void strokeRect(qreal x, qreal y, qreal w, qreal h)
    {
        QPainterPath r;
        r.addRect(x, y, w, h);
        p->strokePath(r, pen());
    }
    // a rounded rectangle from corner to corner, its corners as arcs
    void roundRect(qreal x0, qreal y0, qreal x1, qreal y1, qreal r)
    {
        beginPath();
        path.moveTo(x0 + r, y0);
        path.lineTo(x1 - r, y0);
        path.arcTo(QRectF(x1 - 2 * r, y0, 2 * r, 2 * r), 90, -90);
        path.lineTo(x1, y1 - r);
        path.arcTo(QRectF(x1 - 2 * r, y1 - 2 * r, 2 * r, 2 * r), 0, -90);
        path.lineTo(x0 + r, y1);
        path.arcTo(QRectF(x0, y1 - 2 * r, 2 * r, 2 * r), 270, -90);
        path.lineTo(x0, y0 + r);
        path.arcTo(QRectF(x0, y0, 2 * r, 2 * r), 180, -90);
        path.closeSubpath();
    }
    void ellipse(qreal x0, qreal y0, qreal x1, qreal y1)
    {
        beginPath();
        path.addEllipse(QRectF(x0, y0, x1 - x0, y1 - y0));
        path.closeSubpath();
    }
    // centred text, its middle at (x, y), bold Segoe UI of the given pixel size
    void text(const QString &t, const QColor &color, int pixelSize, qreal x, qreal y)
    {
        QFont f;
        f.setPixelSize(pixelSize);
        f.setWeight(QFont::Bold);
        f.setFamily(QStringLiteral("Segoe UI"));
        const QFontMetrics metrics(f);
        const int yoffset = (metrics.ascent() >> 1) + metrics.height() - metrics.ascent();
        const int xoffset = metrics.horizontalAdvance(t) / 2;
        QPainterPath glyphs;
        glyphs.addText(x - xoffset, y - yoffset + metrics.ascent(), f, t);
        p->fillPath(glyphs, color);
    }
};

void paintButton(QPainter *painter, qreal W, qreal H, const QString &b, const QString &label, bool ps)
{
    Pen2D c{painter};
    const qreal line = std::max<qreal>(1, H / 12);
    const QColor body("#202022"), rim("#969696"), ink("#f0f0f0");
    c.lineWidth = line;
    auto text = [&](const QString &t, const QColor &color, double factor, qreal dy = 0) {
        c.text(t, color, int(std::max<double>(4, jsRound(H * factor))), W / 2, H / 2 + dy);
    };
    if (b == "a" || b == "b" || b == "x" || b == "y") {
        c.ellipse(line, line, W - line, H - line);
        c.filled(body);
        c.outlined(rim);
        if (ps) {
            const QColor color(b == "a" ? "#7c9cff" : b == "b" ? "#ff6666" : b == "x" ? "#f08cd2" : "#40d6a0");
            const qreal m = W / 2, r = H * 0.22;
            c.lineWidth = std::max<qreal>(1, H * 0.08);
            c.strokeStyle = color;
            c.beginPath();
            if (b == "a") {
                c.path.moveTo(m - r, m - r);
                c.path.lineTo(m + r, m + r);
                c.path.moveTo(m - r, m + r);
                c.path.lineTo(m + r, m - r);
            } else if (b == "b") {
                c.path.addEllipse(QRectF(m - r, m - r, 2 * r, 2 * r));
            } else if (b == "x") {
                c.path.addRect(m - r * 0.85, m - r * 0.85, r * 1.7, r * 1.7);
            } else {
                c.path.moveTo(m, m - r * 1.05);
                c.path.lineTo(m - r * 1.1, m + r * 0.75);
                c.path.lineTo(m + r * 1.1, m + r * 0.75);
                c.path.closeSubpath();
            }
            c.stroke();
        } else {
            text(b.toUpper(), QColor(b == "a" ? "#6cc24a" : b == "b" ? "#e5473b" : b == "x" ? "#3f8ee6" : "#f4c430"), 0.6);
        }
    } else if (b == "leftshoulder" || b == "rightshoulder") {
        c.roundRect(line, H * 0.14, W - line, H * 0.86, H * 0.3);
        c.filled(body);
        c.outlined(rim);
        text(label, ink, 0.46);
    } else if (b == "lefttrigger" || b == "righttrigger") {
        c.roundRect(line, line, W - line, H - line, H * 0.32);
        c.filled(body);
        c.outlined(rim);
        c.fillStyle = body;
        c.fillRect(line * 2, H * 0.55, W - line * 4, H * 0.45 - line * 2);
        text(label, ink, 0.44);
    } else if (b == "leftstick" || b == "rightstick" || b == "lstick" || b == "rstick") {
        c.ellipse(line, line, W - line, H - line);
        c.filled(body);
        c.outlined(rim);
        if (b == "lstick" || b == "rstick") {
            c.ellipse(H * 0.24, H * 0.24, H * 0.76, H * 0.76);
            c.outlined(rim);
            text(b == "lstick" ? "L" : "R", ink, 0.38);
        } else {
            text(label, ink, 0.4);
        }
    } else if (b.startsWith("dp")) {
        const qreal a1 = H * 0.31, b1 = H * 0.69;
        c.beginPath();
        c.path.addRect(a1, line, b1 - a1, H - 2 * line);
        c.filled(body);
        c.outlined(rim);
        c.beginPath();
        c.path.addRect(line, a1, H - 2 * line, b1 - a1);
        c.filled(body);
        c.outlined(rim);
        c.fillStyle = body;
        c.fillRect(a1 + line, a1, b1 - a1 - 2 * line, b1 - a1);
        c.fillRect(a1, a1 + line, b1 - a1, b1 - a1 - 2 * line);
        qreal arm[4];
        bool has = true;
        if (b == "dpup") { arm[0] = a1; arm[1] = line; arm[2] = b1; arm[3] = a1 + line; }
        else if (b == "dpdown") { arm[0] = a1; arm[1] = b1 - line; arm[2] = b1; arm[3] = H - line; }
        else if (b == "dpleft") { arm[0] = line; arm[1] = a1; arm[2] = a1 + line; arm[3] = b1; }
        else if (b == "dpright") { arm[0] = b1 - line; arm[1] = a1; arm[2] = H - line; arm[3] = b1; }
        else has = false;
        if (has) {
            c.fillStyle = QColor("#fac85a");
            c.fillRect(arm[0] + line, arm[1] + line, arm[2] - arm[0] - 2 * line, arm[3] - arm[1] - 2 * line);
        }
    } else if (b == "start" || b == "back") {
        c.ellipse(H * 0.1, H * 0.1, H * 0.9, H * 0.9);
        c.filled(body);
        c.outlined(rim);
        const qreal m = H / 2;
        c.strokeStyle = ink;
        c.lineWidth = line;
        if (b == "start") {
            c.beginPath();
            for (int k : {-1, 0, 1}) {
                const qreal y = m + k * H * 0.13;
                c.path.moveTo(m - H * 0.17, y);
                c.path.lineTo(m + H * 0.17, y);
            }
            c.stroke();
        } else if (ps) {
            c.beginPath();
            c.path.moveTo(m, m - H * 0.18);
            c.path.lineTo(m, m + H * 0.16);
            c.path.moveTo(m - H * 0.12, m - H * 0.06);
            c.path.lineTo(m, m - H * 0.18);
            c.path.lineTo(m + H * 0.12, m - H * 0.06);
            c.stroke();
        } else {
            c.strokeRect(m - H * 0.17, m - H * 0.15, H * 0.22, H * 0.2);
            c.fillStyle = ink;
            c.fillRect(m - H * 0.05, m - H * 0.03, H * 0.22, H * 0.2);
        }
    } else {
        c.roundRect(line, H * 0.14, W - line, H * 0.86, H * 0.25);
        c.filled(body);
        c.outlined(rim);
        text(label, ink, 0.4);
    }
}

} // namespace

PaintedItem::PaintedItem(QQuickItem *parent, std::function<void(QPainter *, qreal, qreal)> paint)
    : QQuickPaintedItem(parent), m_paint(std::move(paint))
{
}

void PaintedItem::paint(QPainter *painter)
{
    // as a Canvas paints: antialiasing as the item's, smooth picture scaling
    painter->setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing, antialiasing());
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    m_paint(painter, width(), height());
}

QQuickItem *padIcon(QQuickItem *parent, const QVariantMap &pad, qreal size)
{
    auto *icon = row(parent, 0);
    const bool ps = str(pad, "style") == "playstation";
    const QVariantList buttons = pad.value("buttons").toList(), labels = pad.value("labels").toList();
    for (int i = 0; i < buttons.size(); ++i) {
        const QString b = buttons.at(i).toString();
        QString label = labels.value(i).toString();
        if (label.isEmpty())
            label = b;
        double factor;
        static const QStringList ones = {"a", "b", "x", "y", "leftstick", "rightstick", "lstick", "rstick", "start", "back"};
        if (ones.contains(b) || b.startsWith("dp"))
            factor = 1.0;
        else if (b == "leftshoulder" || b == "rightshoulder")
            factor = 1.55;
        else if (b == "lefttrigger" || b == "righttrigger")
            factor = 1.25;
        else
            factor = std::max(1.0, 0.36 * label.size());
        auto *pair = row(icon, 0);
        auto *glyph = new PaintedItem(pair, [b, label, ps](QPainter *p, qreal w, qreal h) { paintButton(p, w, h, b, label, ps); });
        glyph->setAntialiasing(true);
        glyph->setSize(QSizeF(jsRound(size * factor), size));
        if (i + 1 < buttons.size()) {   // a plus between the buttons of a combination
            auto *plus = new PaintedItem(pair, [size](QPainter *p, qreal w, qreal h) {
                const qreal r = std::max<qreal>(2, size / 6), m = w / 2, y = h / 2;
                QPainterPath path;
                path.moveTo(m - r, y);
                path.lineTo(m + r, y);
                path.moveTo(m, y - r);
                path.lineTo(m, y + r);
                QPen pen(QColor("#f0f0f0"), std::max<qreal>(1, size / 12), Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin);
                pen.setMiterLimit(10);
                p->strokePath(path, pen);
            });
            plus->setSize(QSizeF(jsRound(size / 2), size));
        }
    }
    return icon;
}

// --- ScrollBar ------------------------------------------------------------------------------------------------------

ScrollBar::ScrollBar(QQuickItem *parent, QQuickFlickable *flickable, qreal width, bool custom)
    : QQuickItem(parent), m_flick(flickable), m_custom(custom)
{
    setWidth(width);
    setAcceptedMouseButtons(Qt::LeftButton);
    setAcceptHoverEvents(true);
    m_handle = rect(this, custom ? theme::line : QColor("#bdbdbd"));   // Basic style: the palette's mid colour
    if (!custom)
        m_handle->setOpacity(0);
    auto refresh = [this] { this->refresh(); };
    connect(m_flick, &QQuickFlickable::contentYChanged, this, refresh);
    connect(m_flick, &QQuickFlickable::contentHeightChanged, this, refresh);
    connect(m_flick, &QQuickItem::heightChanged, this, refresh);
    connect(m_flick, &QQuickItem::widthChanged, this, refresh);
    connect(m_flick, &QQuickFlickable::movingVerticallyChanged, this, [this] { setActive(); });
    refresh();
}

void ScrollBar::place(qreal x, qreal y, qreal height)
{
    m_placed = true;
    setPosition(QPointF(x, y));
    setHeight(height);
    refresh();
}

void ScrollBar::refresh()
{
    if (!m_placed) {   // the attached scroll bar: along the Flickable's right edge
        setX(m_flick->width() - width());
        setHeight(m_flick->height());
    }
    const qreal view = m_flick->height(), extent = std::max<qreal>(0, m_flick->contentHeight() - view), bounds = extent + view;
    m_size = bounds > 0 ? view / bounds : 0;
    m_position = bounds > 0 ? m_flick->contentY() / bounds : 0;
    if (m_custom)
        setVisible(m_flick->contentHeight() > view);
    // Qt Quick Controls' visual area: the handle never smaller than minimumSize (width / height)
    const qreal minimum = height() > 0 ? width() / height() : 0;
    qreal pos = m_position;
    if (minimum > m_size && m_size != 1.0)
        pos = m_position / (1.0 - m_size) * (1.0 - minimum);
    const qreal maximum = std::max<qreal>(0.0, 1.0 - pos);
    const qreal size = std::max(minimum, std::min(std::max(m_size, minimum) + std::min<qreal>(0, pos), maximum));
    pos = std::max<qreal>(0, std::min(pos, std::max<qreal>(0, 1.0 - size)));
    const qreal avail = height() - 4;
    m_handle->setPosition(QPointF(2, 2 + pos * avail));
    m_handle->setSize(QSizeF(width() - 4, size * avail));
    m_handle->setRadius(m_custom ? 3 : m_handle->width() / 2);
    if (!m_custom && m_active)
        setActive();
}

void ScrollBar::setActive()
{
    const bool active = m_flick->isMovingVertically() || m_pressed || m_hovered;
    if (m_custom) {
        m_handle->setColor(m_pressed ? theme::muted : theme::line);
        return;
    }
    m_handle->setColor(m_pressed ? QColor("#353637") : QColor("#bdbdbd"));   // the palette's dark / mid colours
    const bool shown = active && m_size < 1.0;
    if (shown) {
        delete m_fade;
        m_fade = nullptr;
        m_handle->setOpacity(0.75);
    } else if (m_active && !m_fade) {   // leaving "active": a pause, then it fades out
        auto *group = new QSequentialAnimationGroup(this);
        group->addAnimation(new QPauseAnimation(450, group));
        auto *fade = new QPropertyAnimation(m_handle, "opacity", group);
        fade->setDuration(200);
        fade->setEndValue(0.0);
        group->addAnimation(fade);
        connect(group, &QAbstractAnimation::finished, this, [this, group] {
            if (m_fade == group)
                m_fade = nullptr;
            group->deleteLater();
        });
        m_fade = group;
        group->start();
    }
    m_active = shown;
}

qreal ScrollBar::logical(qreal visual) const
{
    const qreal minimum = height() > 0 ? width() / height() : 0;
    if (minimum > m_size && minimum != 1.0)
        return visual * (1.0 - m_size) / (1.0 - minimum);
    return visual;
}

qreal ScrollBar::positionAt(qreal y) const
{
    return logical((y - 2) / (height() - 4));
}

void ScrollBar::scrollTo(qreal position)
{
    const qreal view = m_flick->height(), bounds = std::max<qreal>(0, m_flick->contentHeight() - view) + view;
    m_flick->setContentY(position * bounds);
}

void ScrollBar::mousePressEvent(QMouseEvent *event)
{
    const qreal minimum = height() > 0 ? width() / height() : 0;
    m_offset = positionAt(event->position().y()) - m_position;
    const qreal sz = std::max(m_size, logical(minimum));
    if (m_offset < 0 || m_offset > sz)
        m_offset = sz / 2;
    m_pressed = true;
    setKeepMouseGrab(true);
    setActive();
    event->accept();
}

void ScrollBar::mouseMoveEvent(QMouseEvent *event)
{
    scrollTo(std::max<qreal>(0.0, std::min<qreal>(positionAt(event->position().y()) - m_offset, 1.0 - m_size)));
}

void ScrollBar::mouseReleaseEvent(QMouseEvent *event)
{
    scrollTo(std::max<qreal>(0.0, std::min<qreal>(positionAt(event->position().y()) - m_offset, 1.0 - m_size)));
    m_offset = 0;
    m_pressed = false;
    setKeepMouseGrab(false);
    setActive();
}

void ScrollBar::hoverEnterEvent(QHoverEvent *)
{
    m_hovered = true;
    setActive();
}

void ScrollBar::hoverLeaveEvent(QHoverEvent *)
{
    m_hovered = false;
    setActive();
}

} // namespace ui
