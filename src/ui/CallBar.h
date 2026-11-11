#pragma once

#include "model/Store.h"

#include <QFrame>
#include <QSet>

class QLabel;
class QToolButton;

namespace tc {

// under a dm's header while it has a call: who's in it, who it's ringing, who's talking, and
// joining or leaving it
class CallBar : public QFrame
{
    Q_OBJECT
public:
    explicit CallBar(const Store *store, QWidget *parent = nullptr);

    // the dm on screen, or 0. hides itself when there's no call there
    void showChannel(Snowflake channelId);
    // the call we're in (any channel), so the button says join or leave
    void setOurCall(Snowflake channelId);
    void setSpeaking(Snowflake userId, bool on);
    void clearSpeaking();
    void refresh();

signals:
    void joinWanted(Snowflake channelId);
    void leaveWanted();
    // someone in the call who's live was clicked
    void streamWanted(Snowflake userId);
    void userCardWanted(Snowflake userId, const QPoint &globalPos, bool leftOfPos);

protected:
    void paintEvent(QPaintEvent *e) override;
    bool event(QEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;

private:
    struct Person {
        Snowflake id;
        bool ringing; // asked, not in it yet
        QRect rect;
    };
    int personAt(const QPoint &pos) const;

    const Store *store;
    Snowflake channel = 0;
    Snowflake ours = 0;
    QSet<Snowflake> speaking;
    QList<Person> people;
    QLabel *label;
    QToolButton *joinBtn;
    QToolButton *leaveBtn;
};

} // namespace tc
