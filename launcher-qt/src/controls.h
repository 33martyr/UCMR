// controls.h - the window's controls, built from Qt Quick items in C++: buttons, switches, choice bars, dropdown lists,
// chips, text boxes, the log, progress bars, the preset cards, controller button icons and scroll bars.
#pragma once

#include "ui.h"

#include <QImage>
#include <QQuickPaintedItem>
#include <QStringList>
#include <QUrl>
#include <QVariantAnimation>
#include <QVariantList>

#include <functional>

namespace ui {

// A rounded button. kind: "primary" (yellow), "secondary" (dark), "outline" (yellow outline). enabled false greys it
// out: dimmed, no hover, no click, skipped by the controller / keyboard focus.
QQuickRectangle *pillButton(QQuickItem *parent, const QString &label, const QString &kind, bool big, const QString &navId,
                            const std::function<void()> &clicked, bool enabled = true);
// An on/off switch: yellow track when on.
QQuickItem *toggleSwitch(QQuickItem *parent, bool checked, const QString &navId, const std::function<void(bool)> &toggled);
// A row of choices ([[value, label], ...]) in a rounded track; the chosen one is a yellow pill.
QQuickRectangle *choiceBar(QQuickItem *parent, const QVariantList &options, const QString &value, bool active,
                           const QString &navId, const std::function<void(const QString &)> &picked);
// A slider of whole numbers from lo to hi (the value and unit at its right), with − and + for the controller /
// keyboard focus; changed gets the new value when the knob is let go or a step is taken.
QQuickItem *sliderBar(QQuickItem *parent, int value, int lo, int hi, const QString &unit, const QString &navId,
                      const std::function<void(int)> &changed);
// A choice from a longer list: the current one in a rounded box, the list in a rounded popup.
QQuickRectangle *dropdownBox(QQuickItem *parent, const QVariantList &options, const QString &value, const QString &label,
                             const QString &navId, const std::function<void(const QString &)> &picked);
// A small on/off pill (the performance counter's items).
QQuickRectangle *chipButton(QQuickItem *parent, const QString &label, bool checked, const QString &navId,
                            const std::function<void(bool)> &toggled);
// A rounded text box; each change goes to the launcher. A button inside it at the right when buttonText is set.
struct InputHandlers {
    std::function<void(const QString &)> edited;
    std::function<void()> submitted;
    std::function<void()> buttonClicked;
    std::function<void(bool)> editing;   // typed in (true) or not any more (false)
};
QQuickRectangle *inputField(QQuickItem *parent, const QString &value, bool secret, const QString &navId,
                            const QString &buttonText, const InputHandlers &on);
// A log (the import's last lines): monospace, scrolled to the end.
QQuickRectangle *logView(QQuickItem *parent, const QString &text);
// A rounded progress bar. A higher value grows the fill smoothly from where it is shown; a lower one (a new run) is
// shown at once. Pages are rebuilt whenever they change (a new step), so a bar made with a key (its page node's id)
// starts where the last bar of that key was shown and grows on from there, instead of filling up again from 0.
class ProgressLine : public QQuickRectangle {
public:
    ProgressLine(QQuickItem *parent, qreal value, const QColor &track, const QColor &fill, const QString &key = QString());
    ~ProgressLine() override;
    void setValue(qreal value);
private:
    void show(qreal shown);   // the fill across this share of the width
    QQuickRectangle *m_fill;
    QVariantAnimation *m_grow;
    QString m_key;
    qreal m_value = -1, m_shown = 0;
};
// A clickable card drawn by the launcher (Quick Setup's quality levels): its lines of text in a rounded box.
QQuickRectangle *presetCard(QQuickItem *parent, const QVariantMap &node);
// A controller button's icon (Xbox or PlayStation style): pad = {"buttons": [names], "labels": [texts], "style"};
// several buttons side by side with a plus between them.
QQuickItem *padIcon(QQuickItem *parent, const QVariantMap &pad, qreal size);
// closes an open dropdown list when a press lands outside it (the window calls it for every press)
void closePopupOutside(QPointF scene);

// A scroll bar for a Flickable, as Qt Quick Controls' Basic style draws it: `custom` is the page's own look (always
// shown while the page is taller than the view), else the Basic handle that shows while scrolling or hovered.
class ScrollBar : public QQuickItem {
public:
    ScrollBar(QQuickItem *parent, QQuickFlickable *flickable, qreal width, bool custom);
    void place(qreal x, qreal y, qreal height);   // where it sits (default: the Flickable's right edge)
protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void hoverEnterEvent(QHoverEvent *event) override;
    void hoverLeaveEvent(QHoverEvent *event) override;
private:
    void refresh();
    void setActive();
    qreal logical(qreal visual) const;
    qreal positionAt(qreal y) const;
    void scrollTo(qreal position);
    QQuickFlickable *m_flick;
    QQuickRectangle *m_handle;
    bool m_custom, m_placed = false, m_pressed = false, m_hovered = false, m_active = false;
    qreal m_size = 1, m_position = 0, m_offset = 0;
    QObject *m_fade = nullptr;
};

// A picture painted with QPainter into the item (a Canvas element's look): `paint` draws it at the item's size.
class PaintedItem : public QQuickPaintedItem {
public:
    PaintedItem(QQuickItem *parent, std::function<void(QPainter *, qreal, qreal)> paint);
    void paint(QPainter *painter) override;
private:
    std::function<void(QPainter *, qreal, qreal)> m_paint;
};

} // namespace ui
