#include "ui/ChannelPane.h"

#include "model/Prefs.h"
#include "ui/CallBar.h"
#include "ui/ClipRecorder.h"

#include <QJsonArray>
#include "ui/Completer.h"
#include "ui/EmojiPicker.h"
#include "ui/Icons.h"
#include "ui/MemberList.h"
#include "ui/MessageView.h"
#include "ui/Theme.h"

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLocale>
#include <QMimeData>
#include <QMimeDatabase>
#include <QLabel>
#include <QLineEdit>
#include <QScrollBar>
#include <QSplitter>
#include <QTimer>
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

namespace {

constexpr int MaxFiles = 10; // per message, discord's limit

bool hasLocalFiles(const QMimeData *md)
{
    for (const QUrl &u : md->urls())
        if (u.isLocalFile())
            return true;
    return false;
}

// files from a drop or paste. a copied image only counts when there's no text with it,
// office puts a picture of the text next to the text itself
QList<OutgoingFile> filesFrom(const QMimeData *md)
{
    QList<OutgoingFile> files;
    static const QMimeDatabase mimes;
    for (const QUrl &u : md->urls()) {
        const QFileInfo fi(u.toLocalFile());
        if (!u.isLocalFile() || !fi.isFile())
            continue;
        files << OutgoingFile { fi.fileName(), fi.absoluteFilePath(), {}, mimes.mimeTypeForFile(fi).name(), fi.size() };
    }
    if (files.isEmpty() && md->hasImage() && !md->hasText()) {
        const QImage img = qvariant_cast<QImage>(md->imageData());
        QByteArray png;
        QBuffer buf(&png);
        buf.open(QIODevice::WriteOnly);
        if (!img.isNull() && img.save(&buf, "PNG"))
            files << OutgoingFile { QStringLiteral("image.png"), {}, png, QStringLiteral("image/png"), png.size() };
    }
    return files;
}

} // namespace

