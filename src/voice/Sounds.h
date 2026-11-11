#pragma once

#include <QString>

namespace tc::sounds {

// the little noises calls make. made up here as tones, there are no sound files to ship
enum class Cue {
    Joined,       // we're connected
    Left,         // we're out
    SomeoneJoined,
    SomeoneLeft,
    Muted,
    Unmuted,
    Deafened,
    Undeafened,
};

// on the call's speakers, if the preferences want call sounds
void play(Cue cue);
// a message notification: the built-in tone, or a wav file. not tied to the call sounds setting
void notification(const QString &file);
// a sound from the internet (a soundboard's), once, at this volume (0 to 1) on the call's speakers
void playUrl(const QString &url, double volume);
// an incoming call, over and over until stopped
void startRinging();
void stopRinging();

} // namespace tc::sounds
