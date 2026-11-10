#pragma once

#include <QCache>
#include <QElapsedTimer>
#include <QObject>
#include <QPixmap>
#include <QTimer>

namespace tc {

// animated custom emoji: a gif's frames, picked by one clock so every copy of an emoji moves
// together. it ticks only while something animated was drawn lately and a frame changed, so a
// screen without any costs nothing
class Animations : public QObject
{
    Q_OBJECT
public:
    static Animations &instance();

    // the frame to draw now, null while the gif downloads
    QPixmap frame(const QString &url, int size, qreal dpr);
    // the preference, and for "while active" whether we are
    static bool enabled();

signals:
    // a frame changed, draw again whatever has animated emoji in it
    void tick();

private:
    Animations();
    struct Anim {
        QList<QPixmap> frames;
        QList<int> ends; // when each frame is over, ms into the loop
        qint64 lastAsked = 0;
        int lastShown = -1;
    };
    int frameAt(const Anim &a, qint64 now) const;
    void onTimer();

    QCache<QString, Anim> anims; // cost in KiB
    QTimer timer;
    QElapsedTimer clock;
};

} // namespace tc
