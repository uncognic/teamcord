#pragma once

#include "model/Store.h"

#include <QObject>
#include <QPixmap>

class QKeyEvent;
class QListWidget;
class QPlainTextEdit;

namespace tc {

// suggestions while typing a message: @people, #channels, :emoji:. what's picked goes in readable
// (@name, #channel, :name:) and resolve() turns it into discord's markup when the message is sent
class Completer : public QObject
{
    Q_OBJECT
public:
    Completer(const Store *store, QPlainTextEdit *edit, QWidget *popupParent);

    void setChannel(Snowflake channelId);
    // the list is showing, so the keys below belong to it
    bool active() const;
    // up, down, tab, enter and esc while the list shows. true when it took the key
    bool handleKey(QKeyEvent *e);
    // @name -> <@id>, #channel -> <#id>, :custom: -> <:custom:id>, for what was picked from the list
    QString resolve(const QString &text) const;
    // after sending: what was picked before doesn't apply to the next message
    void clearPicked();
    // something put in the box from elsewhere (a card's mention button) that resolves the same way
    void addPicked(const QString &text, const QString &markup) { picked.insert(text, markup); }
    // for a draft put away and brought back with its channel
    QHash<QString, QString> pickedSoFar() const { return picked; }
    void setPicked(const QHash<QString, QString> &p) { picked = p; }
    // the list again, now (slash commands arrived)
    void refreshNow() { refresh(); }

signals:
    // a slash was typed and this channel's commands aren't known yet
    void commandsWanted(Snowflake channelId);
    void commandPicked(const QString &name);

private:
    struct Suggestion {
        QString label;  // what the list shows
        QString detail; // dim, on the right
        QString insert; // what goes in the box
        QString markup; // what it becomes when sent, empty if the same
        QPixmap icon;
        int score = 0;
    };
    void refresh();
    void showList(const QList<Suggestion> &found);
    void pick();
    void hide();
    QList<Suggestion> people(const QString &query) const;
    QList<Suggestion> channels(const QString &query) const;
    QList<Suggestion> emoji(const QString &query) const;

    const Store *store;
    QPlainTextEdit *edit;
    QWidget *popupParent;
    QListWidget *list;
    Snowflake channel = 0;
    QList<Suggestion> shown;
    int tokenStart = -1;      // where the @, # or : is
    int dismissedAt = -1;     // esc closed the list for the token starting here
    QHash<QString, QString> picked; // inserted text -> markup
};

} // namespace tc
