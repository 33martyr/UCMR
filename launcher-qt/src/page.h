// page.h - the shown tab's page, built in C++ from what the launcher core describes (pages.cpp): sections (rounded
// cards in one or two columns), setting rows, groups that fold away, and the controls in them.
#pragma once

#include "ui.h"

#include <QHash>
#include <QPointer>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

class FrostedImage;

namespace ui {

// One element of a page: a section, a row, a group of elements or a control. Its width comes from its parent; its
// height is what it needs. naturalWidth: the width it needs on one line (a fixed width the page asks for, a text's
// unwrapped width, a group's items side by side, else its implicit width).
class NodeView : public QQuickItem {
    Q_OBJECT
public:
    NodeView(QQuickItem *parent, const QVariantMap &node);
    qreal naturalWidth() const { return m_natural; }
    const QVariantMap &node() const { return m_node; }
signals:
    void naturalWidthChanged();
protected:
    void geometryChange(const QRectF &now, const QRectF &before) override;
private:
    void measure();
    QQuickItem *build();
    QQuickItem *buildLabel();
    QQuickItem *buildSlot();
    QQuickItem *buildHBox();
    QQuickItem *buildVBox();
    QQuickItem *buildPanel();
    QQuickItem *buildGrid();
    QQuickItem *buildList();
    QVariantMap m_node;
    QString m_kind;
    QQuickItem *m_item = nullptr;            // what QML's Loader held
    std::function<qreal()> m_measure;        // the loaded item's natural width
    qreal m_natural = 0;
};

// The page: what is not in a section (an intro, the multiplayer banner) spans the width; the sections sit side by side
// in two columns (one when the window is narrow), each card going to the shorter column. It scrolls when taller than
// the window; each tab keeps its scroll position.
class PageView : public QQuickFlickable {
    Q_OBJECT
public:
    PageView(QQuickItem *parent, FrostedImage *backdrop, const QColor &backdropTint);
    void setPage(const QVariantList &items, const QString &tab);
protected:
    void geometryChange(const QRectF &now, const QRectF &before) override;
private:
    int columns() const { return width() >= 900 ? 2 : 1; }
    qreal innerWidth() const { return width() - 2 * 40 - 6; }
    qreal columnWidth() const { return (innerWidth() - (columns() - 1) * 16) / columns(); }
    void rebuild();
    void rebuildColumns();
    void layout();
    void updateMask();
    void itemsChanged();
    void tabChanged();

    QVariantList m_items, m_wide, m_below, m_sections, m_full;
    QString m_tab, m_shownTab;
    QHash<QString, qreal> m_positions;   // each tab keeps its scroll position
    qreal m_keep = 0;
    bool m_settled = false;
    int m_builtColumns = 0;
    QTimer m_settle;
    QQuickColumn *m_content, *m_wideBlock, *m_belowBlock;
    QQuickRow *m_split;
    QQuickItem *m_mask;
    QList<QQuickRectangle *> m_columnShapes;
    QQuickRectangle *m_middle, *m_topStrip, *m_bottomStrip, *m_barShape;
};

} // namespace ui
