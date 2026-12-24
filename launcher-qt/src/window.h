// window.h - the launcher window in C++ (Qt Quick items, no QML): the frosted cover art, the header with one card per
// game, the tabs, the shown tab's page, the PLAY bar, the message boxes and the CONTROLS binding capture.
#pragma once

#include "navigator.h"
#include "ui.h"

#include <QImage>
#include <QQuickWindow>
#include <QUrl>
#include <QVariantList>

class Backend;
class FrostedImage;
class QShortcut;

namespace ui {

class PageView;
class PaintedItem;
class ProgressLine;

// The header's picture, scaled to the item's width (its height follows the picture's shape): what the game cards'
// glass samples (GlassBlur reads source, paintedWidth and paintedHeight).
class ArtItem : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QUrl source READ source NOTIFY sourceChanged)
    Q_PROPERTY(qreal paintedWidth READ paintedWidth NOTIFY paintedGeometryChanged)
    Q_PROPERTY(qreal paintedHeight READ paintedHeight NOTIFY paintedGeometryChanged)
public:
    explicit ArtItem(QQuickItem *parent);
    QUrl source() const { return m_source; }
    void setSource(const QUrl &url);
    qreal paintedWidth() const { return m_paintedWidth; }
    qreal paintedHeight() const { return m_paintedHeight; }
    const QImage &image() const { return m_image; }
signals:
    void sourceChanged(const QUrl &url);
    void paintedGeometryChanged();
protected:
    void geometryChange(const QRectF &now, const QRectF &before) override;
private:
    void updatePainted();
    QUrl m_source;
    QImage m_image;
    qreal m_paintedWidth = 0, m_paintedHeight = 0;
};

// The message boxes (information, warnings, questions) as a rounded dark dialog over a dimmed window.
class MessageDialog : public QObject, public NavDialog {
    Q_OBJECT
public:
    MessageDialog(QQuickItem *overlay, Backend *backend, Navigator *navigator);
    void ask(int id, const QString &kind, const QString &title, const QString &message, const QString &detail);
    void progress(const QString &text);   // new text for an open "progress" message; "": it closes, unanswered
    bool isOpen() const override { return m_popup; }
    QQuickItem *content() const override { return m_content; }
    void cancel() override;
private:
    void open();
    void reply(const QVariant &value);
    void close();
    void next();
    void place();
    QQuickItem *m_overlay;
    Backend *m_backend;
    Navigator *m_navigator;
    struct Question { int id; QString kind, title, message, detail; };
    QList<Question> m_queue;
    Question m_now{};
    QPointer<QQuickItem> m_dim, m_popup;
    QQuickItem *m_content = nullptr;
    QPointer<QQuickText> m_message;
};

class LauncherWindow : public QQuickWindow {
    Q_OBJECT
public:
    LauncherWindow(Backend *backend, Navigator *navigator);
    ~LauncherWindow() override;
    // the last size and place (and maximized state), when they still fit on a screen; shown unless `show` is false
    void restoreGeometry(bool show);
protected:
    bool event(QEvent *event) override;
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override;
private:
    void layout();
    void placeArt();
    void chrome();
    void buildCards(const QVariantList &games);
    void buildTabs(const QVariantList &tabs);
    void showPage();
    void buildSidebar();
    void setSidebarFolded(bool folded);   // the side bar's menu button: icons only, or icons with names
    qreal sidebarWidth() const;
    void foldSidebar();   // the side bar's parts at m_folded's width
    void buildTitleButtons();
    void buildGrips();
    void buildFooter();
    void updateFooter();
    void saveGeometry();

    Backend *m_backend;
    Navigator *m_navigator;
    FrostedImage *m_background;
    QQuickItem *m_layout, *m_hero, *m_cards;
    ArtItem *m_art;
    PaintedItem *m_picture;
    // the side bar (the tabs, one under the other; LAUNCHER at the bottom) and the window's own title buttons
    QQuickRectangle *m_sidebar;
    QQuickItem *m_logo = nullptr, *m_logoNames = nullptr, *m_menuButton = nullptr;
    bool m_folded = false;   // icons only (saved with the window's place)
    QQuickColumn *m_navColumn, *m_navBottom;
    QQuickText *m_heroVersions, *m_heroSub, *m_heroTitle, *m_setupNote;
    QQuickRow *m_titleButtons;
    PaintedItem *m_maxIcon = nullptr;
    bool m_systemCorners = false;   // Windows 11 rounds the corners itself
    qreal m_cornerRadius = 0;       // Linux and macOS: the window's own rounded corners (window.cpp ownCorners)
    QList<QQuickItem *> m_grips;
    PageView *m_page;
    QQuickRectangle *m_footer, *m_play = nullptr;
    QQuickColumn *m_banner;
    QQuickText *m_bannerTitle, *m_statusText, *m_statusDetail, *m_playLabel;
    ProgressLine *m_bannerBar;
    QPointer<QQuickRectangle> m_update;
    QString m_updateText;
    QQuickMouseArea *m_playMouse;
    QQuickRectangle *m_starting;
    QQuickText *m_startingText;
    QQuickItem *m_capture, *m_overlay;
    MessageDialog *m_dialog;
    QShortcut *m_padEscape;
    QVariantList m_games, m_tabs;
    QVariantMap m_sections;                 // the shown page's own sections (Multiplayer), empty: none
    QQuickRectangle *m_sectionCard = nullptr;   // their list, a second side bar left of the page
    QQuickColumn *m_sectionList = nullptr;
    bool m_closing = false;
};

} // namespace ui
