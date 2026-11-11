#pragma once

#include "model/Types.h"

#include <QHash>
#include <QVideoFrame>
#include <QWidget>

class QGridLayout;
class QLabel;
class QVideoWidget;

namespace tc {

// the cameras in a call, ours included, one tile each in a grid. a green edge on whoever's talking
class CallVideoWindow : public QWidget
{
    Q_OBJECT
public:
    explicit CallVideoWindow(QWidget *parent = nullptr);

    void showFrame(Snowflake userId, const QString &name, const QVideoFrame &frame);
    void removeUser(Snowflake userId);
    void setSpeaking(Snowflake userId, bool on);
    void clear();
    bool isEmpty() const { return tiles.isEmpty(); }

private:
    struct Tile {
        QWidget *box;
        QVideoWidget *view;
        QLabel *name;
    };
    void relayout();

    QGridLayout *grid;
    QLabel *empty;
    QHash<Snowflake, Tile> tiles;
    QList<Snowflake> order;
};

} // namespace tc
