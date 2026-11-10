#include "net/ImageCache.h"

#include "net/Http.h"
#include "net/Identity.h"
#include "model/Prefs.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <limits>

namespace tc {

namespace {

// decoded pixels add up fast, and everything is on disk too, so a miss costs a decode not a download.
// originals only matter until they're scaled, so they get a quarter of the memory budget
constexpr qint64 RetryMs = 60 * 1000; // after a network failure. http errors stay failed

int costKiB(const QImage &img)
{
    return int(qMax<qsizetype>(1, img.sizeInBytes() / 1024));
}

} // namespace

ImageCache::ImageCache(Http *http, QObject *parent)
    : QObject(parent),
      http(http),
      dir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/images"))
{
    applyLimits();
    connect(&Prefs::instance(), &Prefs::changed, this, [this](Prefs::Key k) {
        if (k == Prefs::ImageMemoryMB || k == Prefs::ImageDiskMB) {
            applyLimits();
            pruneDisk();
        }
    });
    QDir().mkpath(dir);
    // trim once per run, off the startup path
    QTimer::singleShot(5000, this, &ImageCache::pruneDisk);
}

QPixmap ImageCache::get(const QString &url, int size, qreal dpr)
{
    return get(url, QSize(size, size), dpr);
}

QPixmap ImageCache::get(const QString &url, QSize size, qreal dpr)
{
    if (url.isEmpty() || size.isEmpty())
        return {};

    const QSize px(qRound(size.width() * dpr), qRound(size.height() * dpr));
    const QString key = QStringLiteral("%1@%2x%3").arg(url).arg(px.width()).arg(px.height());
    if (const QPixmap *pm = scaled.object(key))
        return *pm;

    const QImage img = original(url);
    if (img.isNull()) {
        fetch(url);
        return {};
    }

    const bool sameSize = img.size() == px;
    QPixmap pm = QPixmap::fromImage(sameSize ? img : img.scaled(px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    pm.setDevicePixelRatio(dpr);
    scaled.insert(key, new QPixmap(pm), qMax(1, px.width() * px.height() * 4 / 1024));
    // already the size it's shown at (discord's proxy sizes thumbnails for us): the shown copy is
    // all there is to keep, the same pixels twice would only cost memory
    if (sameSize)
        originals.remove(url);
    return pm;
}

QImage ImageCache::original(const QString &url)
{
    if (const QImage *img = originals.object(url))
        return *img;

    // fell out of memory or never loaded this run, try the disk
    QFile f(diskPath(url));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QImage img;
    if (!img.loadFromData(f.readAll())) {
        f.close();
        f.remove();
        return {};
    }
    f.close();
    // touch it so pruning drops the least recently used files first
    if (f.open(QIODevice::ReadWrite))
        f.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);

    // one bigger than the whole cache isn't kept, but this caller still gets it to scale
    originals.insert(url, new QImage(img), costKiB(img));
    return img;
}

QByteArray ImageCache::data(const QString &url)
{
    QFile f(diskPath(url));
    if (f.open(QIODevice::ReadOnly))
        return f.readAll();
    fetch(url);
    return {};
}

void ImageCache::fetch(const QString &url)
{
    if (pending.contains(url))
        return;
    const auto failed = failedUntil.constFind(url);
    if (failed != failedUntil.constEnd() && QDateTime::currentMSecsSinceEpoch() < failed.value())
        return;

    pending.insert(url);
    HttpRequest req;
    req.url = url.toUtf8();
    req.headers = {
        "User-Agent: " + Identity::instance().userAgent().toUtf8(),
        "Accept: image/png,image/jpeg,image/gif;q=0.9,*/*;q=0.8",
    };
    http->send(std::move(req), [this, url](const HttpResponse &r) {
        pending.remove(url);
        QImage img;
        if (!r.error.isEmpty() || r.status != 200 || !img.loadFromData(r.body)) {
            // the query holds the signature, leave it out
            qWarning("image failed: %s status %d, %lld bytes starting %s %s", qPrintable(url.section(QLatin1Char('?'), 0, 0)),
                     r.status, qint64(r.body.size()), r.body.left(8).toHex(' ').constData(), qPrintable(r.error));
            // a dropped connection is worth another try later, a 404 isn't
            const bool transient = r.status == 0 || r.status == 429 || r.status >= 500;
            failedUntil.insert(url, transient ? QDateTime::currentMSecsSinceEpoch() + RetryMs
                                              : std::numeric_limits<qint64>::max());
            return;
        }
        failedUntil.remove(url);

        QSaveFile out(diskPath(url));
        if (out.open(QIODevice::WriteOnly)) {
            out.write(r.body);
            out.commit();
        }
        const int cost = costKiB(img);
        originals.insert(url, new QImage(std::move(img)), cost);
        emit loaded(url);
    });
}

QString ImageCache::diskPath(const QString &url) const
{
    const QByteArray hash = QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha1).toHex();
    return dir + QLatin1Char('/') + QString::fromLatin1(hash);
}

void ImageCache::applyLimits()
{
    const int kib = qBound(8, prefInt(Prefs::ImageMemoryMB), 1024) * 1024;
    originals.setMaxCost(kib / 4);
    scaled.setMaxCost(kib - kib / 4);
}

void ImageCache::clear()
{
    originals.clear();
    scaled.clear();
    failedUntil.clear();
    for (const QFileInfo &fi : QDir(dir).entryInfoList(QDir::Files))
        QFile::remove(fi.filePath());
    // views draw letters until things come back
    emit loaded(QString());
}

qint64 ImageCache::diskUsage() const
{
    qint64 total = 0;
    for (const QFileInfo &fi : QDir(dir).entryInfoList(QDir::Files))
        total += fi.size();
    return total;
}

void ImageCache::pruneDisk()
{
    QFileInfoList files = QDir(dir).entryInfoList(QDir::Files);
    qint64 total = 0;
    for (const QFileInfo &fi : files)
        total += fi.size();
    const qint64 limit = qint64(qBound(20, prefInt(Prefs::ImageDiskMB), 5000)) * 1024 * 1024;
    if (total <= limit)
        return;

    // oldest first, delete until we're back under 3/4 of the limit so this doesn't run every time
    std::sort(files.begin(), files.end(),
              [](const QFileInfo &a, const QFileInfo &b) { return a.lastModified() < b.lastModified(); });
    for (const QFileInfo &fi : files) {
        if (total <= limit * 3 / 4)
            break;
        if (QFile::remove(fi.filePath()))
            total -= fi.size();
    }
}

} // namespace tc
