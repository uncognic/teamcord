#include "ui/MessageLogDialog.h"

#include "model/Store.h"
#include "net/Client.h"
#include "ui/Markdown.h"
#include "ui/Theme.h"

#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace tc {

namespace {

enum Roles { ChannelRole = Qt::UserRole + 1, MessageRole, DeletedRole, SearchRole };

} // namespace

MessageLogDialog::MessageLogDialog(const Store *store, Client *client, QWidget *parent)
    : QDialog(parent), store(store), client(client)
{
    setWindowTitle(tr("Message Log"));
    resize(860, 520);
    auto *root = new QVBoxLayout(this);

    auto *top = new QHBoxLayout;
    search = new QLineEdit(this);
    search->setPlaceholderText(tr("Search the log: text, person, channel or server"));
    search->setClearButtonEnabled(true);
    top->addWidget(search, 1);
    count = new QLabel(this);
    top->addWidget(count);
    root->addLayout(top);

    list = new QTreeWidget(this);
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->setAlternatingRowColors(true);
    list->setHeaderLabels({ tr("When"), tr(""), tr("Where"), tr("Who"), tr("What it said") });
    list->header()->setStretchLastSection(true);
    list->setColumnWidth(0, 130);
    list->setColumnWidth(1, 60);
    list->setColumnWidth(2, 170);
    list->setColumnWidth(3, 110);
    root->addWidget(list, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    QPushButton *folder = buttons->addButton(tr("Open Folder"), QDialogButtonBox::ActionRole);
    QPushButton *clear = buttons->addButton(tr("Clear Log..."), QDialogButtonBox::ActionRole);
    root->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(folder, &QPushButton::clicked, this, [store] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(messagelog::path(store->selfId)).path()));
    });
    connect(clear, &QPushButton::clicked, this, [this, store] {
        if (QMessageBox::question(this, windowTitle(), tr("Delete everything in the message log for this account?"),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
            != QMessageBox::Yes)
            return;
        messagelog::clear(store->selfId);
        list->clear();
        filter();
    });

    connect(search, &QLineEdit::textChanged, this, &MessageLogDialog::filter);
    connect(list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        // a deleted one is gone from discord, only edited ones have somewhere to go
        if (!item->data(0, DeletedRole).toBool())
            emit messageWanted(item->data(0, ChannelRole).toULongLong(), item->data(0, MessageRole).toULongLong());
    });
    connect(client, &Client::messageLogged, this, [this](const messagelog::Entry &e) {
        add(e, true);
        filter();
    });

    const QList<messagelog::Entry> entries = messagelog::readAll(store->selfId);
    list->setUpdatesEnabled(false);
    for (qsizetype i = entries.size() - 1; i >= 0; --i)
        add(entries.at(i), false);
    list->setUpdatesEnabled(true);
    filter();
}

void MessageLogDialog::add(const messagelog::Entry &e, bool atTop)
{
    const auto &c = theme::colors();
    auto *item = new QTreeWidgetItem;
    item->setText(0, QLocale().toString(e.when.toLocalTime(), QLocale::ShortFormat));
    item->setText(1, e.deleted ? tr("deleted") : tr("edited"));
    item->setForeground(1, e.deleted ? c.dnd : c.idle);
    const QString where = e.guild.isEmpty() ? e.channel : QStringLiteral("%1 > %2").arg(e.guild, e.channel);
    item->setText(2, where);
    item->setText(3, e.author);
    QString text = markdown::plainText(e.content, {});
    if (!e.attachments.isEmpty())
        text += (text.isEmpty() ? QString() : QStringLiteral("  ")) + (e.attachments.size() == 1 ? tr("[1 file]") : tr("[%1 files]").arg(e.attachments.size()));
    if (!e.deleted)
        text = tr("was: %1   now: %2").arg(markdown::plainText(e.before, {}), text);
    item->setText(4, text);
    // the whole thing on hover, line breaks and all
    QString tip = e.deleted ? e.content : tr("Before:\n%1\n\nAfter:\n%2").arg(e.before, e.content);
    if (!e.attachments.isEmpty())
        tip += QStringLiteral("\n\n") + e.attachments.join(QLatin1Char('\n'));
    item->setToolTip(4, tip);
    item->setData(0, ChannelRole, QVariant::fromValue<qulonglong>(e.channelId));
    item->setData(0, MessageRole, QVariant::fromValue<qulonglong>(e.messageId));
    item->setData(0, DeletedRole, e.deleted);
    item->setData(0, SearchRole, QStringList { where, e.author, e.content, e.before }.join(QLatin1Char('\n')));
    if (atTop)
        list->insertTopLevelItem(0, item);
    else
        list->addTopLevelItem(item);
}

void MessageLogDialog::filter()
{
    const QString q = search->text().trimmed();
    int shown = 0;
    for (int i = 0; i < list->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = list->topLevelItem(i);
        const bool match = q.isEmpty() || item->data(0, SearchRole).toString().contains(q, Qt::CaseInsensitive);
        item->setHidden(!match);
        shown += match;
    }
    count->setText(q.isEmpty() ? (shown == 1 ? tr("1 entry") : tr("%1 entries").arg(shown)) : tr("%n of %1", nullptr, shown).arg(list->topLevelItemCount()));
}

} // namespace tc
