#include "ui.h"

#include "navigator.h"
#include "theme.h"

#include <QPropertyAnimation>

#include <algorithm>
#include <cmath>

namespace ui {

Context &context()
{
    static Context c;
    return c;
}

QQuickItem *item(QQuickItem *parent)
{
    return new QQuickItem(parent);
}

QQuickRectangle *rect(QQuickItem *parent, const QColor &color)
{
    auto *r = new QQuickRectangle(parent);
    r->setColor(color);
    return r;
}

void border(QQuickRectangle *r, const QColor &color, qreal width)
{
    r->border()->setColor(color);
    if (width != 1)
        r->border()->setWidth(width);
}

QFont font(const QFont &base, int pixelSize, const QString &family, bool bold)
{
    QFont f = base;
    if (!family.isEmpty())
        f.setFamily(family);
    f.setPixelSize(pixelSize);
    if (bold && family != theme::serif)   // the title font has one weight; a made-up bold would smear its worn letters
        f.setBold(true);
    return f;
}

QQuickText *text(QQuickItem *parent, const QString &s, const QColor &color, int pixelSize, const QString &family,
                 bool bold)
{
    auto *t = new QQuickText(parent);
    t->setColor(color);
    t->setFont(font(t->font(), pixelSize, family, bold));
    t->setText(s);
    return t;
}

QQuickMouseArea *mouseArea(QQuickItem *parent, bool hover, Qt::CursorShape cursor)
{
    auto *m = new QQuickMouseArea(parent);
    fill(m, parent);
    if (hover)
        m->setHoverEnabled(true);
    if (cursor != Qt::ArrowCursor)
        m->setCursorShape(cursor);
    return m;
}

QQuickColumn *column(QQuickItem *parent, qreal spacing)
{
    auto *c = new QQuickColumn(parent);
    if (spacing)
        c->setSpacing(spacing);
    return c;
}

QQuickRow *row(QQuickItem *parent, qreal spacing)
{
    auto *r = new QQuickRow(parent);
    if (spacing)
        r->setSpacing(spacing);
    return r;
}

QQuickFlow *flow(QQuickItem *parent, qreal spacing)
{
    auto *f = new QQuickFlow(parent);
    if (spacing)
        f->setSpacing(spacing);
    return f;
}

QQuickAnchors *anchors(QQuickItem *item)
{
    return QQuickItemPrivate::get(item)->anchors();
}

void fill(QQuickItem *item, QQuickItem *target, qreal margins)
{
    QQuickAnchors *a = anchors(item);
    a->setFill(target);
    if (margins)
        a->setMargins(margins);
}

void centerIn(QQuickItem *item, QQuickItem *target)
{
    anchors(item)->setCenterIn(target);
}

void left(QQuickItem *item, QQuickItem *target, QQuickAnchors::Anchor line, qreal margin)
{
    QQuickAnchors *a = anchors(item);
    a->setLeft(QQuickAnchorLine(target, line));
    if (margin)
        a->setLeftMargin(margin);
}

void right(QQuickItem *item, QQuickItem *target, QQuickAnchors::Anchor line, qreal margin)
{
    QQuickAnchors *a = anchors(item);
    a->setRight(QQuickAnchorLine(target, line));
    if (margin)
        a->setRightMargin(margin);
}

void top(QQuickItem *item, QQuickItem *target, QQuickAnchors::Anchor line, qreal margin)
{
    QQuickAnchors *a = anchors(item);
    a->setTop(QQuickAnchorLine(target, line));
    if (margin)
        a->setTopMargin(margin);
}

void vcenter(QQuickItem *item, QQuickItem *target)
{
    anchors(item)->setVerticalCenter(QQuickAnchorLine(target, QQuickAnchors::VCenterAnchor));
}

void hcenter(QQuickItem *item, QQuickItem *target)
{
    anchors(item)->setHorizontalCenter(QQuickAnchorLine(target, QQuickAnchors::HCenterAnchor));
}

void animate(QObject *target, const char *property, const QVariant &to, int ms, QEasingCurve::Type curve, bool animated)
{
    auto *a = target->findChild<QPropertyAnimation *>(QLatin1String(property), Qt::FindDirectChildrenOnly);
    if (!animated) {
        if (a)
            a->stop();
        target->setProperty(property, to);
        return;
    }
    if (!a) {
        a = new QPropertyAnimation(target, property, target);
        a->setObjectName(QLatin1String(property));
        a->setDuration(ms);
        a->setEasingCurve(curve);
    }
    if (a->state() == QAbstractAnimation::Running) {
        if (a->endValue() == to)
            return;
        a->stop();
    } else if (target->property(property) == to) {
        return;
    }
    a->setStartValue(target->property(property));
    a->setEndValue(to);
    a->start();
}

NavHook *navTarget(QQuickItem *item, const QString &id, const std::function<void()> &activate,
                   const std::function<void()> &secondary)
{
    auto *hook = new NavHook;
    hook->setParent(item);
    hook->activate = activate;
    hook->secondary = secondary;
    item->setProperty("navTarget", true);
    item->setProperty("navId", id);
    return hook;
}

NavHook *navHook(const QQuickItem *item)
{
    return item ? item->findChild<NavHook *>(QString(), Qt::FindDirectChildrenOnly) : nullptr;
}

void setNavEnabled(QQuickItem *item, bool on)
{
    item->setProperty("navTarget", on);
}

QQuickRectangle *focusRing(QQuickItem *parent, qreal gap, qreal round)
{
    auto *ring = rect(parent, Qt::transparent);
    fill(ring, parent, -gap);
    auto *owner = qobject_cast<QQuickRectangle *>(parent);
    auto radius = [ring, owner, gap, round] {
        const qreal r = round >= 0 ? round : owner ? owner->radius() : 8;
        ring->setRadius(std::max<qreal>(0, r + gap));
    };
    radius();
    if (round < 0 && owner)
        QObject::connect(owner, &QQuickRectangle::radiusChanged, ring, radius);
    border(ring, theme::goldHi, 2);
    ring->setZ(100);
    Navigator *nav = context().navigator;
    auto shown = [ring, parent, nav] { ring->setVisible(nav->shown() && nav->current() == parent); };
    shown();
    QObject::connect(nav, &Navigator::shownChanged, ring, shown);
    QObject::connect(nav, &Navigator::currentChanged, ring, shown);
    return ring;
}

QString str(const QVariantMap &m, const char *key)
{
    return m.value(QLatin1String(key)).toString();
}

bool truthy(const QVariant &v)
{
    if (!v.isValid() || v.isNull())
        return false;
    switch (v.typeId()) {
    case QMetaType::Bool: return v.toBool();
    case QMetaType::QString: return !v.toString().isEmpty();
    case QMetaType::QVariantList: case QMetaType::QVariantMap: case QMetaType::QStringList: return true;
    case QMetaType::Int: case QMetaType::LongLong: case QMetaType::UInt: case QMetaType::ULongLong:
        return v.toLongLong() != 0;
    case QMetaType::Double: case QMetaType::Float: {
        const double d = v.toDouble();
        return d != 0 && !std::isnan(d);
    }
    default: return true;
    }
}

bool has(const QVariantMap &m, const char *key)
{
    return truthy(m.value(QLatin1String(key)));
}

int px(const QVariant &points)
{
    const double p = truthy(points) ? points.toDouble() : 9.0;
    return int(std::floor(p * 1.333 + 0.5));
}

} // namespace ui
