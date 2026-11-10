#pragma once

#include "model/Store.h"

#include <QFrame>

class QLabel;
class QListWidget;
class QListWidgetItem;
class QToolButton;

namespace tc {

class Client;

// a popup listing a channel's threads, active or archived, newest activity first
class ThreadBrowser : public QFrame
{
    Q_OBJECT
public:
    ThreadBrowser(const Store *store, Client *client, Snowflake channelId, QWidget *parent = nullptr);

    // shows it with its top right corner at pos, kept on screen. deletes itself when closed
    void popup(const QPoint &globalPos);
    // the same, just right of this rect (a tree item), top aligned
    void popupBeside(const QRect &globalRect);

signals:
    void threadChosen(Snowflake threadId, bool newTab);
    // the new thread (or post) button
    void newThreadWanted(Snowflake channelId);

protected:
    bool eventFilter(QObject *watched, QEvent *e) override;

private:
    void load(bool more);
    // a thread opens, "load more" fetches the next page
    void choose(QListWidgetItem *item, bool newTab);

    const Store *store;
    Client *client;
    Snowflake channelId;
    QToolButton *activeBtn;
    QToolButton *archivedBtn;
    QListWidget *list;
    QLabel *status;
    bool archived = false;
    Snowflake tagFilter = 0; // a forum's posts with this tag only
    int offset = 0;
    quint64 generation = 0; // a reply for an earlier tab or page is ignored
    bool chosen = false;    // a click can come as both clicked and activated
};

} // namespace tc
