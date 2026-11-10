#include "ui/ImageViewer.h"

#include "net/ImageCache.h"
#include "ui/Avatars.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QStandardPaths>
#include <QToolButton>
#include <QUrl>
#include <QWheelEvent>

#include <cmath>

namespace tc {

namespace {

constexpr qreal MinZoom = 0.05;
constexpr qreal MaxZoom = 16;

} // namespace

ImageViewer::ImageViewer(const QList<ViewImage> &list, int index, QWidget *parent)
    : QWidget(parent, Qt::Window), images(list)
{
    setAttribute(Qt::WA_DeleteOnClose);
    const auto &c = theme::colors();
    setAutoFillBackground(true);
    QPalette pal = palette();
    pal.setColor(QPalette::Window, QColor(0x11, 0x11, 0x11));
    setPalette(pal);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    // a strip along the bottom: where we are, what it is, what can be done
    bar = new QWidget(this);
    bar->setAutoFillBackground(true);
    QPalette bp = bar->palette();
    bp.setColor(QPalette::Window, c.window);
    bar->setPalette(bp);
    auto *row = new QHBoxLayout(bar);
    row->setContentsMargins(6, 3, 6, 3);
    const auto button = [this, row](const QString &icon, const QString &tip, auto fn) {
        auto *b = new QToolButton(bar);
        if (!icon.isEmpty())
            b->setIcon(icons::get(icon));
        else
            b->setText(tip);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QToolButton::clicked, this, fn);
        row->addWidget(b);
        return b;
    };
    prevBtn = button(QStringLiteral("left"), tr("Previous (Left)"), [this] { showImage(at - 1); });
    nextBtn = button(QStringLiteral("right"), tr("Next (Right)"), [this] { showImage(at + 1); });
    info = new QLabel(bar);
    info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    row->addWidget(info, 1);
    button(QString(), tr("Fit"), [this] {
        fit = true;
        pan = {};
        update();
        updateInfo();
    });
    button(QString(), tr("1:1"), [this] { setZoom(1, canvas().center()); });
    button(QString(), tr("Copy"), [this] { copy(); });
    button(QString(), tr("Save..."), [this] { save(); });
    button(QString(), tr("Open in Browser"), [this] {
        if (at >= 0 && at < images.size())
            QDesktopServices::openUrl(QUrl(images.at(at).url));
    });

    if (ImageCache *cache = avatars::imageCache())
        connect(cache, &ImageCache::loaded, this, [this](const QString &url) {
            if (url == shownUrl())
                reload();
        });

    // most of the screen, less for something small
    const QRect area = (parent ? parent->screen() : QGuiApplication::primaryScreen())->availableGeometry();
    QSize want = QSize(area.width() * 4 / 5, area.height() * 4 / 5);
    if (index >= 0 && index < images.size() && images.at(index).width > 0) {
        const ViewImage &first = images.at(index);
        const QSize natural(first.width + 40, first.height + 80);
        want = want.boundedTo(natural.expandedTo(QSize(480, 320)));
    }
    resize(want);
    move(area.center() - rect().center());
    showImage(index);
}

QRect ImageViewer::canvas() const
{
    return QRect(0, 0, width(), height() - bar->height());
}

QString ImageViewer::shownUrl() const
{
    if (at < 0 || at >= images.size())
        return {};
    const ViewImage &img = images.at(at);
    if (img.proxyUrl.isEmpty() || img.width <= 0 || img.height <= 0)
        return img.url;
    // the screen's worth of it, so a 50 megapixel photo doesn't come down whole
    const QScreen *s = screen();
    const qreal dpr = devicePixelRatioF();
    QSize px(img.width, img.height);
    const QSize screenPx = s ? s->size() * dpr : QSize(1920, 1080);
    if (px.width() > screenPx.width() || px.height() > screenPx.height())
        px.scale(screenPx, Qt::KeepAspectRatio);
    const QChar sep = img.proxyUrl.contains(QLatin1Char('?')) ? QLatin1Char('&') : QLatin1Char('?');
    return img.proxyUrl + sep + QStringLiteral("width=%1&height=%2").arg(px.width()).arg(px.height());
}

