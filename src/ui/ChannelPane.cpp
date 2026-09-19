#include "ui/ChannelPane.h"

#include "ui/Icons.h"
#include "ui/MemberList.h"
#include "ui/MessageView.h"
#include "ui/Theme.h"

#include <QAction>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QSplitter>
#include <QTextBlock>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtMath>

namespace tc {

namespace {

QToolButton *toolButton(const QString &icon, const QString &tip, QWidget *parent)
{
    auto *b = new QToolButton(parent);
    b->setIcon(icons::get(icon, theme::colors().textDim));
    b->setIconSize(QSize(14, 14));
    b->setToolTip(tip);
    b->setAutoRaise(true);
    return b;
}

} // namespace

// ---- compose ----

ComposeEdit::ComposeEdit(QWidget *parent)
    : QPlainTextEdit(parent)
{
    setTabChangesFocus(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    document()->setDocumentMargin(2);
    connect(document(), &QTextDocument::contentsChanged, this, &ComposeEdit::fitHeight);
    fitHeight();
}

QSize ComposeEdit::sizeHint() const
{
    return QSize(200, height());
}

void ComposeEdit::fitHeight()
{
    // QPlainTextEdit's document height is a line count, not pixels
    const QFontMetrics fm(font());
    const int wanted = qMax(1, qCeil(document()->size().height()));
    const int lines = qMin(wanted, 8);
    setVerticalScrollBarPolicy(wanted > 8 ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    // doc margin, 1px border and 2px stylesheet padding on each side
    const int chrome = 2 * int(document()->documentMargin()) + 2 * frameWidth() + 4;
    setFixedHeight(lines * fm.lineSpacing() + chrome);
}

void ComposeEdit::keyPressEvent(QKeyEvent *e)
{
    if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && !(e->modifiers() & Qt::ShiftModifier)) {
        const QString text = toPlainText().trimmed();
        if (!text.isEmpty()) {
            emit submitted(text);
            clear();
        }
        return;
    }
    QPlainTextEdit::keyPressEvent(e);
}

// ---- pane ----

ChannelPane::ChannelPane(const Store *store, QWidget *parent)
    : QWidget(parent), store(store)
{
    const auto &c = theme::colors();
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // header strip: nav arrows, channel name + topic, channel tools
    auto *header = new QFrame(this);
    header->setObjectName(QStringLiteral("channelHeader"));
    header->setStyleSheet(QStringLiteral("#channelHeader { background: %1; border-bottom: 1px solid %2; }")
                              .arg(c.headerBg.name(), c.border.name()));
    auto *hl = new QHBoxLayout(header);
    hl->setContentsMargins(2, 1, 3, 1);
    hl->setSpacing(1);

    backBtn = toolButton(QStringLiteral("left"), tr("Back"), header);
    fwdBtn = toolButton(QStringLiteral("right"), tr("Forward"), header);
    hl->addWidget(backBtn);
    hl->addWidget(fwdBtn);
    hl->addSpacing(4);

    iconLabel = new QLabel(header);
    hl->addWidget(iconLabel);
    titleLabel = new QLabel(header);
    QFont bold = theme::uiFont();
    bold.setBold(true);
    titleLabel->setFont(bold);
    hl->addWidget(titleLabel);
    hl->addSpacing(8);

    topicLabel = new QLabel(header);
    topicLabel->setStyleSheet(QStringLiteral("color: %1;").arg(c.textDim.name()));
    topicLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    hl->addWidget(topicLabel, 1);

    threadsBtn = toolButton(QStringLiteral("thread"), tr("Threads"), header);
    pinsBtn = toolButton(QStringLiteral("pin"), tr("Pinned messages"), header);
    membersBtn = toolButton(QStringLiteral("users"), tr("Member list"), header);
    membersBtn->setCheckable(true);
    membersBtn->setChecked(true);
    membersBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    hl->addWidget(threadsBtn);
    hl->addWidget(pinsBtn);
    hl->addWidget(membersBtn);
    hl->addSpacing(3);

    search = new QLineEdit(header);
    search->setPlaceholderText(tr("Search"));
    search->setFixedWidth(170);
    search->addAction(icons::get(QStringLiteral("search"), c.textMuted), QLineEdit::LeadingPosition);
    hl->addWidget(search);
    root->addWidget(header);

    // chat | members
    split = new QSplitter(Qt::Horizontal, this);
    split->setHandleWidth(1);
    split->setChildrenCollapsible(false);
    messages = new MessageView(store, split);
    members = new MemberList(store, split);
    members->setMinimumWidth(120);
    split->addWidget(messages);
    split->addWidget(members);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 0);
    split->setSizes({ 800, 175 });
    root->addWidget(split, 1);

    // compose area
    auto *bottom = new QFrame(this);
    bottom->setObjectName(QStringLiteral("composeArea"));
    bottom->setStyleSheet(QStringLiteral("#composeArea { background: %1; border-top: 1px solid %2; }")
                              .arg(c.headerBg.name(), c.border.name()));
    auto *bl = new QVBoxLayout(bottom);
    bl->setContentsMargins(4, 1, 4, 4);
    bl->setSpacing(1);

    auto *infoRow = new QHBoxLayout;
    infoRow->setContentsMargins(1, 0, 1, 0);
    typingLabel = new QLabel(bottom);
    typingLabel->setFont(theme::smallFont());
    typingLabel->setStyleSheet(QStringLiteral("color: %1;").arg(c.textDim.name()));
    typingLabel->setFixedHeight(QFontMetrics(theme::smallFont()).height() + 2);
    slowmodeLabel = new QLabel(bottom);
    slowmodeLabel->setFont(theme::smallFont());
    slowmodeLabel->setStyleSheet(QStringLiteral("color: %1;").arg(c.textDim.name()));
    infoRow->addWidget(typingLabel, 1);
    infoRow->addWidget(slowmodeLabel);
    bl->addLayout(infoRow);

    auto *composeRow = new QHBoxLayout;
    composeRow->setSpacing(2);
    auto *attach = toolButton(QStringLiteral("clip"), tr("Upload a file"), bottom);
    compose = new ComposeEdit(bottom);
    auto *emoji = toolButton(QStringLiteral("smile"), tr("Emoji"), bottom);
    composeRow->addWidget(attach, 0, Qt::AlignTop);
    composeRow->addWidget(compose, 1);
    composeRow->addWidget(emoji, 0, Qt::AlignTop);
    bl->addLayout(composeRow);
    root->addWidget(bottom);

    connect(compose, &ComposeEdit::submitted, this, [this](const QString &text) {
        if (current)
            emit sendRequested(current, text);
    });
    connect(membersBtn, &QToolButton::toggled, this, [this](bool on) {
        members->setVisible(on);
        emit memberListToggled(on);
    });
}

void ChannelPane::showChannel(Snowflake channelId)
{
    current = channelId;
    const Channel *ch = store->channel(channelId);
    const auto &c = theme::colors();
    if (!ch)
        return;

    const bool dm = ch->kind == ChannelKind::Dm || ch->kind == ChannelKind::GroupDm;
    QString icon = QStringLiteral("hash");
    if (dm)
        icon = ch->kind == ChannelKind::Dm ? QStringLiteral("user") : QStringLiteral("users");
    else if (ch->kind == ChannelKind::Announcement)
        icon = QStringLiteral("announce");
    iconLabel->setPixmap(icons::pixmap(icon, 14, c.textDim));

    titleLabel->setText(dm ? store->channelTitle(channelId) : ch->name);
    topicLabel->setText(ch->topic);
    topicLabel->setToolTip(ch->topic);

    if (dm) {
        members->showRecipients(channelId);
        membersBtn->setText(QString::number(ch->recipients.size() + 1));
    } else {
        members->showGuild(ch->guildId);
        membersBtn->setText(QString::number(store->guilds.value(ch->guildId).memberCount));
    }

    slowmodeLabel->setText(ch->slowmode ? tr("Slowmode: %1s").arg(ch->slowmode) : QString());
    compose->setPlaceholderText(dm ? tr("Message %1").arg(store->channelTitle(channelId))
                                   : tr("Message #%1").arg(ch->name));
    messages->setChannel(channelId);
}

void ChannelPane::reloadMessages()
{
    messages->reload();
}

void ChannelPane::refreshMessages()
{
    messages->refresh();
}

void ChannelPane::setMemberListVisible(bool visible)
{
    membersBtn->setChecked(visible);
}

bool ChannelPane::memberListVisible() const
{
    return membersBtn->isChecked();
}

void ChannelPane::setTyping(const QStringList &names)
{
    if (names.isEmpty())
        typingLabel->clear();
    else if (names.size() == 1)
        typingLabel->setText(tr("%1 is typing...").arg(names.first()));
    else if (names.size() <= 3)
        typingLabel->setText(tr("%1 are typing...").arg(names.join(QStringLiteral(", "))));
    else
        typingLabel->setText(tr("Several people are typing..."));
}

} // namespace tc
