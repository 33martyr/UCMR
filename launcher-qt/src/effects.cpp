// effects.cpp - the frosted-glass items of effects.h. Our own implementation: a blur mixing three Gaussians (each made
// of three box blurs, on a reduced copy), a saturation change towards the picture's luminance, and rounded-corner
// shapes drawn with QPainter. Compared with the MultiEffect versions they replace, rendered side by side at 100 % and
// 125 % display scaling: the background and the glass within a few levels of 255 (mean below 1), the page edges the
// same pixels.
#include "effects.h"

#include <QImageReader>
#include <QPainter>
#include <QQuickWindow>


#include <algorithm>
#include <cmath>
#include <vector>

namespace {

// The blur (frost below): three Gaussians, their standard deviations these parts of blur * blurMax, mixed with these
// weights. Matched to MultiEffect's edge response at 100 % and 125 % display scaling (within 2 of 255).
constexpr double LEVEL_SIGMA[3] = {0.1176, 0.2353, 0.4706};
constexpr float LEVEL_WEIGHT[3] = {0.25f, 0.345f, 0.405f};
// the blur works on a copy reduced until its first level is about this wide (pixels); the result is scaled back up
constexpr double WORK_SIGMA = 4.0;

double device_ratio(const QQuickItem *item)
{
    return item->window() ? item->window()->effectiveDevicePixelRatio() : 1.0;
}

// The picture at a URL (file: or qrc:), as premultiplied ARGB; the last one is kept, since several items show the
// same picture.
QImage load_picture(const QUrl &url)
{
    static QUrl last_url;
    static QImage last;
    if (url == last_url)
        return last;
    QImage image;
    const QString path = url.isLocalFile() ? url.toLocalFile()
                         : url.scheme() == QLatin1String("qrc") ? QLatin1Char(':') + url.path() : QString();
    if (!path.isEmpty()) {
        QImageReader reader(path);
        image = reader.read();
        if (!image.isNull())
            image = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }
    last_url = url;
    last = image;
    return image;
}

// premultiplied RGBA as floats: blurs add many pixels, so no rounding between the passes
struct Plane {
    int w = 0, h = 0;
    std::vector<float> px;   // 4 per pixel: r, g, b, a
};

Plane to_plane(const QImage &image)
{
    Plane p;
    p.w = image.width();
    p.h = image.height();
    p.px.resize(size_t(p.w) * p.h * 4);
    for (int y = 0; y < p.h; ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        float *o = &p.px[size_t(y) * p.w * 4];
        for (int x = 0; x < p.w; ++x) {
            o[4 * x] = qRed(line[x]);
            o[4 * x + 1] = qGreen(line[x]);
            o[4 * x + 2] = qBlue(line[x]);
            o[4 * x + 3] = qAlpha(line[x]);
        }
    }
    return p;
}

QImage to_image(const Plane &p)
{
    QImage image(p.w, p.h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < p.h; ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        const float *s = &p.px[size_t(y) * p.w * 4];
        for (int x = 0; x < p.w; ++x) {
            const auto c = [](float v) { return int(std::clamp(v + 0.5f, 0.0f, 255.0f)); };
            const int a = c(s[4 * x + 3]);
            line[x] = qRgba(std::min(c(s[4 * x]), a), std::min(c(s[4 * x + 1]), a), std::min(c(s[4 * x + 2]), a), a);
        }
    }
    return image;
}

// One box blur pass of half-width r along a line of n pixels (stride between them, in floats); outside the line the
// edge pixel repeats.
void box_line(float *line, int n, int stride, int r, std::vector<float> &tmp)
{
    tmp.resize(size_t(n) * 4);
    for (int i = 0; i < n; ++i)
        for (int c = 0; c < 4; ++c)
            tmp[size_t(i) * 4 + c] = line[size_t(i) * stride + c];
    const auto at = [&](int i, int c) { return tmp[size_t(std::clamp(i, 0, n - 1)) * 4 + c]; };
    const float scale = 1.0f / float(2 * r + 1);
    for (int c = 0; c < 4; ++c) {
        float sum = 0;
        for (int i = -r; i <= r; ++i)
            sum += at(i, c);
        for (int i = 0; i < n; ++i) {
            line[size_t(i) * stride + c] = sum * scale;
            sum += at(i + r + 1, c) - at(i - r, c);
        }
    }
}

// A Gaussian blur of standard deviation sigma (pixels), as three box blurs across and three down
void gaussian(Plane &p, double sigma)
{
    if (sigma < 0.3 || p.w == 0 || p.h == 0)
        return;
    // the three box widths whose sum of variances is sigma squared
    const double ideal = std::sqrt(12.0 * sigma * sigma / 3.0 + 1.0);
    int lower = int(std::floor(ideal));
    if (lower % 2 == 0)
        --lower;
    const int upper = lower + 2;
    const int with_lower = int(std::lround((12.0 * sigma * sigma - 3.0 * lower * lower - 12.0 * lower - 9.0) /
                                           (-4.0 * lower - 4.0)));
    std::vector<float> tmp;
    for (int pass = 0; pass < 3; ++pass) {
        const int r = ((pass < with_lower ? lower : upper) - 1) / 2;
        if (r <= 0)
            continue;
        for (int y = 0; y < p.h; ++y)
            box_line(&p.px[size_t(y) * p.w * 4], p.w, 4, r, tmp);
        for (int x = 0; x < p.w; ++x)
            box_line(&p.px[size_t(x) * 4], p.h, p.w * 4, r, tmp);
    }
}

// saturation -1 makes it grey (its luminance), 0 leaves it as it is
void saturate(Plane &p, double saturation)
{
    if (saturation == 0)
        return;
    const float keep = float(1.0 + saturation);
    for (size_t i = 0; i < p.px.size(); i += 4) {
        const float l = 0.299f * p.px[i] + 0.587f * p.px[i + 1] + 0.114f * p.px[i + 2];
        for (int c = 0; c < 3; ++c)
            p.px[i + c] = l + (p.px[i + c] - l) * keep;
    }
}

// half the size: each pixel the average of a 2 x 2 block (the edge pixel repeats where the block runs over)
Plane half(const Plane &p)
{
    Plane h;
    h.w = (p.w + 1) / 2;
    h.h = (p.h + 1) / 2;
    h.px.resize(size_t(h.w) * h.h * 4);
    for (int y = 0; y < h.h; ++y)
        for (int x = 0; x < h.w; ++x) {
            const int x0 = 2 * x, x1 = std::min(2 * x + 1, p.w - 1), y0 = 2 * y, y1 = std::min(2 * y + 1, p.h - 1);
            for (int c = 0; c < 4; ++c)
                h.px[(size_t(y) * h.w + x) * 4 + c] =
                    0.25f * (p.px[(size_t(y0) * p.w + x0) * 4 + c] + p.px[(size_t(y0) * p.w + x1) * 4 + c] +
                             p.px[(size_t(y1) * p.w + x0) * 4 + c] + p.px[(size_t(y1) * p.w + x1) * 4 + c]);
        }
    return h;
}

// adds `weight` times `small` (half of this size, as half() made it), scaled up bilinearly, to `out`
void add_double(Plane &out, const Plane &small, float weight)
{
    for (int y = 0; y < out.h; ++y) {
        const float sy = std::clamp((y + 0.5f) / 2 - 0.5f, 0.0f, float(small.h - 1));
        const int y0 = int(sy), y1 = std::min(y0 + 1, small.h - 1);
        const float fy = sy - y0;
        for (int x = 0; x < out.w; ++x) {
            const float sx = std::clamp((x + 0.5f) / 2 - 0.5f, 0.0f, float(small.w - 1));
            const int x0 = int(sx), x1 = std::min(x0 + 1, small.w - 1);
            const float fx = sx - x0;
            for (int c = 0; c < 4; ++c) {
                const auto at = [&](int xx, int yy) { return small.px[(size_t(yy) * small.w + xx) * 4 + c]; };
                const float v = (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) +
                                (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
                out.px[(size_t(y) * out.w + x) * 4 + c] += weight * v;
            }
        }
    }
}

// The blur: three ever wider Gaussians mixed (each level blurs the one before further, at half its size). This is the
// profile MultiEffect's blur has (a sharper core under a wide glow), measured on its response to a straight edge.
// `strength` = blur * blurMax in device pixels.
Plane frost(Plane level1, double strength, double f)
{
    const double s1 = LEVEL_SIGMA[0] * strength, s2 = LEVEL_SIGMA[1] * strength, s3 = LEVEL_SIGMA[2] * strength;
    gaussian(level1, s1 * f);
    Plane level2 = half(level1);
    gaussian(level2, std::sqrt(s2 * s2 - s1 * s1) * f / 2);
    Plane level3 = half(level2);
    gaussian(level3, std::sqrt(s3 * s3 - s2 * s2) * f / 4);
    Plane level3up;   // level 3 at level 2's size
    level3up.w = level2.w;
    level3up.h = level2.h;
    level3up.px.assign(level2.px.size(), 0.0f);
    add_double(level3up, level3, 1.0f);
    for (size_t i = 0; i < level2.px.size(); ++i)
        level2.px[i] = LEVEL_WEIGHT[1] * level2.px[i] + LEVEL_WEIGHT[2] * level3up.px[i];
    for (float &v : level1.px)
        v *= LEVEL_WEIGHT[0];
    add_double(level1, level2, 1.0f);
    return level1;
}

// `picture`'s part `area` (picture pixels) shown at `content` device pixels, blurred (`strength`, see frost) and its
// saturation changed. pad > 0: the result reaches `pad` device pixels further on every side, and outside the part is
// transparent (the glass: its blur fades out over the edges and a little beyond, as MultiEffect's padded blur does);
// pad 0: the part's edge pixels repeat (the background).
QImage blurred_part(const QImage &picture, const QRectF &area, const QSize &content, double strength, double saturation,
                    int pad)
{
    if (picture.isNull() || content.isEmpty())
        return {};
    const double s1 = LEVEL_SIGMA[0] * strength;
    const double f = s1 > WORK_SIGMA ? WORK_SIGMA / s1 : 1.0;   // the working copy's scale
    const QSize inner(std::max(1, int(std::lround(content.width() * f))), std::max(1, int(std::lround(content.height() * f))));
    // transparent room around the part: what is shown of it, and enough beyond that for the widest level
    const int shown = int(std::lround(pad * f));
    const int room = pad > 0 ? shown + int(std::ceil(3 * LEVEL_SIGMA[2] * strength * f)) + 4 : 0;
    QImage work(inner.width() + 2 * room, inner.height() + 2 * room, QImage::Format_ARGB32_Premultiplied);
    work.fill(Qt::transparent);
    {
        // the part, scaled with averaging (QImage::scaled), then placed
        const QRect whole = area.toAlignedRect().intersected(picture.rect());
        if (!whole.isEmpty()) {
            const double sx = inner.width() / area.width(), sy = inner.height() / area.height();
            const QSize scaled(std::max(1, int(std::lround(whole.width() * sx))), std::max(1, int(std::lround(whole.height() * sy))));
            const QImage piece = picture.copy(whole).scaled(scaled, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            QPainter painter(&work);
            painter.setCompositionMode(QPainter::CompositionMode_Source);
            painter.drawImage(QPointF(room + (whole.x() - area.x()) * sx, room + (whole.y() - area.y()) * sy), piece);
        }
    }
    Plane plane = frost(to_plane(work), strength, f);
    saturate(plane, saturation);
    QImage result = to_image(plane).copy(room - shown, room - shown, inner.width() + 2 * shown, inner.height() + 2 * shown);
    const QSize size(content.width() + 2 * pad, content.height() + 2 * pad);
    if (result.size() != size)
        result = result.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return result;
}

}  // namespace

// ---- FrostedImage

FrostedImage::FrostedImage(QQuickItem *parent) : QQuickPaintedItem(parent) {}

void FrostedImage::setSource(const QUrl &url)
{
    if (url == m_source)
        return;
    m_source = url;
    m_picture = load_picture(url);
    emit sourceChanged();
    rebuild();
}

void FrostedImage::setBlur(qreal v)
{
    if (v == m_blur)
        return;
    m_blur = v;
    emit lookChanged();
    rebuild();
}

void FrostedImage::setBlurMax(qreal v)
{
    if (v == m_blurMax)
        return;
    m_blurMax = v;
    emit lookChanged();
    rebuild();
}

void FrostedImage::setSaturation(qreal v)
{
    if (v == m_saturation)
        return;
    m_saturation = v;
    emit lookChanged();
    rebuild();
}

void FrostedImage::geometryChange(const QRectF &now, const QRectF &before)
{
    QQuickPaintedItem::geometryChange(now, before);
    if (now.size() != before.size())
        rebuild();
}

void FrostedImage::itemChange(ItemChange change, const ItemChangeData &data)
{
    QQuickPaintedItem::itemChange(change, data);
    if (change == ItemSceneChange || change == ItemDevicePixelRatioHasChanged)
        rebuild();
}

void FrostedImage::rebuild()
{
    const double dpr = device_ratio(this);
    const QSize size(int(std::lround(width() * dpr)), int(std::lround(height() * dpr)));
    m_frame = QImage();
    if (!m_picture.isNull() && !size.isEmpty()) {
        // as Image.PreserveAspectCrop with Image.AlignTop: fills the item, centred across, the top kept
        const double scale = std::max(double(size.width()) / m_picture.width(), double(size.height()) / m_picture.height());
        const QRectF shown((m_picture.width() - size.width() / scale) / 2, 0, size.width() / scale, size.height() / scale);
        m_frame = blurred_part(m_picture, shown, size, m_blur * m_blurMax * dpr, m_saturation, 0);
        m_frame.setDevicePixelRatio(dpr);
    }
    emit frameChanged();
    update();
}

void FrostedImage::paint(QPainter *painter)
{
    if (!m_frame.isNull())
        painter->drawImage(QPointF(0, 0), m_frame);
}

// ---- GlassBlur

GlassBlur::GlassBlur(QQuickItem *parent) : QQuickPaintedItem(parent) {}

void GlassBlur::setBackdrop(QQuickItem *item)
{
    if (item == m_backdrop)
        return;
    m_backdrop = item;
    emit backdropChanged();
    watch();
    rebuild();
}

void GlassBlur::setBlur(qreal v)
{
    if (v == m_blur)
        return;
    m_blur = v;
    emit lookChanged();
    rebuild();
}

void GlassBlur::setBlurMax(qreal v)
{
    if (v == m_blurMax)
        return;
    m_blurMax = v;
    emit lookChanged();
    rebuild();
}

void GlassBlur::setRadius(qreal v)
{
    if (v == m_radius)
        return;
    m_radius = v;
    emit lookChanged();
    rebuild();
}

void GlassBlur::geometryChange(const QRectF &now, const QRectF &before)
{
    QQuickPaintedItem::geometryChange(now, before);
    rebuild();
}

void GlassBlur::itemChange(ItemChange change, const ItemChangeData &data)
{
    QQuickPaintedItem::itemChange(change, data);
    if (change == ItemParentHasChanged || change == ItemSceneChange)
        watch();
    if (change == ItemSceneChange || change == ItemDevicePixelRatioHasChanged)
        rebuild();
}

// Rebuilds when the item moves against its backdrop (any of its parents moving or resizing) or the backdrop changes.
void GlassBlur::watch()
{
    for (const QMetaObject::Connection &c : m_watch)
        disconnect(c);
    m_watch.clear();
    for (QQuickItem *p = parentItem(); p; p = p->parentItem()) {
        m_watch << connect(p, &QQuickItem::xChanged, this, &GlassBlur::rebuild);
        m_watch << connect(p, &QQuickItem::yChanged, this, &GlassBlur::rebuild);
        m_watch << connect(p, &QQuickItem::parentChanged, this, [this] { watch(); rebuild(); });
    }
    if (m_backdrop) {
        m_watch << connect(m_backdrop, &QQuickItem::widthChanged, this, &GlassBlur::rebuild);
        m_watch << connect(m_backdrop, &QQuickItem::heightChanged, this, &GlassBlur::rebuild);
        m_watch << connect(m_backdrop, &QQuickItem::yChanged, this, &GlassBlur::rebuild);
        m_watch << connect(m_backdrop, SIGNAL(paintedGeometryChanged()), this, SLOT(rebuild()));
        m_watch << connect(m_backdrop, SIGNAL(sourceChanged(QUrl)), this, SLOT(rebuild()));
    }
}

void GlassBlur::rebuild()
{
    m_glass = QImage();
    const double dpr = device_ratio(this);
    // the glass itself: this item less blurMax on every side (that border carries the blur's faint spill)
    const double margin = m_blurMax;
    const QSizeF glass(width() - 2 * margin, height() - 2 * margin);
    const QSize content(int(std::lround(glass.width() * dpr)), int(std::lround(glass.height() * dpr)));
    const int pad = int(std::lround(margin * dpr));
    if (m_backdrop && !content.isEmpty()) {
        const QUrl url = m_backdrop->property("source").toUrl();
        if (url != m_pictureUrl) {
            m_pictureUrl = url;
            m_picture = load_picture(url);
        }
        // the backdrop is an Image (fill mode PreserveAspectFit): the picture at its painted size, centred in it
        const double pw = m_backdrop->property("paintedWidth").toDouble();
        const double ph = m_backdrop->property("paintedHeight").toDouble();
        if (!m_picture.isNull() && pw > 0 && ph > 0) {
            // where the glass lies on the backdrop's picture. The backdrop's own position counts too: the glass has
            // always shown the picture as if the backdrop sat at its parent's origin (the Hero's art is moved up by
            // about 1 %; the cards showed the part 1 % lower), and that is kept.
            const QPointF at = mapToItem(m_backdrop, QPointF(margin, margin)) + m_backdrop->position() -
                               QPointF((m_backdrop->width() - pw) / 2, (m_backdrop->height() - ph) / 2);
            const double k = m_picture.width() / pw;   // picture pixels per backdrop pixel
            const QRectF area(at.x() * k, at.y() * k, glass.width() * k, glass.height() * k);
            m_glass = blurred_part(m_picture, area, content, m_blur * m_blurMax * dpr, 0, pad);
            // the rounded corners: the glass's shape, its edge rows and columns carried on outwards over the border
            QImage shape(content, QImage::Format_ARGB32_Premultiplied);
            shape.fill(Qt::transparent);
            QPainter painter(&shape);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::black);
            painter.drawRoundedRect(QRectF(0, 0, content.width(), content.height()), m_radius * dpr, m_radius * dpr);
            painter.end();
            for (int y = 0; y < m_glass.height(); ++y) {
                QRgb *line = reinterpret_cast<QRgb *>(m_glass.scanLine(y));
                const QRgb *mask = reinterpret_cast<const QRgb *>(
                    shape.constScanLine(std::clamp(y - pad, 0, content.height() - 1)));
                for (int x = 0; x < m_glass.width(); ++x) {
                    const int a = qAlpha(mask[std::clamp(x - pad, 0, content.width() - 1)]);
                    const QRgb c = line[x];
                    line[x] = qRgba(qRed(c) * a / 255, qGreen(c) * a / 255, qBlue(c) * a / 255, qAlpha(c) * a / 255);
                }
            }
            m_glass.setDevicePixelRatio(dpr);
        }
    }
    update();
}

void GlassBlur::paint(QPainter *painter)
{
    if (!m_glass.isNull())
        painter->drawImage(QPointF(0, 0), m_glass);
}

// ---- MaskCover

MaskCover::MaskCover(QQuickItem *parent) : QQuickPaintedItem(parent) {}

void MaskCover::setBackdrop(FrostedImage *item)
{
    if (item == m_backdrop)
        return;
    m_backdrop = item;
    watch();
    emit changed();
    update();
}

void MaskCover::setBase(const QColor &c)
{
    if (c == m_base)
        return;
    m_base = c;
    emit changed();
    update();
}

void MaskCover::setTint(const QColor &c)
{
    if (c == m_tint)
        return;
    m_tint = c;
    emit changed();
    update();
}

void MaskCover::setMaskItem(QQuickItem *item)
{
    if (item == m_mask)
        return;
    m_mask = item;
    watch();
    emit changed();
    update();
}

// Repaints when a shape of the mask moves or resizes, the mask gains or loses one, or the background picture changes.
void MaskCover::watch()
{
    for (const QMetaObject::Connection &c : m_watch)
        disconnect(c);
    m_watch.clear();
    const auto repaint = [this] { update(); };
    if (m_backdrop)
        m_watch << connect(m_backdrop, &FrostedImage::frameChanged, this, repaint);
    if (!m_mask)
        return;
    m_watch << connect(m_mask, &QQuickItem::childrenChanged, this, [this] { watch(); update(); });
    for (QQuickItem *shape : m_mask->childItems()) {
        m_watch << connect(shape, &QQuickItem::xChanged, this, repaint);
        m_watch << connect(shape, &QQuickItem::yChanged, this, repaint);
        m_watch << connect(shape, &QQuickItem::widthChanged, this, repaint);
        m_watch << connect(shape, &QQuickItem::heightChanged, this, repaint);
    }
}

void MaskCover::paint(QPainter *painter)
{
    const double dpr = device_ratio(this);
    const QSize size(int(std::lround(width() * dpr)), int(std::lround(height() * dpr)));
    if (size.isEmpty())
        return;
    // what lies behind the page: the window's colour, the background picture, the tint
    QImage cover(size, QImage::Format_ARGB32_Premultiplied);
    cover.fill(m_base);
    QPainter p(&cover);
    if (m_backdrop && !m_backdrop->frame().isNull()) {
        const QPointF at = mapToItem(m_backdrop, QPointF(0, 0)) * dpr;
        QImage frame = m_backdrop->frame();   // a shallow copy, drawn pixel for pixel
        frame.setDevicePixelRatio(1);
        p.drawImage(QPoint(-int(std::lround(at.x())), -int(std::lround(at.y()))), frame);
    }
    p.fillRect(cover.rect(), m_tint);
    p.end();
    // cut out every shape of the mask: there the page shows. A pixel a shape touches at all shows the page in full (the
    // hard edge MultiEffect's mask had at its default thresholds).
    if (m_mask) {
        QImage shapes(size, QImage::Format_Alpha8);
        shapes.fill(0);
        QPainter s(&shapes);
        s.setRenderHint(QPainter::Antialiasing);
        s.setPen(Qt::NoPen);
        s.setBrush(Qt::black);
        for (QQuickItem *shape : m_mask->childItems()) {
            if (shape->width() <= 0 || shape->height() <= 0)
                continue;
            const QRectF r = shape->mapRectToItem(this, QRectF(0, 0, shape->width(), shape->height()));
            const double radius = shape->property("radius").toDouble() * dpr;
            s.drawRoundedRect(QRectF(r.x() * dpr, r.y() * dpr, r.width() * dpr, r.height() * dpr), radius, radius);
        }
        s.end();
        for (int y = 0; y < size.height(); ++y) {
            const uchar *in = shapes.constScanLine(y);
            QRgb *line = reinterpret_cast<QRgb *>(cover.scanLine(y));
            for (int x = 0; x < size.width(); ++x)
                if (in[x])
                    line[x] = 0;
        }
    }
    cover.setDevicePixelRatio(dpr);
    painter->drawImage(QPointF(0, 0), cover);
}