void ImageViewer::showImage(int index)
{
    if (images.isEmpty())
        return;
    at = qBound(0, index, int(images.size()) - 1);
    fit = true;
    pan = {};
    pm = {};
    reload();
    setWindowTitle(images.at(at).name.isEmpty() ? tr("Image") : images.at(at).name);
    QWidget::show();
    raise();
    activateWindow();
}

void ImageViewer::reload()
{
    ImageCache *cache = avatars::imageCache();
    const ViewImage &img = images.at(at);
    // asked at its own pixel size, get() hands back the decoded picture as it is
    QSize logical(img.width, img.height);
    const QString url = shownUrl();
    if (logical.isEmpty())
        logical = QSize(1024, 1024);
    const qreal dpr = devicePixelRatioF();
    const QSize screenPx = screen() ? screen()->size() * dpr : QSize(1920, 1080);
    if (logical.width() > screenPx.width() || logical.height() > screenPx.height())
        logical.scale(screenPx, Qt::KeepAspectRatio);
    pm = cache ? cache->get(url, QSizeF(logical / dpr).toSize(), dpr) : QPixmap();
    update();
    updateInfo();
}

void ImageViewer::updateInfo()
{
    const ViewImage &img = images.at(at);
    QStringList parts;
    if (images.size() > 1)
        parts << tr("%1 of %2").arg(at + 1).arg(images.size());
    if (!img.name.isEmpty())
        parts << img.name;
    if (img.width > 0)
        parts << QStringLiteral("%1 x %2").arg(img.width).arg(img.height);
    if (pm.isNull())
        parts << tr("loading...");
    else
        parts << QStringLiteral("%1%").arg(qRound((fit ? fitZoom() : zoom) * 100));
    info->setText(parts.join(QStringLiteral("   ")));
    prevBtn->setEnabled(at > 0);
    nextBtn->setEnabled(at + 1 < images.size());
    prevBtn->setVisible(images.size() > 1);
    nextBtn->setVisible(images.size() > 1);
}

qreal ImageViewer::fitZoom() const
{
    // zoom is in the original's pixels: 1 is actual size
    const ViewImage &img = images.at(at);
    const QSizeF natural = img.width > 0 ? QSizeF(img.width, img.height) : pm.deviceIndependentSize();
    if (natural.isEmpty())
        return 1;
    const QRect c = canvas().adjusted(8, 8, -8, -8);
    return qMin<qreal>(1, qMin(c.width() / natural.width(), c.height() / natural.height()));
}

QRectF ImageViewer::imageRect() const
{
    const ViewImage &img = images.at(at);
    const QSizeF natural = img.width > 0 ? QSizeF(img.width, img.height) : pm.deviceIndependentSize();
    const qreal z = fit ? fitZoom() : zoom;
    const QSizeF s = natural * z;
    const QPointF center = QRectF(canvas()).center() + (fit ? QPointF() : pan);
    return QRectF(center - QPointF(s.width() / 2, s.height() / 2), s);
}

void ImageViewer::setZoom(qreal z, const QPointF &around)
{
    const qreal before = fit ? fitZoom() : zoom;
    z = qBound(MinZoom, z, MaxZoom);
    // keep the point under the pointer where it is
    const QPointF center = QRectF(canvas()).center() + (fit ? QPointF() : pan);
    const QPointF rel = (around - center) / before;
    pan = around - QRectF(canvas()).center() - rel * z;
    zoom = z;
    fit = false;
    update();
    updateInfo();
}

