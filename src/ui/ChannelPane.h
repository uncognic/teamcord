#pragma once

#include "model/Store.h"

#include <QPlainTextEdit>
#include <QWidget>

class QLabel;
class QLineEdit;
class QSplitter;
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

signals:
    void submitted(const QString &text);

protected:
    void keyPressEvent(QKeyEvent *e) override;

private:
    void fitHeight();
};

class ChannelPane : public QWidget
{
    Q_OBJECT
public:
    explicit ChannelPane(const Store *store, QWidget *parent = nullptr);

    void showChannel(Snowflake channelId);
    Snowflake channelId() const { return current; }
    void reloadMessages();
    void refreshMessages();
    MessageView *messageView() const { return messages; }
    void setMemberListVisible(bool visible);
    bool memberListVisible() const;
    void setTyping(const QStringList &names);

signals:
    void sendRequested(Snowflake channelId, const QString &text);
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
    ComposeEdit *compose;
};

} // namespace tc