ComposeEdit::ComposeEdit(QWidget *parent)
    : QPlainTextEdit(parent)
{
    setTabChangesFocus(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    document()->setDocumentMargin(2);
    connect(document(), &QTextDocument::contentsChanged, this, &ComposeEdit::fitHeight);
    connect(&Prefs::instance(), &Prefs::changed, this, [this](Prefs::Key k) {
        if (k == Prefs::ComposeMaxLines)
            fitHeight();
    });
    fitHeight();
}

bool ComposeEdit::event(QEvent *e)
{
    // tab moves focus before keyPressEvent ever sees it, so the completer gets it here
    if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Tab && keyHook
        && keyHook(static_cast<QKeyEvent *>(e)))
        return true;
    // claim esc before the window's mark as read shortcut sees it
    if (e->type() == QEvent::ShortcutOverride && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Escape
        && (cancellable || (escapeClaimed && escapeClaimed()))) {
        e->accept();
        return true;
    }
    return QPlainTextEdit::event(e);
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
    const int most = qMax(1, prefInt(Prefs::ComposeMaxLines));
    const int lines = qMin(wanted, most);
    setVerticalScrollBarPolicy(wanted > most ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    // doc margin, 1px border and 2px stylesheet padding on each side
    const int chrome = 2 * int(document()->documentMargin()) + 2 * frameWidth() + 4;
    setFixedHeight(lines * fm.lineSpacing() + chrome);
}

void ComposeEdit::keyPressEvent(QKeyEvent *e)
{
    if (keyHook && keyHook(e))
        return;
    // enter sends and shift+enter breaks the line, or ctrl+enter sends and enter breaks it
    const bool enter = e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter;
    const bool sends = pref(Prefs::CtrlEnterSends) ? (e->modifiers() & Qt::ControlModifier)
                                                   : !(e->modifiers() & Qt::ShiftModifier);
    if (enter && sends) {
        const QString text = toPlainText().trimmed();
        if ((!text.isEmpty() || sendEmpty) && holdSend && holdSend(text)) {
            QApplication::beep();
            return;
        }
        if (!text.isEmpty() || sendEmpty) {
            // cleared first, a finished edit puts the earlier draft back
            clear();
            emit submitted(text);
        }
        return;
    }
    if (e->key() == Qt::Key_Escape && cancellable) {
        emit cancelled();
        return;
    }
    if (e->key() == Qt::Key_Up && e->modifiers() == Qt::NoModifier && document()->isEmpty() && pref(Prefs::UpArrowEdits)) {
        emit editLastRequested();
        return;
    }
    const QString before = toPlainText();
    QPlainTextEdit::keyPressEvent(e);
    const QString after = toPlainText();
    if (after != before && !after.isEmpty())
        emit typed();
}

bool ComposeEdit::canInsertFromMimeData(const QMimeData *source) const
{
    return hasLocalFiles(source) || source->hasImage() || QPlainTextEdit::canInsertFromMimeData(source);
}

void ComposeEdit::insertFromMimeData(const QMimeData *source)
{
    const QList<OutgoingFile> files = filesFrom(source);
    if (files.isEmpty())
        QPlainTextEdit::insertFromMimeData(source);
    else
        emit filesAdded(files);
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
    backBtn->setToolTip(tr("Back (Alt+Left)"));
    fwdBtn->setToolTip(tr("Forward (Alt+Right)"));
    backBtn->setEnabled(false);
    fwdBtn->setEnabled(false);
    connect(backBtn, &QToolButton::clicked, this, &ChannelPane::backRequested);
    connect(fwdBtn, &QToolButton::clicked, this, &ChannelPane::forwardRequested);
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

    joinBtn = new QToolButton(header);
    joinBtn->setText(tr("Join Thread"));
    joinBtn->setToolTip(tr("Show it in the channel list and get its notifications"));
    joinBtn->setFont(theme::smallFont());
    joinBtn->setCursor(Qt::PointingHandCursor);
    joinBtn->setStyleSheet(QStringLiteral("QToolButton { background: %1; color: %2; border: 1px solid %3; padding: 1px 8px; }"
                                          "QToolButton:hover { background: %4; }")
                               .arg(c.embedBg.name(), c.textBright.name(), c.border.name(), c.chatHover.name()));
    joinBtn->hide();
    hl->addWidget(joinBtn);
    connect(joinBtn, &QToolButton::clicked, this, [this] { emit joinThreadRequested(current); });
    threadsBtn = toolButton(QStringLiteral("thread"), tr("Threads"), header);
    pinsBtn = toolButton(QStringLiteral("pin"), tr("Pinned messages"), header);
    callBtn = toolButton(QStringLiteral("phone"), tr("Start a call"), header);
    membersBtn = toolButton(QStringLiteral("users"), tr("Member list"), header);
    membersBtn->setCheckable(true);
    membersBtn->setChecked(true);
    membersBtn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    hl->addWidget(callBtn);
    hl->addWidget(threadsBtn);
    hl->addWidget(pinsBtn);
    hl->addWidget(membersBtn);
    hl->addSpacing(3);

    search = new QLineEdit(header);
    search->setPlaceholderText(tr("Search"));
    search->setFixedWidth(170);
    search->addAction(icons::get(QStringLiteral("search"), c.textMuted), QLineEdit::LeadingPosition);
    search->setToolTip(tr("Search this server, or this conversation. Filters: from:name, mentions:name, in:#channel, "
                          "has:link/embed/file/image/video/sound/sticker/poll, before:2026-01-31, after:, during:, "
                          "pinned:true, sort:oldest"));
    connect(search, &QLineEdit::returnPressed, this, [this] {
        const QString query = search->text().trimmed();
        if (current && !query.isEmpty())
            emit searchWanted(current, query, search->mapToGlobal(QPoint(search->width(), search->height())));
    });
    hl->addWidget(search);
    // a split's own way out
    closeBtn = toolButton(QStringLiteral("close"), tr("Close this split"), header);
    closeBtn->hide();
    hl->addWidget(closeBtn);
    connect(closeBtn, &QToolButton::clicked, this, &ChannelPane::closeRequested);
    root->addWidget(header);
    callBar = new CallBar(store, this);
    root->addWidget(callBar);
    connect(callBar, &CallBar::joinWanted, this, &ChannelPane::callWanted);
    connect(callBar, &CallBar::userCardWanted, this, &ChannelPane::userCardWanted);

    // chat | members
    split = new QSplitter(Qt::Horizontal, this);
    split->setHandleWidth(1);
    split->setChildrenCollapsible(false);
    messages = new MessageView(store, split);
    members = new MemberList(store, split);
    members->setMinimumWidth(120);
    connect(members, &MemberList::userClicked, this,
            [this](Snowflake id, const QPoint &pos) { emit userCardWanted(id, pos, true); });
    connect(messages, &MessageView::textTyped, this, [this](const QString &text) {
        if (!compose->isEnabled() || compose->isReadOnly())
            return;
        compose->setFocus();
        compose->insertPlainText(text);
    });
    connect(messages, &MessageView::userClicked, this,
            [this](Snowflake id, const QPoint &pos) { emit userCardWanted(id, pos, false); });
    connect(members, &MemberList::rowsWanted, this, [this](int first, int last) {
        const Channel *ch = this->store->channel(current);
        if (ch && !ch->isDm())
            emit memberRowsWanted(current, first, last);
    });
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
    slowTick = new QTimer(this);
    slowTick->setInterval(250);
    connect(slowTick, &QTimer::timeout, this, &ChannelPane::refreshSlowmode);
    bl->addLayout(infoRow);

    // "replying to" / "editing" strip, sits on top of the box while one is going on
    modeBar = new QFrame(bottom);
    modeBar->setObjectName(QStringLiteral("composeMode"));
    modeBar->setStyleSheet(QStringLiteral("#composeMode { background: %1; border: 1px solid %2; }")
                               .arg(c.sidebar.name(), c.border.name()));
    auto *ml = new QHBoxLayout(modeBar);
    ml->setContentsMargins(4, 0, 1, 0);
    ml->setSpacing(2);
    modeLabel = new QLabel(modeBar);
    modeLabel->setFont(theme::smallFont());
    modeLabel->setStyleSheet(QStringLiteral("color: %1;").arg(c.textDim.name()));
    mentionBtn = new QToolButton(modeBar);
    mentionBtn->setFont(theme::smallFont());
    mentionBtn->setAutoRaise(true);
    mentionBtn->setCheckable(true);
    mentionBtn->setToolTip(tr("Mention the author of the message you reply to"));
    auto *cancelBtn = toolButton(QStringLiteral("close"), tr("Cancel (Esc)"), modeBar);
    cancelBtn->setIconSize(QSize(10, 10));
    ml->addWidget(modeLabel, 1);
    ml->addWidget(mentionBtn);
    ml->addWidget(cancelBtn);
    modeBar->hide();
    bl->addWidget(modeBar);
    connect(mentionBtn, &QToolButton::toggled, this,
            [this](bool on) { mentionBtn->setText(on ? tr("@ On") : tr("@ Off")); });
    connect(cancelBtn, &QToolButton::clicked, this, &ChannelPane::cancelCompose);

    // files waiting to go with the next message, each one a button that takes it off
    filesBar = new QFrame(bottom);
    filesBar->setObjectName(QStringLiteral("composeFiles"));
    filesBar->setStyleSheet(QStringLiteral("#composeFiles { background: %1; border: 1px solid %2; }"
                                           "#composeFiles QToolButton { color: %3; padding: 0 2px; }")
                                .arg(c.sidebar.name(), c.border.name(), c.text.name()));
    auto *fl = new QHBoxLayout(filesBar);
    fl->setContentsMargins(2, 0, 2, 0);
    fl->setSpacing(2);
    filesBar->hide();
    bl->addWidget(filesBar);

    auto *composeRow = new QHBoxLayout;
    composeRow->setSpacing(2);
    auto *attach = toolButton(QStringLiteral("clip"), tr("Upload a file"), bottom);
    compose = new ComposeEdit(bottom);
    completer = new Completer(store, compose, this);
    compose->keyHook = [this](QKeyEvent *e) { return completer->handleKey(e); };
    compose->escapeClaimed = [this] { return completer->active(); };
    compose->setFont(theme::chatFont());
    auto *emoji = toolButton(QStringLiteral("smile"), tr("Emoji"), bottom);
    composeRow->addWidget(attach, 0, Qt::AlignTop);
    composeRow->addWidget(compose, 1);
    composeRow->addWidget(emoji, 0, Qt::AlignTop);
    // a voice message: click to record, click again to send, esc to throw it away
    recordBtn = toolButton(QStringLiteral("mic"), tr("Record a voice message"), bottom);
    recordBtn->setVisible(ClipRecorder::instance() != nullptr);
    composeRow->addWidget(recordBtn, 0, Qt::AlignTop);
    connect(recordBtn, &QToolButton::clicked, this, &ChannelPane::toggleRecording);
    if (ClipRecorder *rec = ClipRecorder::instance()) {
        connect(rec, &ClipRecorder::progress, this, [this](double secs, double level) {
            if (!recordingHere)
                return;
            const int s = int(secs);
            modeLabel->setText(tr("<b style=\"color:%1\">Recording</b> %2:%3 %4 &nbsp;Click the microphone to send, Esc to cancel")
                                   .arg(theme::colors().dnd.name())
                                   .arg(s / 60)
                                   .arg(s % 60, 2, 10, QLatin1Char('0'))
                                   .arg(QString(qBound(1, int(level * 12), 12), QChar(0x258E))));
        });
        connect(rec, &ClipRecorder::failed, this, [this](const QString &why) {
            if (recordingHere)
                cancelCompose();
            modeLabel->setText(tr("Couldn't record: %1").arg(why));
            modeBar->show();
        });
    }
    bl->addLayout(composeRow);
    root->addWidget(bottom);

    connect(completer, &Completer::commandsWanted, this, &ChannelPane::commandsWanted);
    connect(completer, &Completer::commandPicked, this, [this](const QString &name) {
        // what it takes, above the box while it's being written
        const Channel *ch = this->store->channel(current);
        const Snowflake scope = ch && ch->guildId ? ch->guildId : current;
        for (const AppCommand &cmd : this->store->commands.value(scope)) {
            if (cmd.name != name)
                continue;
            QStringList parts;
            for (const QJsonValue &v : cmd.raw.value(QStringLiteral("options")).toArray()) {
                const QJsonObject o = v.toObject();
                const int type = o.value(QStringLiteral("type")).toInt();
                QString part = type <= 2 ? o.value(QStringLiteral("name")).toString() : o.value(QStringLiteral("name")).toString() + QStringLiteral(":");
                if (o.value(QStringLiteral("required")).toBool())
                    part = QStringLiteral("<b>%1</b>").arg(part);
                parts << part;
            }
            modeLabel->setText(parts.isEmpty() ? tr("/%1: %2").arg(name, cmd.description.toHtmlEscaped())
                                               : tr("/%1 %2 &nbsp; <span style=\"color:%3\">%4</span>")
                                                     .arg(name, parts.join(QLatin1Char(' ')), theme::colors().textMuted.name(), cmd.description.toHtmlEscaped()));
            mentionBtn->hide();
            modeBar->show();
        }
    });
    connect(compose, &ComposeEdit::submitted, this, [this](const QString &text) {
        if (!current)
            return;
        // a known slash command goes to its bot, not into the chat
        if (!editing && isCommand(text)) {
            emit commandRequested(current, completer->resolve(text));
            completer->clearPicked();
            cancelCompose();
            mentionBtn->show();
            return;
        }
        if (editing) {
            emit editRequested(current, editing, completer->resolve(text));
        } else {
            emit sendRequested(current, completer->resolve(text), replyingTo, mentionBtn->isChecked(), staged);
            completer->clearPicked();
            staged.clear();
            refreshFiles();
        }
        cancelCompose();
    });
    // slowmode: what's written waits in the box (edits and bots' commands don't count)
    compose->holdSend = [this](const QString &text) { return !editing && slowmodeLeft() > 0 && !isCommand(text); };
    connect(compose, &ComposeEdit::filesAdded, this, &ChannelPane::addFiles);
    connect(&Prefs::instance(), &Prefs::changed, this, [this](Prefs::Key k) {
        if (k == Prefs::ChatFontFamily || k == Prefs::ChatFontSize)
            compose->setFont(theme::chatFont());
        else if (k == Prefs::ShowChannelTopic && current)
            refreshHeader();
    });
    emojiBtn = emoji;
    connect(emoji, &QToolButton::clicked, this, &ChannelPane::showEmojiPicker);
    connect(attach, &QToolButton::clicked, this, [this] {
        const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Upload Files"));
        static const QMimeDatabase mimes;
        QList<OutgoingFile> files;
        for (const QString &p : paths) {
            const QFileInfo fi(p);
            files << OutgoingFile { fi.fileName(), fi.absoluteFilePath(), {}, mimes.mimeTypeForFile(fi).name(), fi.size() };
        }
        addFiles(files);
    });
    setAcceptDrops(true);
    connect(threadsBtn, &QToolButton::clicked, this, &ChannelPane::browseThreads);
    connect(pinsBtn, &QToolButton::clicked, this, &ChannelPane::showPins);
    connect(callBtn, &QToolButton::clicked, this, [this] { emit callWanted(current); });
    connect(compose, &ComposeEdit::cancelled, this, &ChannelPane::cancelCompose);
    connect(compose, &ComposeEdit::typed, this, [this] {
        if (current && !editing)
            emit typingStarted(current);
    });
    connect(compose, &ComposeEdit::editLastRequested, this, [this] {
        const QList<Message> list = this->store->messages.value(current);
        for (auto it = list.crbegin(); it != list.crend(); ++it) {
            if (it->authorId == this->store->selfId && !it->pending && it->sendError.isEmpty()) {
                startEdit(it->id);
                return;
            }
        }
    });
    membersTimer = new QTimer(this);
    membersTimer->setSingleShot(true);
    membersTimer->setInterval(150);
    connect(membersTimer, &QTimer::timeout, this, [this] {
        const Channel *ch = this->store->channel(current);
        if (!ch || ch->isDm())
            return;
        const int scroll = members->verticalScrollBar()->value();
        members->showGuild(ch->guildId);
        members->verticalScrollBar()->setValue(scroll);
    });
    connect(membersBtn, &QToolButton::toggled, this, [this](bool on) {
        members->setVisible(on);
        emit memberListToggled(on);
    });
}

void ChannelPane::setNavigation(bool back, bool forward)
{
    backBtn->setEnabled(back);
    fwdBtn->setEnabled(forward);
}

void ChannelPane::showPins()
{
    if (current)
        emit pinsWanted(current, pinsBtn->mapToGlobal(QPoint(pinsBtn->width(), pinsBtn->height())));
}

void ChannelPane::showEmojiPicker()
{
    const Channel *ch = store->channel(current);
    if (!ch)
        return;
    auto *picker = new EmojiPicker(store, ch->guildId, this);
    connect(picker, &EmojiPicker::picked, this, [this](const Reaction &r, const QString &markup) {
        // a custom one goes in as :name: and is sent as its markup, like from the completer
        if (r.emojiId) {
            completer->addPicked(r.emoji, markup);
            compose->insertPlainText(r.emoji + QLatin1Char(' '));
        } else {
            compose->insertPlainText(markup);
        }
        compose->setFocus();
    });
    picker->popup(emojiBtn->mapToGlobal(QPoint(emojiBtn->width(), 0)));
}

void ChannelPane::focusSearch()
{
    search->setFocus();
    search->selectAll();
}

void ChannelPane::insertMention(Snowflake userId)
{
    const Channel *ch = store->channel(current);
    const QString text = QLatin1Char('@') + store->nameIn(ch ? ch->guildId : 0, userId);
    completer->addPicked(text, QStringLiteral("<@%1>").arg(userId));
    compose->insertPlainText(text + QLatin1Char(' '));
    compose->setFocus();
}

void ChannelPane::browseThreads()
{
    const Channel *ch = store->channel(current);
    if (!ch || ch->isDm())
        return;
    // from inside a thread: the threads of the channel it's in
    const Snowflake channelId = ch->kind == ChannelKind::Thread ? ch->parentId : ch->id;
    emit threadsWanted(channelId, threadsBtn->mapToGlobal(QPoint(threadsBtn->width(), threadsBtn->height())));
}

void ChannelPane::addFiles(const QList<OutgoingFile> &files)
{
    if (!current || files.isEmpty())
        return;
    for (const OutgoingFile &f : files)
        if (staged.size() < MaxFiles)
            staged << f;
    refreshFiles();
    compose->setFocus();
}

void ChannelPane::refreshFiles()
{
    QLayout *fl = filesBar->layout();
    while (QLayoutItem *item = fl->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    for (qsizetype i = 0; i < staged.size(); ++i) {
        const OutgoingFile &f = staged.at(i);
        auto *b = new QToolButton(filesBar);
        b->setFont(theme::smallFont());
        b->setAutoRaise(true);
        b->setIcon(icons::get(QStringLiteral("close")));
        b->setIconSize(QSize(8, 8));
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setText(QStringLiteral("%1 (%2)").arg(f.filename, QLocale().formattedDataSize(f.size, 1, QLocale::DataSizeTraditionalFormat)));
        b->setToolTip(tr("Don't send %1").arg(f.filename));
        connect(b, &QToolButton::clicked, this, [this, i] {
            if (i < staged.size())
                staged.removeAt(i);
            refreshFiles();
        });
        fl->addWidget(b);
    }
    static_cast<QHBoxLayout *>(fl)->addStretch(1);
    filesBar->setVisible(!staged.isEmpty());
    compose->setSendEmpty(!staged.isEmpty());
}

void ChannelPane::dragEnterEvent(QDragEnterEvent *e)
{
    if (current && (hasLocalFiles(e->mimeData()) || e->mimeData()->hasImage()))
        e->acceptProposedAction();
}

void ChannelPane::dropEvent(QDropEvent *e)
{
    addFiles(filesFrom(e->mimeData()));
    e->acceptProposedAction();
}

void ChannelPane::showChannel(Snowflake channelId)
{
    const bool switching = channelId != current;
    if (switching) {
        // the half written message, the reply and the files stay with the channel they're for
        if (current) {
            Draft d;
            d.text = editing ? draft : compose->toPlainText();
            d.replyTo = editing ? 0 : replyingTo;
            d.ping = mentionBtn->isChecked();
            d.files = staged;
            d.picked = completer->pickedSoFar();
            if (d.text.trimmed().isEmpty() && !d.replyTo && d.files.isEmpty())
                drafts.remove(current);
            else
                drafts.insert(current, d);
        }
        cancelCompose();
        compose->clear();
        completer->setChannel(channelId);
        staged.clear();
    }
    current = channelId;
    if (switching) {
        const Draft d = drafts.take(channelId);
        compose->setPlainText(d.text);
        compose->moveCursor(QTextCursor::End);
        completer->setPicked(d.picked);
        staged = d.files;
        refreshFiles();
        if (d.replyTo && store->message(channelId, d.replyTo)) {
            startReply(d.replyTo);
            mentionBtn->setChecked(d.ping);
            mentionBtn->setText(d.ping ? tr("@ On") : tr("@ Off"));
        }
    }
    setTyping(store->typingNames(channelId));
    if (!store->channel(channelId))
        return;
    refreshHeader();
    messages->setChannel(channelId);
}

void ChannelPane::refreshHeader()
{
    const Snowflake channelId = current;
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
    else if (ch->kind == ChannelKind::Thread)
        icon = QStringLiteral("thread");
    iconLabel->setPixmap(icons::pixmap(icon, 14, c.textDim));

    titleLabel->setText(dm ? store->channelTitle(channelId) : ch->name);
    // a thread has no topic, say where it is instead
    const Channel *parent = ch->kind == ChannelKind::Thread ? store->channel(ch->parentId) : nullptr;
    const QString topic = parent ? tr("Thread in #%1%2").arg(parent->name, ch->archived ? tr(", archived") : QString()) : ch->topic;
    // blanked rather than hidden, the label is what keeps the title on the left
    topicLabel->setText(pref(Prefs::ShowChannelTopic) ? topic : QString());
    topicLabel->setToolTip(topic);

    if (dm) {
        members->showRecipients(channelId);
        membersBtn->setText(QString::number(ch->recipients.size() + 1));
    } else {
        members->showGuild(ch->guildId);
        membersBtn->setText(QString::number(store->guilds.value(ch->guildId).memberCount));
    }

    refreshSlowmode();
    threadsBtn->setEnabled(!dm);
    callBtn->setVisible(dm);
    callBar->showChannel(dm ? channelId : 0);
    // a call going on here: joining it, not starting one
    callBtn->setToolTip(store->callMembers.value(ch->id).isEmpty() ? tr("Start a call") : tr("Join the call"));
    joinBtn->setVisible(ch->kind == ChannelKind::Thread && !ch->joined && !ch->archived);
    compose->setPlaceholderText(dm || parent ? tr("Message %1").arg(store->channelTitle(channelId))
                                             : tr("Message #%1").arg(ch->name));
}

bool ChannelPane::isCommand(const QString &text) const
{
    if (!text.startsWith(QLatin1Char('/')))
        return false;
    const Channel *ch = store->channel(current);
    const Snowflake scope = ch && ch->guildId ? ch->guildId : current;
    const QString name = text.mid(1).section(QLatin1Char(' '), 0, 0);
    for (const AppCommand &cmd : store->commands.value(scope))
        if (cmd.type == 1 && cmd.name.compare(name, Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

int ChannelPane::slowmodeLeft() const
{
    const QDateTime until = store->slowUntil.value(current);
    if (!until.isValid())
        return 0;
    // rounded up: "1s" until it's actually over
    const qint64 ms = QDateTime::currentDateTimeUtc().msecsTo(until);
    return ms > 0 ? int((ms + 999) / 1000) : 0;
}

void ChannelPane::refreshSlowmode()
{
    const Channel *ch = store->channel(current);
    const int every = ch ? ch->slowmode : 0;
    const int left = every ? slowmodeLeft() : 0;
    // 30s, 5m, 2h for the setting; 45s, 4:59, 1:59:59 for the wait
    const auto setting = [](int s) {
        if (s >= 3600 && s % 3600 == 0)
            return QStringLiteral("%1h").arg(s / 3600);
        if (s >= 60 && s % 60 == 0)
            return QStringLiteral("%1m").arg(s / 60);
        return QStringLiteral("%1s").arg(s);
    };
    const auto wait = [](int s) {
        if (s < 60)
            return QStringLiteral("%1s").arg(s);
        const QString ms = QStringLiteral("%1:%2").arg((s / 60) % 60, s >= 3600 ? 2 : 1, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'));
        return s >= 3600 ? QStringLiteral("%1:%2").arg(s / 3600).arg(ms) : ms;
    };
    const QColor &colour = left ? theme::colors().textBright : theme::colors().textDim;
    slowmodeLabel->setStyleSheet(QStringLiteral("color: %1;").arg(colour.name()));
    if (!every) {
        slowmodeLabel->clear();
        slowmodeLabel->setToolTip(QString());
    } else if (left) {
        slowmodeLabel->setText(tr("Slowmode: %1 until you can send").arg(wait(left)));
        slowmodeLabel->setToolTip(tr("One message every %1 here").arg(setting(every)));
    } else if (slowmodeExempt && slowmodeExempt(current)) {
        slowmodeLabel->setText(tr("Slowmode: %1, not for you").arg(setting(every)));
        slowmodeLabel->setToolTip(tr("You can manage messages here, so slowmode skips you"));
    } else {
        slowmodeLabel->setText(tr("Slowmode: %1").arg(setting(every)));
        slowmodeLabel->setToolTip(tr("One message every %1 here").arg(setting(every)));
    }
    // ticking only while there's something to count
    if (left && !slowTick->isActive())
        slowTick->start();
    else if (!left)
        slowTick->stop();
}

void ChannelPane::startReply(Snowflake messageId)
{
    const Message *m = store->message(current, messageId);
    const Channel *ch = store->channel(current);
    if (!m || !ch)
        return;
    if (editing)
        cancelCompose();
    replyingTo = messageId;
    const QString who = store->nameIn(ch->guildId, m->authorId).toHtmlEscaped();
    modeLabel->setText(tr("Replying to <b style=\"color:%1\">%2</b>").arg(theme::colors().textBright.name(), who));
    // pinging yourself does nothing
    mentionBtn->setVisible(m->authorId != store->selfId);
    mentionBtn->setChecked(pref(Prefs::ReplyMention));
    mentionBtn->setText(mentionBtn->isChecked() ? tr("@ On") : tr("@ Off"));
    modeBar->show();
    compose->setCancellable(true);
    compose->setFocus();
}

void ChannelPane::startEdit(Snowflake messageId)
{
    const Message *m = store->message(current, messageId);
    if (!m || m->authorId != store->selfId || m->pending || !m->sendError.isEmpty())
        return;
    if (!editing)
        draft = compose->toPlainText();
    replyingTo = 0;
    editing = messageId;
    modeLabel->setText(tr("Editing message, Enter saves, Esc cancels"));
    mentionBtn->hide();
    modeBar->show();
    compose->setCancellable(true);
    compose->setPlainText(m->content);
    compose->moveCursor(QTextCursor::End);
    compose->setFocus();
}

void ChannelPane::refreshCompletions()
{
    completer->refreshNow();
}

void ChannelPane::setClosable(bool on)
{
    closeBtn->setVisible(on);
}

void ChannelPane::toggleRecording()
{
    ClipRecorder *rec = ClipRecorder::instance();
    if (!rec || !current)
        return;
    if (!recordingHere) {
        if (rec->recording())
            rec->cancel(); // going in another tab: that one's dropped
        if (!rec->start())
            return;
        recordingHere = current;
        recordBtn->setIcon(icons::get(QStringLiteral("mic"), theme::colors().dnd));
        mentionBtn->hide();
        modeLabel->setText(tr("Recording... click the microphone to send, Esc to cancel"));
        modeBar->show();
        compose->setCancellable(true);
        return;
    }
    const ClipRecorder::Clip clip = rec->stop();
    const Snowflake channel = std::exchange(recordingHere, 0);
    recordBtn->setIcon(icons::get(QStringLiteral("mic")));
    mentionBtn->show();
    modeBar->hide();
    compose->setCancellable(editing || replyingTo);
    // a click and nothing said isn't worth sending
    if (clip.seconds < 0.5 || clip.ogg.isEmpty())
        return;
    OutgoingFile f;
    f.filename = QStringLiteral("voice-message.ogg");
    f.data = clip.ogg;
    f.mimeType = QStringLiteral("audio/ogg");
    f.size = clip.ogg.size();
    f.durationSecs = clip.seconds;
    f.waveform = clip.waveform;
    // voice messages go alone: no text, no other files
    emit sendRequested(channel, QString(), replyingTo, mentionBtn->isChecked(), { f });
}

void ChannelPane::cancelCompose()
{
    if (recordingHere) {
        if (ClipRecorder *rec = ClipRecorder::instance())
            rec->cancel();
        recordingHere = 0;
        recordBtn->setIcon(icons::get(QStringLiteral("mic")));
        mentionBtn->show();
    }
    if (editing) {
        compose->setPlainText(draft);
        compose->moveCursor(QTextCursor::End);
    }
    draft.clear();
    editing = 0;
    replyingTo = 0;
    modeBar->hide();
    compose->setCancellable(false);
}

void ChannelPane::reloadMessages()
{
    messages->reload();
}

void ChannelPane::refreshMessages()
{
    messages->refresh();
}

void ChannelPane::refreshMembers()
{
    if (!membersTimer->isActive())
        membersTimer->start();
}

QByteArray ChannelPane::splitState() const
{
    return split->saveState();
}

void ChannelPane::restoreSplitState(const QByteArray &state)
{
    split->restoreState(state);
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
    if (names.isEmpty() || !pref(Prefs::ShowTyping))
        typingLabel->clear();
    else if (names.size() == 1)
        typingLabel->setText(tr("%1 is typing...").arg(names.first()));
    else if (names.size() <= 3)
        typingLabel->setText(tr("%1 and %2 are typing...")
                                 .arg(names.mid(0, names.size() - 1).join(QStringLiteral(", ")), names.last()));
    else
        typingLabel->setText(tr("Several people are typing..."));
}

} // namespace tc
