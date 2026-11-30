// effects.h - the window's frosted-glass looks, drawn in C++ on the CPU. They replace Qt Quick Effects (MultiEffect),
// so the package no longer carries Qt6QuickEffects (an antivirus engine flagged that library). Three items:
//   FrostedImage  a picture filling the item (cropped, top-aligned), blurred and desaturated: the window background
//   GlassBlur     the part of a backdrop picture that lies behind the item, blurred, inside rounded corners: a game
//                 card's glass
//   MaskCover     draws the window background (a FrostedImage and a tint over it) wherever the shapes of a mask item
//                 do not reach: laid over the page, it makes the page look cut to those shapes (its rounded edges)
// Blurs work on a smaller copy of the picture and are scaled back up, so a resize stays smooth.
#pragma once

#include <QColor>
#include <QImage>
#include <QList>
#include <QMetaObject>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

class FrostedImage : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(qreal blur READ blur WRITE setBlur NOTIFY lookChanged)              // 0..1 of blurMax
    Q_PROPERTY(qreal blurMax READ blurMax WRITE setBlurMax NOTIFY lookChanged)     // pixels
    Q_PROPERTY(qreal saturation READ saturation WRITE setSaturation NOTIFY lookChanged)   // -1 (grey) .. 0 (as is)
public:
    explicit FrostedImage(QQuickItem *parent = nullptr);
    QUrl source() const { return m_source; }
    void setSource(const QUrl &url);
    qreal blur() const { return m_blur; }
    void setBlur(qreal v);
    qreal blurMax() const { return m_blurMax; }
    void setBlurMax(qreal v);
    qreal saturation() const { return m_saturation; }
    void setSaturation(qreal v);
    // what the item shows, in device pixels at its current size (empty while there is no picture)
    const QImage &frame() const { return m_frame; }
    void paint(QPainter *painter) override;
signals:
    void sourceChanged();
    void lookChanged();
    void frameChanged();
protected:
    void geometryChange(const QRectF &now, const QRectF &before) override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;
private:
    void rebuild();
    QUrl m_source;
    QImage m_picture;
    QImage m_frame;
    qreal m_blur = 0, m_blurMax = 32, m_saturation = 0;
};

class GlassBlur : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickItem *backdrop READ backdrop WRITE setBackdrop NOTIFY backdropChanged)   // an Image
    Q_PROPERTY(qreal blur READ blur WRITE setBlur NOTIFY lookChanged)
    Q_PROPERTY(qreal blurMax READ blurMax WRITE setBlurMax NOTIFY lookChanged)
    Q_PROPERTY(qreal radius READ radius WRITE setRadius NOTIFY lookChanged)   // the rounded corners
public:
    explicit GlassBlur(QQuickItem *parent = nullptr);
    QQuickItem *backdrop() const { return m_backdrop; }
    void setBackdrop(QQuickItem *item);
    qreal blur() const { return m_blur; }
    void setBlur(qreal v);
    qreal blurMax() const { return m_blurMax; }
    void setBlurMax(qreal v);
    qreal radius() const { return m_radius; }
    void setRadius(qreal v);
    void paint(QPainter *painter) override;
signals:
    void backdropChanged();
    void lookChanged();
protected:
    void geometryChange(const QRectF &now, const QRectF &before) override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;
private slots:
    void rebuild();
private:
    void watch();
    QPointer<QQuickItem> m_backdrop;
    QList<QMetaObject::Connection> m_watch;
    QImage m_picture;
    QUrl m_pictureUrl;
    QImage m_glass;
    qreal m_blur = 1, m_blurMax = 32, m_radius = 0;
};

class MaskCover : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(FrostedImage *backdrop READ backdrop WRITE setBackdrop NOTIFY changed)
    Q_PROPERTY(QColor base READ base WRITE setBase NOTIFY changed)   // under the picture (the window's colour)
    Q_PROPERTY(QColor tint READ tint WRITE setTint NOTIFY changed)   // over the picture
    Q_PROPERTY(QQuickItem *maskItem READ maskItem WRITE setMaskItem NOTIFY changed)   // its children are the shapes
public:
    explicit MaskCover(QQuickItem *parent = nullptr);
    FrostedImage *backdrop() const { return m_backdrop; }
    void setBackdrop(FrostedImage *item);
    QColor base() const { return m_base; }
    void setBase(const QColor &c);
    QColor tint() const { return m_tint; }
    void setTint(const QColor &c);
    QQuickItem *maskItem() const { return m_mask; }
    void setMaskItem(QQuickItem *item);
    void paint(QPainter *painter) override;
signals:
    void changed();
private:
    void watch();
    QPointer<FrostedImage> m_backdrop;
    QPointer<QQuickItem> m_mask;
    QList<QMetaObject::Connection> m_watch;
    QColor m_base = Qt::black, m_tint = Qt::transparent;
};
