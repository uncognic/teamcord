#pragma once

#include <QObject>
#include <QTimer>

namespace tc {

class Client;

// after so many minutes without input this session shows as idle, and back when input comes.
// on windows it's input anywhere on the machine, elsewhere input to this app
class IdleWatcher : public QObject
{
    Q_OBJECT
public:
    explicit IdleWatcher(Client *client, QObject *parent = nullptr);

protected:
    bool eventFilter(QObject *watched, QEvent *e) override;

private:
    void check();
    qint64 idleSeconds() const;

    Client *client;
    QTimer timer;
    qint64 lastInput; // msecs since epoch, for platforms without a system-wide answer
};

} // namespace tc
