#include "voice/Sounds.h"

#include "model/Prefs.h"

#include <QAudioDevice>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QMediaDevices>
#include <QAudioOutput>
#include <QMediaPlayer>
#include <QSoundEffect>
#include <QStandardPaths>
#include <QUrl>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace tc::sounds {

namespace {

constexpr int Rate = 48000;

struct Note {
    double freq; // 0: a rest
    int ms;
    double level = 1.0;
};

// soft sine notes with a quick attack and a decay, so nothing clicks
QByteArray render(const QList<Note> &notes)
{
    QByteArray pcm;
    for (const Note &n : notes) {
        const int count = Rate * n.ms / 1000;
        const int start = int(pcm.size());
        pcm.resize(start + count * 2);
        for (int i = 0; i < count; ++i) {
            double v = 0;
            if (n.freq > 0) {
                const double t = double(i) / Rate;
                const double attack = std::min(1.0, i / (Rate * 0.006));
                const double release = std::min(1.0, (count - i) / (Rate * 0.012));
                const double decay = std::exp(-t * 7.0);
                const double tone = std::sin(2 * std::numbers::pi * n.freq * t) + 0.25 * std::sin(4 * std::numbers::pi * n.freq * t);
                v = tone / 1.25 * attack * release * (0.35 + 0.65 * decay) * n.level * 0.6;
            }
            qToLittleEndian<qint16>(qint16(std::lround(v * 32767)), pcm.data() + start + i * 2);
        }
    }
    // a 16 bit mono wav
    QByteArray wav("RIFF", 4);
    const auto u32 = [&wav](quint32 x) {
        char b[4];
        qToLittleEndian(x, b);
        wav.append(b, 4);
    };
    const auto u16 = [&wav](quint16 x) {
        char b[2];
        qToLittleEndian(x, b);
        wav.append(b, 2);
    };
    u32(quint32(36 + pcm.size()));
    wav += "WAVEfmt ";
    u32(16);
    u16(1);
    u16(1);
    u32(Rate);
    u32(Rate * 2);
    u16(2);
    u16(16);
    wav += "data";
    u32(quint32(pcm.size()));
    return wav + pcm;
}

constexpr int Ring = 100;
constexpr int Message = 101;

QList<Note> notesFor(int which)
{
    switch (which) {
    case int(Cue::Joined): return { { 587.33, 90 }, { 880.0, 160 } };
    case int(Cue::Left): return { { 880.0, 90 }, { 587.33, 160 } };
    case int(Cue::SomeoneJoined): return { { 659.25, 70, 0.6 }, { 987.77, 120, 0.6 } };
    case int(Cue::SomeoneLeft): return { { 987.77, 70, 0.6 }, { 659.25, 120, 0.6 } };
    case int(Cue::Muted): return { { 523.25, 45, 0.7 }, { 392.0, 70, 0.7 } };
    case int(Cue::Unmuted): return { { 392.0, 45, 0.7 }, { 523.25, 70, 0.7 } };
    case int(Cue::Deafened): return { { 440.0, 60, 0.7 }, { 329.63, 60, 0.7 }, { 261.63, 90, 0.7 } };
    case int(Cue::Undeafened): return { { 261.63, 60, 0.7 }, { 329.63, 60, 0.7 }, { 440.0, 90, 0.7 } };
    case Message: return { { 1046.5, 60, 0.6 }, { 1318.5, 110, 0.6 } };
    default: // ringing: two short rings, then a pause, looped
        return { { 784.0, 180 }, { 987.77, 180 }, { 0, 120 }, { 784.0, 180 }, { 987.77, 180 }, { 0, 1400 } };
    }
}


QSoundEffect *effect(int which)
{
    static QHash<int, QSoundEffect *> made;
    if (QSoundEffect *e = made.value(which))
        return e;
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/sounds");
    QDir().mkpath(dir);
    const QString path = dir + QStringLiteral("/%1.wav").arg(which);
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(render(notesFor(which)));
    f.close();
    auto *e = new QSoundEffect(qApp);
    e->setSource(QUrl::fromLocalFile(path));
    made.insert(which, e);
    return e;
}

void start(QSoundEffect *e, int loops)
{
    // the call's speakers, or the system's when listening's off
    const QString want = Prefs::instance().value(Prefs::VoiceOutputDevice).toString();
    QAudioDevice device = QMediaDevices::defaultAudioOutput();
    for (const QAudioDevice &d : QMediaDevices::audioOutputs())
        if (!want.isEmpty() && QString::fromUtf8(d.id()) == want)
            device = d;
    if (e->audioDevice() != device)
        e->setAudioDevice(device);
    e->setVolume(float(std::clamp(Prefs::instance().value(Prefs::SoundVolume).toInt(), 0, 100)) / 100.0f);
    e->setLoopCount(loops);
    e->play();
}

} // namespace

void play(Cue cue)
{
    if (!Prefs::instance().flag(Prefs::CallSounds))
        return;
    start(effect(int(cue)), 1);
}

void notification(const QString &file)
{
    if (file.isEmpty() || file == QLatin1String("tone")) {
        start(effect(Message), 1);
        return;
    }
    // a file of theirs, kept loaded once played
    static QHash<QString, QSoundEffect *> files;
    QSoundEffect *&e = files[file];
    if (!e) {
        e = new QSoundEffect(qApp);
        e->setSource(QUrl::fromLocalFile(file));
    }
    start(e, 1);
}

void playUrl(const QString &url, double volume)
{
    // a player each, gone when it's done: several can play over each other
    auto *player = new QMediaPlayer(qApp);
    auto *out = new QAudioOutput(player);
    const QString want = Prefs::instance().value(Prefs::VoiceOutputDevice).toString();
    QAudioDevice device = QMediaDevices::defaultAudioOutput();
    for (const QAudioDevice &d : QMediaDevices::audioOutputs())
        if (!want.isEmpty() && QString::fromUtf8(d.id()) == want)
            device = d;
    out->setDevice(device);
    out->setVolume(float(std::clamp(volume, 0.0, 1.0)));
    player->setAudioOutput(out);
    QObject::connect(player, &QMediaPlayer::mediaStatusChanged, player, [player](QMediaPlayer::MediaStatus s) {
        if (s == QMediaPlayer::EndOfMedia || s == QMediaPlayer::InvalidMedia)
            player->deleteLater();
    });
    QObject::connect(player, &QMediaPlayer::errorOccurred, player, [player] { player->deleteLater(); });
    player->setSource(QUrl(url));
    player->play();
}

void startRinging()
{
    if (!Prefs::instance().flag(Prefs::RingForCalls))
        return;
    QSoundEffect *e = effect(Ring);
    if (!e->isPlaying())
        start(e, QSoundEffect::Infinite);
}

void stopRinging()
{
    effect(Ring)->stop();
}

} // namespace tc::sounds
