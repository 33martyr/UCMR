// ui.h - small helpers that build the window from Qt Quick's own items (rectangles, texts, mouse areas, positioners)
// in C++: the same items, anchors and animations a QML file would make, so the window renders as it always did.
#pragma once

#include <QColor>
#include <QEasingCurve>
#include <QFont>
#include <QPointer>
#include <QQuickItem>
#include <QString>
#include <QVariant>

#include <functional>

#include <QtQuick/private/qquickanchors_p.h>
#include <QtQuick/private/qquickanchors_p_p.h>
#include <QtQuick/private/qquickflickable_p.h>
#include <QtQuick/private/qquickitem_p.h>
#include <QtQuick/private/qquickmousearea_p.h>
#include <QtQuick/private/qquickpositioners_p.h>
#include <QtQuick/private/qquickrectangle_p.h>
#include <QtQuick/private/qquicktext_p.h>
#include <QtQuick/private/qquicktextinput_p.h>

class Backend;
class Navigator;

namespace ui {

// what every part of the window reaches: the launcher core's link and the controller / keyboard navigation
struct Context {
    Backend *backend = nullptr;
    Navigator *navigator = nullptr;
    QQuickItem *overlay = nullptr;   // the window's top layer: the open list of a dropdown
};
Context &context();

// --- items --------------------------------------------------------------------------------------------------------
QQuickItem *item(QQuickItem *parent);
QQuickRectangle *rect(QQuickItem *parent, const QColor &color = Qt::white);
void border(QQuickRectangle *r, const QColor &color, qreal width = 1);
// a text: pixel size, family (empty: the window's font), bold
QQuickText *text(QQuickItem *parent, const QString &s, const QColor &color, int pixelSize, const QString &family = {},
                 bool bold = false);
QFont font(const QFont &base, int pixelSize, const QString &family = {}, bool bold = false);
QQuickMouseArea *mouseArea(QQuickItem *parent, bool hover, Qt::CursorShape cursor = Qt::ArrowCursor);
QQuickColumn *column(QQuickItem *parent, qreal spacing);
QQuickRow *row(QQuickItem *parent, qreal spacing);
QQuickFlow *flow(QQuickItem *parent, qreal spacing);

// --- anchors ------------------------------------------------------------------------------------------------------
QQuickAnchors *anchors(QQuickItem *item);
void fill(QQuickItem *item, QQuickItem *target, qreal margins = 0);
void centerIn(QQuickItem *item, QQuickItem *target);
void left(QQuickItem *item, QQuickItem *target, QQuickAnchors::Anchor line, qreal margin = 0);
void right(QQuickItem *item, QQuickItem *target, QQuickAnchors::Anchor line, qreal margin = 0);
void top(QQuickItem *item, QQuickItem *target, QQuickAnchors::Anchor line, qreal margin = 0);
void vcenter(QQuickItem *item, QQuickItem *target);
void hcenter(QQuickItem *item, QQuickItem *target);

// --- bindings -----------------------------------------------------------------------------------------------------
// runs `update` now and again whenever one of the given signals of `sender` fires (while `owner` lives)
template <typename Sender, typename Signal>
void on(QObject *owner, Sender *sender, Signal signal, const std::function<void()> &update)
{
    QObject::connect(sender, signal, owner, update);
}

// Behavior: a property animated to its new value (duration in ms), as a QML Behavior does; `animate` false sets it at
// once (the first value)
void animate(QObject *target, const char *property, const QVariant &to, int ms,
             QEasingCurve::Type curve = QEasingCurve::Linear, bool animated = true);

// --- controller / keyboard navigation (navigator.cpp) --------------------------------------------------------------
// A control that takes the focus: navTarget, navId and what A / Enter (and X / Delete) do.
struct NavHook : QObject {
    Q_OBJECT
public:
    std::function<void()> activate;
    std::function<void()> secondary;
};
NavHook *navTarget(QQuickItem *item, const QString &id, const std::function<void()> &activate,
                   const std::function<void()> &secondary = {});
NavHook *navHook(const QQuickItem *item);
void setNavEnabled(QQuickItem *item, bool on);
// the yellow outline around the focused control: `gap` outside it (negative: inside), corners `round` (< 0: the
// control's own radius, else 8)
QQuickRectangle *focusRing(QQuickItem *parent, qreal gap = 3, qreal round = -1);

// --- the launcher's values ----------------------------------------------------------------------------------------
QString str(const QVariantMap &m, const char *key);
bool truthy(const QVariant &v);   // as JavaScript's !!v
bool has(const QVariantMap &m, const char *key);   // truthy
int px(const QVariant &points);   // a Tk point size as pixels

} // namespace ui
