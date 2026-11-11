#pragma once

#include "model/Store.h"

#include <QAbstractListModel>
#include <QCache>
#include <QListView>
#include <QStyledItemDelegate>

class QTextDocument;
class QTimer;
class QToolButton;

namespace tc {

class MessageModel : public QAbstractListModel
{
    Q_OBJECT
public:
    explicit MessageModel(const Store *store, QObject *parent = nullptr);

    void setChannel(Snowflake channelId);
    Snowflake channelId() const { return channel; }
    void reload();

    // single changes, so the view keeps its place
    void insertMessage(const Message &m);
    void updateMessage(const Message &m);
    void removeMessage(Snowflake id);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;

    const Message &at(int row) const { return msgs.at(row); }
    // where that message is, -1 if it isn't
    int rowOf(Snowflake id) const;
    // first message of a run from the same author
    bool startsGroup(int row) const;
    // first message of a new calendar day
    bool startsDay(int row) const;
    const Store *store() const { return st; }

private:
    const Store *st;
    Snowflake channel = 0;
    QList<Message> msgs;
};

class MessageDelegate : public QStyledItemDelegate
{
    Q_OBJECT
public:
    MessageDelegate(MessageModel *model, QAbstractItemView *view);
    ~MessageDelegate() override;

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

    void clearCache();
    // drop one message's rendered text after it changed
    void forget(Snowflake messageId);
    // lit up after a jump to it
    Snowflake highlighted = 0;
    // messages after this one came in since we last read the channel, 0 for no line
    Snowflake unreadAfter = 0;
    // spoilers clicked open, per message
    QHash<Snowflake, QSet<int>> revealed;
    // the link, attachment or embed title under pos (relative to the row), or empty
    QString urlAt(int row, int width, const QPoint &pos) const;
    // the index of the reaction under pos, or -1
    int reactionAt(int row, int width, const QPoint &pos) const;
    // the thread line under pos, or 0
    Snowflake threadAt(int row, int width, const QPoint &pos) const;
    // the author whose avatar or name is under pos, or 0
    Snowflake authorAt(int row, int width, const QPoint &pos) const;
    // the message a reply's quote line under pos points at, or 0
    Snowflake replyAt(int row, int width, const QPoint &pos) const;
    // which of the message's pictures (in viewImages order) is under pos, or -1
    int imageAt(int row, int width, const QPoint &pos) const;
    // a sound attachment under pos: its index, and how far along the waveform (-1 on the button)
    std::pair<int, double> audioAt(int row, int width, const QPoint &pos) const;
    // a poll answer under pos, -1 if none
    int pollAnswerAt(int row, int width, const QPoint &pos) const;
    // a bot's button or select under pos: its row and place in it, (-1, -1) if none
    std::pair<int, int> componentAt(int row, int width, const QPoint &pos) const;
    // the name of the sticker under pos, or empty
    QString stickerAt(int row, int width, const QPoint &pos) const;
    // the hidden spoiler under pos in the message text, or -1
    int spoilerAt(int row, int width, const QPoint &pos) const;
    // show that spoiler from now on
    void reveal(Snowflake messageId, int spoiler);
    // from someone we blocked and folded away
    bool blockedHidden(int row) const;
    // the "n blocked messages" line under pos
    bool blockedAt(int row, int width, const QPoint &pos) const;
    // unfold the run of blocked messages starting at row
    void showBlocked(int row);
    // ones clicked open
    QSet<Snowflake> shownBlocked;

    // selected text, from one place in a message's text to another, rows in order. none while fromRow < 0
    struct Selection {
        int fromRow = -1;
        int fromPos = 0;
        int toRow = -1;
        int toPos = 0;
    };
    Selection selection;
    // the place in the message text nearest pos: before the text is its start, after it its end.
    // -1 for a message with no text
    int textPosAt(int row, int width, const QPoint &pos) const;
    // the end of a message's text, -1 if it has none
    int textEnd(int row, int width) const;
    // start and end of the word at pos, or -1, -1
    std::pair<int, int> wordAt(int row, int width, const QPoint &pos) const;
    // the message text from one place to another as plain text, custom emoji as :name:
    QString textOf(int row, int width, int from, int to) const;

private:
    struct EmbedLayout {
        QRect rect;
        QRect title;
        QPoint descPos;
        QTextDocument *desc = nullptr;
        int textW = 0;
        QRect media;  // the big picture: the image, a video's thumbnail, or all of a bare one
        QRect thumb;  // a small one at the top right
        bool bare = false; // no box, only the picture
    };
    struct Layout {
        int height = 0;
        int top = 0; // where the message itself starts, below the load more space and day divider
        bool group = false;
        bool day = false;
        QRect dayRect;
        QRect startRect; // "this is the start of..." above the first message ever
        QRect unreadRect; // the "new" line
        QRect replyRect;
        QRect avatarRect;
        QRect headerRect;
        QRect bodyRect;
        QTextDocument *body = nullptr;
        QRect poll;                 // the poll's box, its answers each a row in it
        QList<QRect> pollAnswers;
        QList<QRect> attachments; // an image thumbnail or a file row each
        QList<QRect> stickers;
        QList<EmbedLayout> embeds;
        QList<QList<QRect>> components; // per row, per button or select
        QList<QRect> reactions;
        QRect thread; // "thread name, 12 messages" under a message that started one
        // folded blocked messages: the first of a run says how many (and is clickable), the
        // rest of it is -1 and takes no room
        int blocked = 0;
        QRect blockedRect;
    };
    // this row belongs to the folded run above it, it doesn't start one
    bool continuesBlocked(int row) const;
    bool unreadLineAt(int row) const;