void ImageViewer::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(0x11, 0x11, 0x11));
    if (pm.isNull()) {
        p.setPen(theme::colors().textMuted);
        p.drawText(canvas(), Qt::AlignCenter, tr("Loading..."));
        return;
    }
    // smooth when shrinking, sharp pixels when looking closely
    p.setRenderHint(QPainter::SmoothPixmapTransform, (fit ? fitZoom() : zoom) < 2);
    p.setClipRect(canvas());
    p.drawPixmap(imageRect(), pm, QRectF(QPointF(0, 0), pm.size()));
}

void ImageViewer::resizeEvent(QResizeEvent *)
{
    const int h = bar->sizeHint().height();
    bar->setGeometry(0, height() - h, width(), h);
    updateInfo();
}

void ImageViewer::wheelEvent(QWheelEvent *e)
{
    const qreal steps = e->angleDelta().y() / 120.0;
    if (steps == 0)
        return;
    setZoom((fit ? fitZoom() : zoom) * std::pow(1.25, steps), e->position());
}

void ImageViewer::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && canvas().contains(e->position().toPoint())) {
        dragging = true;
        dragFrom = e->position().toPoint();
        setCursor(Qt::ClosedHandCursor);
    }
}

void ImageViewer::mouseMoveEvent(QMouseEvent *e)
{
    if (!dragging)
        return;
    if (fit) {
        // a drag from the fitted view starts panning at that zoom
        zoom = fitZoom();
        fit = false;
        pan = {};
    }
    pan += e->position().toPoint() - dragFrom;
    dragFrom = e->position().toPoint();
    update();
}

void ImageViewer::mouseReleaseEvent(QMouseEvent *)
{
    dragging = false;
    unsetCursor();
}

void ImageViewer::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (!canvas().contains(e->position().toPoint()))
        return;
    if (fit && fitZoom() < 1) {
        setZoom(1, e->position());
    } else {
        fit = true;
        pan = {};
        update();
        updateInfo();
    }
}

void ImageViewer::keyPressEvent(QKeyEvent *e)
{
    if (e->matches(QKeySequence::Copy)) {
        copy();
        return;
    }
    if (e->matches(QKeySequence::Save)) {
        save();
        return;
    }
    switch (e->key()) {
    case Qt::Key_Escape:
        close();
        return;
    case Qt::Key_Left:
        showImage(at - 1);
        return;
    case Qt::Key_Right:
        showImage(at + 1);
        return;
    case Qt::Key_Plus:
    case Qt::Key_Equal:
        setZoom((fit ? fitZoom() : zoom) * 1.25, canvas().center());
        return;
    case Qt::Key_Minus:
        setZoom((fit ? fitZoom() : zoom) / 1.25, canvas().center());
        return;
    case Qt::Key_0:
        fit = true;
        pan = {};
        update();
        updateInfo();
        return;
    case Qt::Key_1:
        setZoom(1, canvas().center());
        return;
    default:
        QWidget::keyPressEvent(e);
    }
}

void ImageViewer::copy()
{
    if (!pm.isNull())
        QGuiApplication::clipboard()->setPixmap(pm);
}

void ImageViewer::save()
{
    const ViewImage img = images.at(at);
    QString name = img.name.isEmpty() ? QUrl(img.url).fileName() : img.name;
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    const QString path = QFileDialog::getSaveFileName(this, tr("Save Image"), dir + QLatin1Char('/') + name);
    if (path.isEmpty())
        return;
    ImageCache *cache = avatars::imageCache();
    if (!cache)
        return;
    // the original file as it was posted, downloaded if we only have the smaller copy
    const auto write = [path](const QByteArray &bytes) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly))
            f.write(bytes);
    };
    const QByteArray bytes = cache->data(img.url);
    if (!bytes.isEmpty()) {
        write(bytes);
        return;
    }
    auto *conn = new QMetaObject::Connection;
    *conn = connect(cache, &ImageCache::loaded, cache, [cache, url = img.url, write, conn](const QString &done) {
        if (done != url)
            return;
        write(cache->data(url));
        QObject::disconnect(*conn);
        delete conn;
    });
}

} // namespace tc
