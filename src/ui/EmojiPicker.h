#pragma once

#include "model/Store.h"

#include <QFrame>

class QLabel;
class QLineEdit;
class QListWidget;
class QToolButton;

namespace tc {

// every unicode emoji the picker knows, with its name ("thumbs up"), in picker order
const QList<std::pair<QString, QString>> &emojiNames();

// a popup grid of emoji: the server's own first, then unicode by group. typing filters by name,
// enter takes the first one left
class EmojiPicker : public QFrame
{
    Q_OBJECT
public:
    // guildId 0 in dms. without nitro only that server's still emoji can be used anywhere
    EmojiPicker(const Store *store, Snowflake guildId, QWidget *parent = nullptr);

    // shows it with its bottom left corner near pos, kept on screen. deletes itself when closed
    void popup(const QPoint &globalPos);

signals:
    // emoji for a reaction, markup to put in a message (the character, or <:name:id>)
    void picked(const Reaction &emoji, const QString &markup);

protected:
    bool eventFilter(QObject *watched, QEvent *e) override;

private:
    void filter(const QString &text);
    void choose(int row);

    QLineEdit *search;
    QListWidget *grid;
    QLabel *nameLabel;
    QList<QToolButton *> groupButtons;
};

} // namespace tc
