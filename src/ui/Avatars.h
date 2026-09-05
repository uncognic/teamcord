#pragma once

#include "model/Types.h"

#include <QPixmap>

namespace tc::avatars {

// placeholder avatar: colored square with an initial. real images replace this later
QPixmap get(Snowflake userId, const QString &name, int size);

} // namespace tc::avatars
