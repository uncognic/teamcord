#pragma once

#include "model/Store.h"

#include <QPixmap>

namespace tc {

class ImageCache;

namespace avatars {

// where real images come from. until one is set (or while one downloads) you get letters
void setImageCache(ImageCache *cache);
// views connect to its loaded() to repaint, null if none is set
ImageCache *imageCache();

// dpr is the target's pixel ratio, so images stay sharp on mixed-dpi setups

// user avatar from the cdn, discord's default avatar if they have none
QPixmap user(const Store &store, Snowflake userId, int size, qreal dpr);
// server icon from the cdn, a letter if it has none
QPixmap guild(const Store &store, Snowflake guildId, int size, qreal dpr);
// the other person's avatar for a 1:1 dm, the group icon for a group dm
QPixmap dm(const Store &store, Snowflake channelId, int size, qreal dpr);

// a custom emoji, null while it downloads
QPixmap emoji(Snowflake emojiId, int size, qreal dpr, bool animated = false);

// colored square with an initial, shown while nothing better is available
QPixmap letter(Snowflake id, const QString &name, int size, qreal dpr);

} // namespace avatars
} // namespace tc
