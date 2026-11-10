#pragma once

#include "model/Store.h"

#include <QDialog>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTabBar;
class QTimer;

namespace tc {

class Client;

// friends who are on, all of them, requests both ways, and who's blocked. what you can do with
// each is on the buttons under the list and in its right click menu
class FriendsDialog : public QDialog
{
    Q_OBJECT
public:
    enum Page { Online, All, Pending, Blocked };

    FriendsDialog(const Store *store, Client *client, QWidget *parent = nullptr);

    void showPage(Page page);

signals:
    void messageWanted(Snowflake userId);

private:
    // the list again from the store, keeping the selected person selected
    void refill();
    // soon, once: avatars and presences come in bunches
    void refillSoon();
    void updateButtons();
    Snowflake selectedUser() const;
    // the things that can be done with this person, as (label, action)
    QList<std::pair<QString, std::function<void()>>> actionsFor(Snowflake userId);
    // unfriending and blocking ask first
    bool confirm(const QString &text);

    const Store *store;
    Client *client;
    QTabBar *tabs;
    QListWidget *list;
    QLabel *empty;
    QLineEdit *addBox;
    QPushButton *addBtn;
    QLabel *addResult;
    QList<QPushButton *> actionBtns;
    QTimer *refillTimer;
};

} // namespace tc
