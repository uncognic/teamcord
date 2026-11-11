#include "ui/MessageMenu.h"

#include "ui/QuickSwitcher.h"

#include "model/Prefs.h"
#include "model/Store.h"
#include "net/Client.h"
#include "ui/ChannelPane.h"
#include "ui/EmojiPicker.h"
#include "ui/Markdown.h"
#include "ui/MessageView.h"

#include <QClipboard>
#include <QInputDialog>
#include <QLineEdit>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QTimer>

namespace tc::messagemenu {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("MessageMenu", text);
}

void copy(const QString &text)
{
    QGuiApplication::clipboard()->setText(text);
}

} // namespace

void show(Client *client, const Store *store, ChannelPane *pane, Snowflake messageId, const QPoint &globalPos,
          QWidget *parent)
{
    const Snowflake channelId = pane->channelId();
    const Message *found = store->message(channelId, messageId);
    const Channel *ch = store->channel(channelId);
    if (!found || !ch)
        return;
    // the store can change while the menu is open, keep our own copy
    const Message m = *found;
    const Snowflake guildId = ch->guildId;
    const bool failed = !m.sendError.isEmpty();
    QPointer<QWidget> owner(parent);

    QMenu menu(parent);
    MessageView *view = pane->messageView();
    if (view->hasSelection()) {
        QAction *copySel = menu.addAction(tr("&Copy"), view, &MessageView::copySelection);
        copySel->setShortcut(QKeySequence::Copy);
        menu.addSeparator();
    }
    if (m.deleted) {
        menu.addAction(tr("Copy Text"), [text = m.content] { copy(text); })->setEnabled(!m.content.isEmpty());
        menu.addAction(tr("Copy Message ID"), [=] { copy(QString::number(messageId)); });
        menu.addSeparator();
        menu.addAction(tr("Remove from Log"), [=] { client->forgetDeleted(channelId, messageId); });
        menu.exec(globalPos);
        return;
    }
    if (failed) {
        menu.addAction(tr("Resend"), [=] { client->resendMessage(channelId, messageId); });
        menu.addAction(tr("Remove"), [=] { client->deleteMessage(channelId, messageId); });
        menu.addSeparator();
    }

    // plain messages and replies, system messages (joins, pins) can't be answered or edited
    const bool userMessage = m.type == 0 || m.type == 19;
    if (!m.pending && !failed && userMessage) {
        menu.addAction(tr("Reply"), [=] { pane->startReply(messageId); });
        if (m.authorId == store->selfId)
            menu.addAction(tr("Edit Message"), [=] { pane->startEdit(messageId); });
        menu.addAction(tr("Add Reaction..."), [=] {
            if (!owner)
                return;
            // after the menu is gone, a popup opened while it closes gets closed along with it
            QTimer::singleShot(0, owner, [=] {
                auto *picker = new EmojiPicker(store, guildId, owner);
                QObject::connect(picker, &EmojiPicker::picked, client, [=](const Reaction &emoji, const QString &) {
                    client->addReaction(channelId, messageId, emoji);
                });
                picker->popup(globalPos);
            });
        });
        menu.addSeparator();
    }

    if (m.threadId) {
        menu.addAction(tr("Open Thread"), [=] { emit pane->threadOpenRequested(m.threadId, false); });
        menu.addSeparator();
    } else if (!m.pending && !failed && userMessage && (ch->kind == ChannelKind::Text || ch->kind == ChannelKind::Announcement)) {
        menu.addAction(tr("Create Thread..."), [=] {
            if (!owner)
                return;
            // its first words make a fine default name
            QString suggestion = markdown::plainText(m.content, {});
            if (suggestion.size() > 40) {
                // whole words only
                suggestion.truncate(40);
                const qsizetype space = suggestion.lastIndexOf(QLatin1Char(' '));
                if (space > 10)
                    suggestion.truncate(space);
            }
            suggestion = suggestion.trimmed();
            bool ok = false;
            const QString name = QInputDialog::getText(owner, tr("Create Thread"), tr("Thread name:"), QLineEdit::Normal, suggestion, &ok);
            if (!ok || name.trimmed().isEmpty())
                return;
            QPointer<ChannelPane> where(pane);
            client->createThread(channelId, messageId, name, {}, {}, [where](Snowflake id) {
                if (where && id)
                    emit where->threadOpenRequested(id, false);
            });
        });
        menu.addSeparator();
    }
    if (!m.pending && !failed)
        menu.addAction(tr("Mark &Unread\tAlt+Click"), [=] {
            if (const Snowflake readUpTo = client->markUnread(channelId, messageId))
                pane->messageView()->setUnreadMarker(readUpTo);
        });
    menu.addAction(tr("Copy Text"), [text = m.content] { copy(text); })->setEnabled(!m.content.isEmpty());
    if (!m.pending && !failed) {
        menu.addAction(tr("Copy Message Link"), [=] {
            const QString where = guildId ? QString::number(guildId) : QStringLiteral("@me");
            copy(QStringLiteral("https://discord.com/channels/%1/%2/%3").arg(where).arg(channelId).arg(messageId));
        });
        menu.addAction(tr("Copy Message ID"), [=] { copy(QString::number(messageId)); });
        menu.addAction(tr("&Forward..."), [=] {
            // where to: the quick switcher, picking instead of opening
            if (!owner)
                return;
            auto *pick = new QuickSwitcher(store, {}, owner->window());
            QObject::connect(pick, &QuickSwitcher::chosen, client, [=](Snowflake to, bool) { client->forwardMessage(channelId, messageId, to); });
            pick->popup();
        });
        // apps' message commands
        const Snowflake scope = guildId ? guildId : channelId;
        if (!store->commands.contains(scope))
            client->fetchCommands(channelId);
        QList<AppCommand> apps;
        for (const AppCommand &cmd : store->commands.value(scope))
            if (cmd.type == 3)
                apps << cmd;
        if (!apps.isEmpty()) {
            QMenu *sub = menu.addMenu(tr("&Apps"));
            for (const AppCommand &cmd : std::as_const(apps))
                sub->addAction(cmd.appName.isEmpty() ? cmd.name : QStringLiteral("%1 (%2)").arg(cmd.name, cmd.appName),
                               [=] { client->runAppCommand(channelId, cmd, messageId); });
        }

        if (m.authorId == store->selfId || client->canManageMessages(channelId)) {
            menu.addSeparator();
            menu.addAction(tr("Delete Message"), [=, text = m.content] {
                // shift skips the question, like discord, and so does turning it off
                if (pref(Prefs::ConfirmDelete) && !(QGuiApplication::keyboardModifiers() & Qt::ShiftModifier)) {
                    QString preview = text.left(200);
                    if (preview.size() < text.size())
                        preview += QStringLiteral("...");
                    const QString question = preview.isEmpty()
                                                 ? tr("Delete this message?")
                                                 : tr("Delete this message?\n\n%1").arg(preview);
                    if (QMessageBox::question(owner, tr("Delete Message"), question) != QMessageBox::Yes)
                        return;
                }
                client->deleteMessage(channelId, messageId);
            });
        }
    }
    menu.exec(globalPos);
}

} // namespace tc::messagemenu
