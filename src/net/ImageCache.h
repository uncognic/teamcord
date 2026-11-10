#pragma once

#include <QCache>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QSet>

namespace tc {

class Http;

// avatars, icons and emoji from the cdn. decoded images in memory, the downloaded files on disk.
// cdn urls carry the image's hash, so a cached file never goes stale
class ImageCache : public QObject
{
    Q_OBJECT
public:
    explicit ImageCache(Http *http, QObject *parent = nullptr);

    // the image scaled to size logical px for a screen with this pixel ratio. null while it
    // downloads (loaded() fires when it's ready) or if it couldn't be fetched
    QPixmap get(const QString &url, int size, qreal dpr);
    // same, stretched to this size, so pass one with the image's aspect ratio
    QPixmap get(const QString &url, QSize size, qreal dpr);
    // the file as downloaded, for what needs more than the first frame. empty while it
    // downloads (loaded() fires) or if it couldn't be fetched
    QByteArray data(const QString &url);
    // everything decoded and on disk goes, it's fetched again as needed
    void clear();
    // what's on disk now, in bytes
    qint64 diskUsage() const;

signals:
    void loaded(const QString &url);

private:
    // decoded, from memory or the disk cache. null when we don't have it yet
    QImage original(const QString &url);
    void fetch(const QString &url);
    QString diskPath(const QString &url) const;
    void pruneDisk();
    // memory and disk limits from the preferences
    void applyLimits();

    Http *http;
    QString dir;
    QCache<QString, QImage> originals; // cost in KiB
    QCache<QString, QPixmap> scaled;   // cost in KiB
    QSet<QString> pending;
    QHash<QString, qint64> failedUntil; // msecs since epoch, retry after that
};

} // namespace tc
