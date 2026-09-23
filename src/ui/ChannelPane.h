#pragma once

#include "model/Store.h"

#include <QPlainTextEdit>
#include <QWidget>

class QFrame;
class QLabel;
class QLineEdit;
class QSplitter;
class QTimer;
class QToolButton;

namespace tc {

class MemberList;
class MessageView;

// grows with its content up to a few lines, enter sends, shift+enter breaks the line
class ComposeEdit : public QPlainTextEdit
{
    Q_OBJECT
public:
    explicit ComposeEdit(QWidget *parent = nullptr);
    QSize sizeHint() const override;
    // while replying or editing, esc cancels that instead of marking the channel read
    void setCancellable(bool on) { cancellable = on; }

signals:
    void submitted(const QString &text);
    void cancelled();
    // up arrow in an empty box
    void editLastRequested();
    // a key press changed the text (and left some)
    void typed();

protected:
    bool event(QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;

private:
    void fitHeight();
    bool cancellable = false;
};

class ChannelPane : public QWidget
{
    Q_OBJECT
public:
    explicit ChannelPane(const Store *store, QWidget *parent = nullptr);

    void showChannel(Snowflake channelId);
    // name, topic, slowmode and so on changed for the channel on screen
    void refreshHeader();
    Snowflake channelId() const { return current; }
    void reloadMessages();
    void refreshMessages();
    // the member list again, soon. bursts of updates make one rebuild
    void refreshMembers();
    MessageView *messageView() const { return messages; }
    void setMemberListVisible(bool visible);
    bool memberListVisible() const;
    void setTyping(const QStringList &names);

    // the compose box answers this message, or holds one of ours to edit
    void startReply(Snowflake messageId);
    void startEdit(Snowflake messageId);
    void cancelCompose();

signals:
    void sendRequested(Snowflake channelId, const QString &text, Snowflake replyTo, bool mentionReplied);
    void editRequested(Snowflake channelId, Snowflake messageId, const QString &text);
    // the user is writing a new message here, not editing one
    void typingStarted(Snowflake channelId);
    void memberListToggled(bool visible);

private:
    const Store *store;
    Snowflake current = 0;

    QToolButton *backBtn;
    QToolButton *fwdBtn;
    QLabel *iconLabel;
    QLabel *titleLabel;
    QLabel *topicLabel;
    QToolButton *threadsBtn;
    QToolButton *pinsBtn;
    QToolButton *membersBtn;
    QLineEdit *search;
    QSplitter *split;
    MessageView *messages;
    MemberList *members;
    QLabel *typingLabel;
    QLabel *slowmodeLabel;
    QFrame *modeBar;
    QLabel *modeLabel;
    QToolButton *mentionBtn;
    ComposeEdit *compose;

    QTimer *membersTimer;

    Snowflake replyingTo = 0;
    Snowflake editing = 0;
    QString draft; // what was in the box before an edit took it over
};

} // namespace tc
