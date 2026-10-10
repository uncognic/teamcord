#include "ui/MessageMenu.h"

#include "model/Prefs.h"
#include "model/Store.h"
#include "net/Client.h"
#include "ui/ChannelPane.h"
#include "ui/EmojiPicker.h"

#include <QClipboard>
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
    }
    menu.addAction(tr("Copy Text"), [text = m.content] { copy(text); })->setEnabled(!m.content.isEmpty());
    if (!m.pending && !failed) {
        menu.addAction(tr("Copy Message Link"), [=] {
            const QString where = guildId ? QString::number(guildId) : QStringLiteral("@me");
            copy(QStringLiteral("https://discord.com/channels/%1/%2/%3").arg(where).arg(channelId).arg(messageId));
        });
        menu.addAction(tr("Copy Message ID"), [=] { copy(QString::number(messageId)); });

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
