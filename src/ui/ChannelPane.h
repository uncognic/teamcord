#pragma once

#include "model/Store.h"

#include <QPlainTextEdit>
#include <QWidget>

#include <functional>

class QFrame;
class QKeyEvent;
class QMimeData;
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
    // files are waiting, so enter sends even with nothing typed
    void setSendEmpty(bool on) { sendEmpty = on; }
    // gets keys first (the completer's list), true when it took one
    std::function<bool(QKeyEvent *)> keyHook;
    // true keeps this text in the box instead of sending it (slowmode)
    std::function<bool(const QString &)> holdSend;
    // esc belongs to something else right now, not the window's mark as read
    std::function<bool()> escapeClaimed;

signals:
    void submitted(const QString &text);
    void cancelled();
    // up arrow in an empty box
    void editLastRequested();
    // a key press changed the text (and left some)
    void typed();
    // files or an image pasted or dropped in, instead of text
    void filesAdded(const QList<OutgoingFile> &files);

protected:
    bool event(QEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    bool canInsertFromMimeData(const QMimeData *source) const override;
    void insertFromMimeData(const QMimeData *source) override;

private:
    void fitHeight();
    bool cancellable = false;
    bool sendEmpty = false;
};

class ChannelPane : public QWidget
{
    Q_OBJECT
public:
    explicit ChannelPane(const Store *store, QWidget *parent = nullptr);

    void showChannel(Snowflake channelId);
    // name, topic, slowmode and so on changed for the channel on screen
    void refreshHeader();
    // the slowmode label again, counting down while we have to wait
    void refreshSlowmode();
    // whether slowmode skips us in a channel, from the client
    std::function<bool(Snowflake)> slowmodeExempt;
    Snowflake channelId() const { return current; }
    void reloadMessages();
    void refreshMessages();
    // the member list again, soon. bursts of updates make one rebuild
    void refreshMembers();
    MessageView *messageView() const { return messages; }
    // a dm's call, under the header
    class CallBar *callStrip() const { return callBar; }
    void setMemberListVisible(bool visible);
    bool memberListVisible() const;
    // the member list's width, to keep between runs
    QByteArray splitState() const;
    void restoreSplitState(const QByteArray &state);
    void setTyping(const QStringList &names);

    // the compose box answers this message, or holds one of ours to edit
    void startReply(Snowflake messageId);
    void startEdit(Snowflake messageId);
    void cancelCompose();
    // what the threads button does, for the menu item too
    void browseThreads();
    // @name into the message box, sent as a mention
    void insertMention(Snowflake userId);
    // the emoji button, from the keyboard too
    void showEmojiPicker();
    void focusSearch();
    // the same for the pins button
    void showPins();
    // whether there's somewhere to go back or forward to
    void setNavigation(bool back, bool forward);
    // a split beside the main pane: it gets a close button
    void setClosable(bool on);
    // slash commands came in: the list again if it's showing
    void refreshCompletions();
    // goes with the next message sent, up to discord's ten
    void addFiles(const QList<OutgoingFile> &files);

signals:
    void sendRequested(Snowflake channelId, const QString &text, Snowflake replyTo, bool mentionReplied,
                       const QList<OutgoingFile> &files);
    void editRequested(Snowflake channelId, Snowflake messageId, const QString &text);
    // the user is writing a new message here, not editing one
    void typingStarted(Snowflake channelId);
    void memberListToggled(bool visible);
    // the member list shows these rows of the channel's list
    void memberRowsWanted(Snowflake channelId, int first, int last);
    // an avatar, a name or a member list row: their card
    void userCardWanted(Snowflake userId, const QPoint &globalPos, bool leftOfPos);
    // the join button on a thread we're not in
    void joinThreadRequested(Snowflake threadId);
    void backRequested();
    void forwardRequested();
    // a thread line or the message menu: open this thread
    void threadOpenRequested(Snowflake threadId, bool newTab);
    // the search box: look for this in the channel's server (or the dm), the popup goes at pos
    void searchWanted(Snowflake channelId, const QString &query, const QPoint &globalPos);
    // the pins button: this channel's pinned messages, the popup goes at pos
    // the call button in a dm
    void callWanted(Snowflake channelId);
    void pinsWanted(Snowflake channelId, const QPoint &globalPos);
    // the threads button: browse this channel's threads, the popup goes at pos
    void threadsWanted(Snowflake channelId, const QPoint &globalPos);
    // a split's close button
    void closeRequested();
    // "/" typed with no commands known here yet
    void commandsWanted(Snowflake channelId);
    // a slash command to run, mentions resolved
    void commandRequested(Snowflake channelId, const QString &text);

protected:
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;

private:
    void refreshFiles();

    const Store *store;
    Snowflake current = 0;

    QToolButton *backBtn;
    QToolButton *fwdBtn;
    QLabel *iconLabel;
    QLabel *titleLabel;
    QLabel *topicLabel;
    QToolButton *threadsBtn;
    QToolButton *joinBtn; // on threads we're not in
    QToolButton *pinsBtn;
    QToolButton *callBtn;
    QToolButton *closeBtn;
    class CallBar *callBar;
    QToolButton *membersBtn;
    QLineEdit *search;
    QSplitter *split;
    MessageView *messages;
    MemberList *members;
    QLabel *typingLabel;
    QLabel *slowmodeLabel;
    QTimer *slowTick;
    // seconds until the channel on screen takes a message, 0 when it does now
    int slowmodeLeft() const;
    // a slash command one of the channel's bots knows
    bool isCommand(const QString &text) const;
    QFrame *modeBar;
    QLabel *modeLabel;
    QToolButton *mentionBtn;
    ComposeEdit *compose;
    QFrame *filesBar;
    QToolButton *emojiBtn;
    QToolButton *recordBtn;
    Snowflake recordingHere = 0; // the channel a voice message is being recorded for
    void toggleRecording();
    class Completer *completer;
    QList<OutgoingFile> staged;
    // what was being written in other channels, picked up again on coming back
    struct Draft {
        QString text;
        Snowflake replyTo = 0;
        bool ping = true;
        QList<OutgoingFile> files;
        QHash<QString, QString> picked;
    };
    QHash<Snowflake, Draft> drafts;

    QTimer *membersTimer;

    Snowflake replyingTo = 0;
    Snowflake editing = 0;
    QString draft; // what was in the box before an edit took it over
};

} // namespace tc
