// Controller and keyboard navigation of the launcher window. The controls only declare themselves (the item properties
// navTarget and navId, a ui::NavHook with what A / Enter and X / Delete do; bands navZone and page columns navColumn);
// this object walks the item tree, moves the focus, scrolls the page to it, finds it again after a rebuilt page and
// runs the actions. The controller's presses come from Backend::padNav, the keys from the window's items (key()).
#pragma once

#include <QMetaObject>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QQuickItem>
#include <QString>
#include <QVector>

class Backend;

// the message box, as the navigation sees it
class NavDialog {
public:
    virtual ~NavDialog() = default;
    virtual bool isOpen() const = 0;
    virtual QQuickItem *content() const = 0;   // its controls
    virtual void cancel() = 0;                 // B / Escape: Cancel, No, or OK for a plain message
};

// an open dropdown list: up / down choose, A picks, B closes
class NavList {
public:
    virtual ~NavList() = default;
    virtual int count() const = 0;
    virtual int chosen() const = 0;   // the current value's line, -1 for none
    virtual int index() const = 0;    // the line under the controller / keyboard
    virtual void setIndex(int index) = 0;
    virtual void pick(int index) = 0;
    virtual void close() = 0;
    virtual void show(int index) = 0;   // scrolls the list to that line
};
class Navigator : public QObject {
    Q_OBJECT
    // the focused control, and whether its outline shows (a controller or the keyboard in use; the mouse hides it)
    Q_PROPERTY(QQuickItem *current READ current NOTIFY currentChanged)
    Q_PROPERTY(bool shown READ shown NOTIFY shownChanged)

public:
    explicit Navigator(Backend *backend, QObject *parent = nullptr);

    QQuickItem *current() const { return m_current; }
    bool shown() const { return m_shown; }

    // the window's item that takes the keys, and the message box
    void setup(QQuickItem *keyRoot, NavDialog *dialog);
    // a key press: true when it is a navigation key (arrows, Tab, Enter / Space, Escape, Delete), then done
    bool key(int key, int modifiers);
    // up, down, left, right, next, prev, accept, back, secondary, tabPrev, tabNext, gamePrev, gameNext, play
    void act(const QString &action);
    // a dropdown box's list opened / closed
    void listOpened(QQuickItem *box, NavList *list);
    void listClosed(QQuickItem *box);
    // the message box opened (its main button takes the focus) / closed (the focus goes back)
    void dialogOpened(QQuickItem *main);
    void dialogClosed();

signals:
    void currentChanged();
    void shownChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;   // any mouse use hides the outline

private:
    struct Target {
        QQuickItem *item;
        int zone;             // 1 game cards, 2 tabs, 3 page, 4 PLAY bar, 0 the message box
        QQuickItem *column;   // the page column it is in (null outside the page)
    };
    bool dialogOpen() const;
    QQuickItem *scope() const;
    void collect(QQuickItem *item, int zone, QQuickItem *column, QVector<Target> *out) const;
    QVector<Target> targets() const;
    bool valid(QQuickItem *item) const;
    bool typing() const;
    void setCurrent(QQuickItem *item, const QString &id);
    void focus(QQuickItem *item);
    void reveal(QQuickItem *item);
    void restore();
    void restoreLater();
    void move(const QString &dir);
    void cycleTab(int step);
    void cycleGame(int step);
    void listKey(const QString &action);
    void show();

    Backend *m_backend;
    QPointer<QQuickItem> m_keyRoot;
    NavDialog *m_dialog = nullptr;
    QPointer<QQuickItem> m_current;
    QMetaObject::Connection m_currentGone;
    QString m_currentId;            // its navId: the rebuilt control is found by it
    QPointer<QQuickItem> m_popup;   // an open dropdown list takes the moves (its box)
    NavList *m_list = nullptr;
    QPointer<QQuickItem> m_before;  // the focus before the message box opened
    QString m_beforeId;
    bool m_shown = false;
    QPointF m_mouseAt;
};
