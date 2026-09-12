#include "net/ImageCache.h"

#include "net/Http.h"
#include "net/Identity.h"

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
#include <memory>

namespace tc {

namespace {

constexpr int MemoryKiB = 64 * 1024; // per cache, decoded pixels add up fast
constexpr qint64 DiskBytes = 200LL * 1024 * 1024;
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
    originals.setMaxCost(MemoryKiB);
    scaled.setMaxCost(MemoryKiB);
    QDir().mkpath(dir);
    // trim once per run, off the startup path
    QTimer::singleShot(5000, this, &ImageCache::pruneDisk);
}

QPixmap ImageCache::get(const QString &url, int size, qreal dpr)
{
    if (url.isEmpty() || size <= 0)
        return {};

    const int px = qRound(size * dpr);
    const QString key = url + QLatin1Char('@') + QString::number(px);
    if (const QPixmap *pm = scaled.object(key))
        return *pm;

    const QImage *img = original(url);
    if (!img) {
        fetch(url);
        return {};
    }

    QPixmap pm = QPixmap::fromImage(img->scaled(px, px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    pm.setDevicePixelRatio(dpr);
    scaled.insert(key, new QPixmap(pm), qMax(1, px * px * 4 / 1024));
    return pm;
}

const QImage *ImageCache::original(const QString &url)
{
    if (const QImage *img = originals.object(url))
        return img;

    // fell out of memory or never loaded this run, try the disk
    QFile f(diskPath(url));
    if (!f.open(QIODevice::ReadOnly))
        return nullptr;
    auto img = std::make_unique<QImage>();
    if (!img->loadFromData(f.readAll())) {
        f.close();
        f.remove();
        return nullptr;
    }
    f.close();
    // touch it so pruning drops the least recently used files first
    if (f.open(QIODevice::ReadWrite))
        f.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);

    const int cost = costKiB(*img);
    QImage *raw = img.release();
    if (!originals.insert(url, raw, cost))
        return nullptr; // bigger than the whole cache, insert already deleted it
    return raw;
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

void ImageCache::pruneDisk()
{
    QFileInfoList files = QDir(dir).entryInfoList(QDir::Files);
    qint64 total = 0;
    for (const QFileInfo &fi : files)
        total += fi.size();
    if (total <= DiskBytes)
        return;

    // oldest first, delete until we're back under 3/4 of the limit so this doesn't run every time
    std::sort(files.begin(), files.end(),
              [](const QFileInfo &a, const QFileInfo &b) { return a.lastModified() < b.lastModified(); });
    for (const QFileInfo &fi : files) {
        if (total <= DiskBytes * 3 / 4)
            break;
        if (QFile::remove(fi.filePath()))
            total -= fi.size();
    }
}

} // namespace tc
