#pragma once

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>

namespace tc::icons {

// small line icons drawn from inline svg, tinted to any color
QIcon get(const QString &name, const QColor &color = QColor());
QPixmap pixmap(const QString &name, int size, const QColor &color = QColor());

} // namespace tc::icons