    // withDocs false is enough for the height: known heights are reused without building text
    Layout layoutFor(int row, int width, bool withDocs = true) const;
    QTextDocument *bodyDoc(const Message &m, Snowflake guildId, int width) const;
    QTextDocument *embedDoc(Snowflake msgId, int idx, const Embed &e, int width) const;
    int viewWidth() const;

    MessageModel *model;
    QAbstractItemView *view;
    // laid out text for what's on screen and near it. the rest only needs its height, kept
    // separately, so a long scrollback doesn't hold a document per message
    mutable QCache<Snowflake, QTextDocument> docs;
    mutable QCache<QString, QTextDocument> embedDocs;
    mutable QHash<QString, std::pair<int, int>> heights; // "id" or "id/embed" -> width, height
};

class MessageView : public QListView
{
    Q_OBJECT
public:
    explicit MessageView(const Store *store, QWidget *parent = nullptr);

    void setChannel(Snowflake channelId);
    void reload();
    // names or colors changed: lay the same messages out again, keeping the scroll position
    void refresh();
    // the older page request finished (or failed), keep what's on screen where it is
    void olderLoaded();

    // brings the message on screen and lights it up for a moment
    void scrollToMessage(Snowflake id);
    // the "new" line goes above the first message after this one, 0 for none
    void setUnreadMarker(Snowflake lastRead);
    // live changes from the store, for the channel on screen
    void messageAdded(Snowflake id);
    void messageChanged(Snowflake id);
    void messageRemoved(Snowflake id);
    MessageModel *messageModel() const { return model; }

    bool hasSelection() const;
    // what's selected, one message as it is, several as "[time] name: text" lines
    QString selectedText() const;
    void copySelection() const;
    void clearSelection();

signals:
    void messageMenuRequested(Snowflake messageId, const QPoint &globalPos);
    // a reaction was clicked, to add ours or take it back
    void reactionClicked(Snowflake messageId, int index);
    // an answer of a poll clicked: vote for it (or take the vote back)
    void pollAnswerClicked(Snowflake messageId, int answerIndex);
    // a bot's button or select clicked; pos is where, for a select's list
    void componentClicked(Snowflake messageId, int row, int index, const QPoint &globalPos);
    // the line of a thread started from a message
    void threadClicked(Snowflake threadId, bool newTab);
    // the jump to present button, after looking at an older stretch
    void presentWanted();
    // someone's avatar or name, for their card
    void userClicked(Snowflake userId, const QPoint &globalPos);
    // the quote line above a reply: go to what it answers
    void replyClicked(Snowflake messageId);
    // typing with the chat focused, for the message box
    void textTyped(const QString &text);
    // a channel mention or a link to a discord message we can show here. messageId 0 for the channel
    void linkToChannel(Snowflake channelId, Snowflake messageId);
    // alt+click on a message: unread from there on
    void markUnreadRequested(Snowflake messageId);
    // a picture, for the viewer: the message and which of its pictures
    void imageClicked(Snowflake messageId, int index);
    // load more was clicked
    void olderWanted();

protected:
    void resizeEvent(QResizeEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    void leaveEvent(QEvent *e) override;

private:
    QString urlAt(const QPoint &viewportPos) const;
    // what a click at pos would do: the message and reaction index, or -1
    std::pair<Snowflake, int> reactionAt(const QPoint &viewportPos) const;
    Snowflake threadAt(const QPoint &viewportPos) const;
    Snowflake authorAt(const QPoint &viewportPos) const;
    Snowflake replyAt(const QPoint &viewportPos) const;
    std::pair<Snowflake, int> spoilerAt(const QPoint &viewportPos) const;
    bool atBottom() const;
    // re-lay out after a change, following new messages only if we were at the bottom
    void settle(bool stickToBottom);
    // the button rides above the first message, while there's more before it
    void placeLoadMore();
    void placePresent();
    void setLoadingOlder(bool on);

    // one end of a selection: a message and a place in its text
    struct SelEnd {
        Snowflake id = 0;
        int pos = 0;
    };
    SelEnd selEndAt(const QPoint &viewportPos) const;
    // after either end moved or rows came and went: tell the delegate which rows that is now
    void updateSelection();

    MessageModel *model;
    MessageDelegate *delegate;
    QToolButton *loadMoreBtn;
    QToolButton *presentBtn; // showing older messages: back to the newest
    bool loadingOlder = false;
    QString pressedUrl; // opens on release over the same thing
    std::pair<Snowflake, int> pressedReaction { 0, -1 };
    Snowflake pressedThread = 0;
    Snowflake pressedAuthor = 0;
    Snowflake pressedReply = 0;
    std::pair<Snowflake, int> pressedSpoiler { 0, -1 };
    Snowflake pressedBlocked = 0;
    std::pair<Snowflake, int> pressedImage { 0, -1 };
    std::pair<Snowflake, int> pressedAudio { 0, -1 };
    std::pair<Snowflake, int> pressedPoll { 0, -1 };
    Snowflake pressedComponentMsg = 0;
    std::pair<int, int> pressedComponent { -1, -1 };
    SelEnd selAnchor;
    SelEnd selHead;
    SelEnd pressedAt; // where a drag would start
    QPoint pressPos;
    bool dragArmed = false; // left button down, a drag past the threshold starts selecting
    bool selecting = false;
    bool keepOnRelease = false; // the release after a double click
    QTimer *dragScroll; // scrolls while a drag is above or below the view
};

} // namespace tc
