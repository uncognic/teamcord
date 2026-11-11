#include "ui/ClipPlayer.h"

namespace tc {

namespace {
ClipPlayer *current = nullptr;
}

ClipPlayer *ClipPlayer::instance()
{
    return current;
}

void ClipPlayer::setInstance(ClipPlayer *player)
{
    current = player;
}

} // namespace tc
