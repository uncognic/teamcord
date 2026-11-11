#include "ui/Completer.h"

#include "model/Prefs.h"
#include "ui/Avatars.h"
#include "ui/EmojiPicker.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <QKeyEvent>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTextBlock>

#include <algorithm>

namespace tc {

namespace {

constexpr int MaxShown = 8;

// how well a name fits: its start beats a word's start beats anywhere, -1 not at all
int fit(const QString &name, const QString &query)
{
    if (query.isEmpty())
        return 1;
    const qsizetype at = name.indexOf(query, 0, Qt::CaseInsensitive);
    if (at < 0)
        return -1;
    if (at == 0)
        return 300;
    const QChar before = name.at(at - 1);
    return before == QLatin1Char(' ') || before == QLatin1Char('_') || before == QLatin1Char('-') ? 200 : 100;
}

} // namespace

Completer::Completer(const Store *store, QPlainTextEdit *edit, QWidget *popupParent)
    : QObject(edit), store(store), edit(edit), popupParent(popupParent)
{
    const auto &c = theme::colors();
    list = new QListWidget(popupParent);
    list->setFocusPolicy(Qt::NoFocus);
    list->setUniformItemSizes(true);
    list->setIconSize(QSize(16, 16));
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setStyleSheet(QStringLiteral("QListWidget { background: %1; border: 1px solid %2; }").arg(c.window.name(), c.border.name()));
    list->hide();
    connect(list, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
        list->setCurrentItem(item);
        pick();
        this->edit->setFocus();
    });
    connect(edit, &QPlainTextEdit::textChanged, this, &Completer::refresh);
    connect(edit, &QPlainTextEdit::cursorPositionChanged, this, &Completer::refresh);
}

void Completer::setChannel(Snowflake channelId)
{
    channel = channelId;
    picked.clear();
    hide();
}

bool Completer::active() const
{
    return list->isVisible();
}

void Completer::clearPicked()
{
    picked.clear();
}

void Completer::hide()
{
    list->hide();
    shown.clear();
}

void Completer::refresh()
{
    // the word being typed: from a trigger at the start or after a space, up to the cursor
    const QTextCursor cursor = edit->textCursor();
    const QString line = cursor.block().text().left(cursor.positionInBlock());
    // a slash command: only at the very start, while its name is being typed
    static const QRegularExpression slash(QStringLiteral("^/([\\w-]{0,32})$"));
    if (const auto sm = slash.match(line); sm.hasMatch() && cursor.block().position() == 0 && !cursor.hasSelection()) {
        const Channel *ch = store->channel(channel);
        if (!ch)
            return hide();
        tokenStart = 0;
        if (tokenStart == dismissedAt)
            return hide();
        const Snowflake scope = ch->guildId ? ch->guildId : channel;
        if (!store->commands.contains(scope)) {
            emit commandsWanted(channel);
            return hide();
        }
        QList<Suggestion> found;
        const QString q = sm.captured(1);
        for (const AppCommand &cmd : store->commands.value(scope)) {
            const int at = cmd.name.indexOf(q, 0, Qt::CaseInsensitive);
            if (at < 0 || cmd.type != 1)
                continue;
            Suggestion s;
            s.label = QLatin1Char('/') + cmd.name;
            s.detail = cmd.appName.isEmpty() ? cmd.description : cmd.appName + QStringLiteral(": ") + cmd.description;
            s.insert = s.label;
            s.score = at == 0 ? 2 : 1;
            found << s;
        }
        if (found.isEmpty())
            return hide();
        std::stable_sort(found.begin(), found.end(), [](const Suggestion &a, const Suggestion &b) {
            return a.score != b.score ? a.score > b.score : a.label < b.label;
        });
        return showList(found);
    }
    static const QRegularExpression token(QStringLiteral("(?:^|\\s)([@#:])([\\w-]{0,32})$"));
    const auto m = token.match(line);
    if (!m.hasMatch() || cursor.hasSelection()) {
        dismissedAt = -1;
        return hide();
    }
    const QChar trigger = m.captured(1).at(0);
    const QString query = m.captured(2);
    tokenStart = cursor.block().position() + int(m.capturedStart(1));
    if (tokenStart == dismissedAt)
        return hide();
    const Channel *ch = store->channel(channel);
    if (!ch)
        return hide();

    QList<Suggestion> found;
    if (trigger == QLatin1Char('@'))
        found = people(query);
    else if (trigger == QLatin1Char('#') && ch->guildId)
        found = channels(query);
    else if (trigger == QLatin1Char(':') && query.size() >= 2)
        found = emoji(query);
    if (found.isEmpty())
        return hide();

    std::stable_sort(found.begin(), found.end(), [](const Suggestion &a, const Suggestion &b) {
        return a.score != b.score ? a.score > b.score : a.label.compare(b.label, Qt::CaseInsensitive) < 0;
    });
    showList(found);
}

