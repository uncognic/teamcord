#pragma once

#include "model/Store.h"

#include <QFrame>

class QLineEdit;
class QListWidget;

namespace tc {

// ctrl+k: type part of a name, enter opens it. # for channels only, @ for dms only. with nothing
// typed it lists where you were recently, then what has unread messages
class QuickSwitcher : public QFrame
{
    Q_OBJECT
public:
    QuickSwitcher(const Store *store, const QList<Snowflake> &recent, QWidget *window);

    // centered near the top of the window it belongs to. deletes itself when closed
    void popup();

signals:
    void chosen(Snowflake channelId, bool newTab);

protected:
    bool eventFilter(QObject *watched, QEvent *e) override;

private:
    void search(const QString &text);
    void choose(bool newTab);

    const Store *store;
    QList<Snowflake> recent; // most recent first
    QLineEdit *input;
    QListWidget *results;
};

} // namespace tc
