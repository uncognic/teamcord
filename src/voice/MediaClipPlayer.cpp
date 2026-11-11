#include "voice/MediaClipPlayer.h"

#include "model/Prefs.h"

#include <QAudioDevice>
#include <QAudioOutput>
#include <QMediaDevices>
#include <QMediaPlayer>
#include <QUrl>

namespace tc {

MediaClipPlayer::MediaClipPlayer(QObject *parent)
    : ClipPlayer(parent), player(new QMediaPlayer(this)), output(new QAudioOutput(this))
{
    player->setAudioOutput(output);
    connect(player, &QMediaPlayer::positionChanged, this, &ClipPlayer::changed);
    connect(player, &QMediaPlayer::playbackStateChanged, this, &ClipPlayer::changed);
    connect(player, &QMediaPlayer::durationChanged, this, [this](qint64 length) {
        if (pendingSeek >= 0 && length > 0) {
            player->setPosition(qint64(pendingSeek * double(length)));
            pendingSeek = -1;
        }
    });
    // finished: back to the start, so the next click plays it again
    connect(player, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus s) {
        if (s == QMediaPlayer::EndOfMedia) {
            current.clear();
            emit changed();
        }
    });
}

void MediaClipPlayer::toggle(const QString &url)
{
    if (url == current) {
        if (player->playbackState() == QMediaPlayer::PlayingState)
            player->pause();
        else
            player->play();
        return;
    }
    // on the call's speakers, if one's picked
    const QString want = Prefs::instance().value(Prefs::VoiceOutputDevice).toString();
    QAudioDevice device = QMediaDevices::defaultAudioOutput();
    for (const QAudioDevice &d : QMediaDevices::audioOutputs())
        if (!want.isEmpty() && QString::fromUtf8(d.id()) == want)
            device = d;
    output->setDevice(device);
    current = url;
    pendingSeek = -1;
    player->setSource(QUrl(url));
    player->play();
    emit changed();
}

void MediaClipPlayer::seek(const QString &url, double fraction)
{
    if (url != current)
        toggle(url);
    fraction = std::clamp(fraction, 0.0, 1.0);
    if (player->duration() > 0)
        player->setPosition(qint64(fraction * double(player->duration())));
    else
        pendingSeek = fraction;
    if (player->playbackState() != QMediaPlayer::PlayingState)
        player->play();
}

bool MediaClipPlayer::isPlaying(const QString &url) const
{
    return url == current && player->playbackState() == QMediaPlayer::PlayingState;
}

qint64 MediaClipPlayer::position(const QString &url) const
{
    return url == current ? player->position() : 0;
}

} // namespace tc