void Completer::showList(const QList<Suggestion> &found)
{
    shown = found.mid(0, MaxShown);
    list->clear();
    const auto &c = theme::colors();
    for (const Suggestion &s : std::as_const(shown)) {
        auto *item = new QListWidgetItem(s.icon.isNull() ? QIcon() : QIcon(s.icon),
                                         s.detail.isEmpty() ? s.label : s.label + QStringLiteral("   ") + s.detail, list);
        item->setForeground(c.text);
    }
    list->setCurrentRow(0);

    // just above the box, as wide as it needs
    const int rowH = list->sizeHintForRow(0);
    const int h = rowH * int(shown.size()) + 4;
    const QPoint at = edit->mapTo(popupParent, QPoint(0, 0));
    list->setGeometry(at.x(), at.y() - h - 2, qMin(shown.first().label.startsWith(QLatin1Char('/')) ? 520 : 320, edit->width()), h);
    list->raise();
    list->show();
}

QList<Completer::Suggestion> Completer::people(const QString &query) const
{
    const Channel *ch = store->channel(channel);
    const Snowflake guildId = ch->guildId;
    QSet<Snowflake> ids;
    if (guildId) {
        for (auto it = store->members.value(guildId).cbegin(); it != store->members.value(guildId).cend(); ++it)
            ids.insert(it.key());
    } else {
        for (Snowflake id : ch->recipients)
            ids.insert(id);
    }
    // whoever spoke here lately, they're the likely ones
    QHash<Snowflake, int> recent;
    const QList<Message> msgs = store->messages.value(channel);
    for (qsizetype i = msgs.size() - 1, n = 0; i >= 0 && n < 200; --i, ++n)
        if (!recent.contains(msgs.at(i).authorId))
            recent.insert(msgs.at(i).authorId, int(recent.size()));
    for (auto it = recent.cbegin(); it != recent.cend(); ++it)
        ids.insert(it.key());
    ids.remove(store->selfId);

    QList<Suggestion> out;
    const qreal dpr = edit->devicePixelRatioF();
    for (Snowflake id : std::as_const(ids)) {
        const User *u = store->user(id);
        if (!u)
            continue;
        const QString name = store->nameIn(guildId, id);
        const int score = qMax(fit(name, query), fit(u->name, query));
        if (score < 0)
            continue;
        Suggestion s;
        s.label = name;
        s.detail = u->name != name ? u->name : QString();
        s.insert = QLatin1Char('@') + name;
        s.markup = QStringLiteral("<@%1>").arg(id);
        s.icon = avatars::user(*store, id, 16, dpr);
        s.score = score + (recent.contains(id) ? 50 - qMin(recent.value(id), 49) : 0);
        out << s;
    }
    if (guildId)
        for (const QString &all : { QStringLiteral("everyone"), QStringLiteral("here") })
            if (fit(all, query) >= 0)
                out << Suggestion { QLatin1Char('@') + all, tr("notifies everyone who can see this"), QLatin1Char('@') + all, {}, {},
                                    fit(all, query) - 1 };
    return out;
}

