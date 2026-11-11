#pragma once

#include <QObject>
#include <QString>

namespace tc {

// plays sound attachments (voice messages, audio files) in the chat. one at a time. the real one
// needs qt multimedia and comes with voice support, set at startup; without it there's none and
// audio attachments open in the browser like any file
class ClipPlayer : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    static ClipPlayer *instance();
    static void setInstance(ClipPlayer *player);

    // play it from the start, or from where it was paused. or pause it if it's the one playing
    virtual void toggle(const QString &url) = 0;
    // to this fraction of the way through, playing
    virtual void seek(const QString &url, double fraction) = 0;
    virtual bool isPlaying(const QString &url) const = 0;
    // ms into it, 0 when it isn't the current one
    virtual qint64 position(const QString &url) const = 0;

signals:
    // something to repaint: playing, paused, moved along
    void changed();
};

} // namespace tc
