#include "voice/CallVideoWindow.h"

#include "ui/Theme.h"

#include <QGridLayout>
#include <QLabel>
#include <QVBoxLayout>
#include <QVideoSink>
#include <QVideoWidget>

#include <cmath>

namespace tc {

CallVideoWindow::CallVideoWindow(QWidget *parent)
    : QWidget(parent, Qt::Window)
{
    setWindowTitle(tr("Call Video"));
    resize(800, 500);
    setStyleSheet(QStringLiteral("CallVideoWindow { background: black; }"));
    setAttribute(Qt::WA_StyledBackground);
    grid = new QGridLayout(this);
    grid->setContentsMargins(4, 4, 4, 4);
    grid->setSpacing(4);
    empty = new QLabel(tr("Nobody has their camera on."), this);
    empty->setAlignment(Qt::AlignCenter);
    empty->setStyleSheet(QStringLiteral("color: %1;").arg(theme::colors().textDim.name()));
    grid->addWidget(empty, 0, 0);
}

void CallVideoWindow::showFrame(Snowflake userId, const QString &name, const QVideoFrame &frame)
{
    auto it = tiles.find(userId);
    if (it == tiles.end()) {
        Tile t;
        t.box = new QWidget(this);
        auto *v = new QVBoxLayout(t.box);
        v->setContentsMargins(2, 2, 2, 2);
        v->setSpacing(0);
        t.view = new QVideoWidget(t.box);
        t.view->setAspectRatioMode(Qt::KeepAspectRatio);
        v->addWidget(t.view, 1);
        t.name = new QLabel(name, t.box);
        t.name->setStyleSheet(QStringLiteral("color: white; background: %1; padding: 2px 6px;").arg(theme::colors().headerBg.name()));
        v->addWidget(t.name);
        it = tiles.insert(userId, t);
        order << userId;
        relayout();
    }
    it->view->videoSink()->setVideoFrame(frame);
}

void CallVideoWindow::removeUser(Snowflake userId)
{
    const Tile t = tiles.take(userId);
    if (!t.box)
        return;
    order.removeAll(userId);
    t.box->deleteLater();
    relayout();
}

void CallVideoWindow::setSpeaking(Snowflake userId, bool on)
{
    const auto it = tiles.constFind(userId);
    if (it == tiles.constEnd())
        return;
    // the edge around the tile: the box's own background shows through its margin
    it->box->setStyleSheet(on ? QStringLiteral("QWidget#tile { background: %1; }").arg(theme::colors().online.name()) : QString());
    it->box->setObjectName(QStringLiteral("tile"));
    it->box->setAttribute(Qt::WA_StyledBackground, on);
}

void CallVideoWindow::clear()
{
    for (const Tile &t : std::as_const(tiles))
        t.box->deleteLater();
    tiles.clear();
    order.clear();
    relayout();
}

void CallVideoWindow::relayout()
{
    for (const Tile &t : std::as_const(tiles))
        grid->removeWidget(t.box);
    grid->removeWidget(empty);
    empty->setVisible(order.isEmpty());
    if (order.isEmpty()) {
        grid->addWidget(empty, 0, 0);
        return;
    }
    // as square a grid as fits them
    const int columns = int(std::ceil(std::sqrt(double(order.size()))));
    for (int i = 0; i < order.size(); ++i)
        grid->addWidget(tiles.value(order[i]).box, i / columns, i % columns);
}

} // namespace tc