QList<Completer::Suggestion> Completer::channels(const QString &query) const
{
    const Channel *ch = store->channel(channel);
    QList<Suggestion> out;
    const QPixmap hash = icons::pixmap(QStringLiteral("hash"), 16, theme::colors().textDim);
    for (Snowflake id : store->guilds.value(ch->guildId).channels) {
        const Channel *c = store->channel(id);
        if (!c || c->hidden || c->kind == ChannelKind::Category || c->kind == ChannelKind::Voice)
            continue;
        const int score = fit(c->name, query);
        if (score < 0)
            continue;
        out << Suggestion { QLatin1Char('#') + c->name, {}, QLatin1Char('#') + c->name, QStringLiteral("<#%1>").arg(id), hash, score };
    }
    return out;
}

QList<Completer::Suggestion> Completer::emoji(const QString &query) const
{
    QList<Suggestion> out;
    // this server's own first, they're why people type colons
    const Channel *ch = store->channel(channel);
    const qreal dpr = edit->devicePixelRatioF();
    if (ch && ch->guildId)
        for (const GuildEmoji &e : store->guilds.value(ch->guildId).emojis) {
            if (!e.available || (e.animated && !store->selfPremium))
                continue;
            const int score = fit(e.name, query);
            if (score < 0)
                continue;
            const QString name = QLatin1Char(':') + e.name + QLatin1Char(':');
            out << Suggestion { name, {}, name, QStringLiteral("<%1:%2:%3>").arg(e.animated ? QStringLiteral("a") : QString(), e.name).arg(e.id),
                                avatars::emoji(e.id, 16, dpr), score + 20 };
        }
    for (const auto &[text, name] : emojiNames()) {
        const QString code = QString(name).replace(QLatin1Char(' '), QLatin1Char('_'));
        const int score = fit(code, query);
        if (score < 0)
            continue;
        out << Suggestion { text + QStringLiteral("  :") + code + QLatin1Char(':'), {}, text, {}, {}, score };
        if (out.size() > 200)
            break;
    }
    return out;
}

bool Completer::handleKey(QKeyEvent *e)
{
    if (!active())
        return false;
    switch (e->key()) {
    case Qt::Key_Up:
        list->setCurrentRow(qMax(0, list->currentRow() - 1));
        return true;
    case Qt::Key_Down:
        list->setCurrentRow(qMin(list->count() - 1, list->currentRow() + 1));
        return true;
    case Qt::Key_Tab:
    case Qt::Key_Return:
    case Qt::Key_Enter:
        pick();
        return true;
    case Qt::Key_Escape:
        dismissedAt = tokenStart;
        hide();
        return true;
    default:
        return false;
    }
}

void Completer::pick()
{
    const int row = list->currentRow();
    if (row < 0 || row >= shown.size())
        return;
    const Suggestion s = shown.at(row);
    QTextCursor cursor = edit->textCursor();
    cursor.setPosition(tokenStart);
    cursor.setPosition(edit->textCursor().position(), QTextCursor::KeepAnchor);
    cursor.insertText(s.insert + QLatin1Char(' '));
    edit->setTextCursor(cursor);
    if (!s.markup.isEmpty())
        picked.insert(s.insert, s.markup);
    hide();
    if (s.insert.startsWith(QLatin1Char('/')) && tokenStart == 0)
        emit commandPicked(s.insert.mid(1));
}

QString Completer::resolve(const QString &text) const
{
    QString out = text;
    // longest first, so "@ann" doesn't eat the start of "@anna"
    QStringList keys = picked.keys();
    std::sort(keys.begin(), keys.end(), [](const QString &a, const QString &b) { return a.size() > b.size(); });
    for (const QString &key : std::as_const(keys)) {
        const QRegularExpression re(QRegularExpression::escape(key) + QStringLiteral("(?![\\w-])"));
        out.replace(re, picked.value(key));
    }
    return out;
}

} // namespace tc
