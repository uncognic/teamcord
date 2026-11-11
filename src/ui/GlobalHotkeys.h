#pragma once

#include <QAbstractNativeEventFilter>
#include <QHash>
#include <QKeySequence>
#include <QObject>

class QShortcut;
class QWidget;

namespace tc {

// keys that work while another program is in front (a game), on windows. elsewhere they work
// while one of our windows has focus
class GlobalHotkeys : public QObject, public QAbstractNativeEventFilter
{
    Q_OBJECT
public:
    explicit GlobalHotkeys(QWidget *window);
    ~GlobalHotkeys() override;

    // an empty sequence takes it away. false when the system wouldn't have it (another program
    // has it), it then only works inside teamcord
    bool set(int id, const QKeySequence &keys);

    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

signals:
    void activated(int id);

private:
    void unset(int id);

    QWidget *window;
    QHash<int, QShortcut *> local;
    QHash<int, bool> registered;
};

} // namespace tc
