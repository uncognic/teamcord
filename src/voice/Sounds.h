#pragma once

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
// an incoming call, over and over until stopped
void startRinging();
void stopRinging();

} // namespace tc::sounds
