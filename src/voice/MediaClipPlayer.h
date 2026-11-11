#pragma once

#include "ui/ClipPlayer.h"

class QAudioOutput;
class QMediaPlayer;

namespace tc {

// the clip player, with qt multimedia (ffmpeg underneath plays discord's ogg opus)
class MediaClipPlayer : public ClipPlayer
{
    Q_OBJECT
public:
    explicit MediaClipPlayer(QObject *parent = nullptr);

    void toggle(const QString &url) override;
    void seek(const QString &url, double fraction) override;
    bool isPlaying(const QString &url) const override;
    qint64 position(const QString &url) const override;

private:
    QMediaPlayer *player;
    QAudioOutput *output;
    QString current;
    double pendingSeek = -1; // asked before the length was known
};

} // namespace tc
