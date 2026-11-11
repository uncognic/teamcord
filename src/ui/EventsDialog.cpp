#include "ui/EventsDialog.h"

#include "model/Store.h"
#include "net/Client.h"
#include "ui/Theme.h"

#include <QCoreApplication>
#include <QDialog>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSplitter>
#include <QTextBrowser>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace tc::eventsdialog {

namespace {

QString tr(const char *s)
{
    return QCoreApplication::translate("EventsDialog", s);
}

QString when(const ScheduledEvent &e)
{
    if (e.status == 2)
        return tr("happening now");
    const QDateTime local = e.start.toLocalTime();
    const QDate today = QDate::currentDate();
    const QString day = local.date() == today ? tr("today")
                        : local.date() == today.addDays(1) ? tr("tomorrow")
                                                           : local.toString(QStringLiteral("ddd d MMM"));
    return QStringLiteral("%1, %2").arg(day, local.toString(QStringLiteral("HH:mm")));
}

QString where(const Store *store, const ScheduledEvent &e)
{
    if (const Channel *c = store->channel(e.channelId))
        return (c->kind == ChannelKind::Stage ? tr("stage ") : tr("voice ")) + c->name;
    return e.location.isEmpty() ? tr("somewhere else") : e.location;
}

} // namespace

void show(const Store *store, Client *client, Snowflake guildId, QWidget *parent)
{
    auto *d = new QDialog(parent);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(tr("%1 - Events").arg(store->guilds.value(guildId).name));
    d->resize(640, 400);
    auto *layout = new QVBoxLayout(d);
    auto *split = new QSplitter(Qt::Horizontal, d);
    auto *list = new QTreeWidget(split);
    list->setHeaderLabels({ tr("Event"), tr("When"), tr("Interested") });
    list->setRootIsDecorated(false);
    list->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    auto *right = new QWidget(split);
    auto *rl = new QVBoxLayout(right);
    rl->setContentsMargins(0, 0, 0, 0);
    auto *detail = new QTextBrowser(right);
    detail->setOpenExternalLinks(true);
    rl->addWidget(detail, 1);
    auto *interested = new QPushButton(right);
    interested->setCheckable(true);
    interested->setEnabled(false);
    rl->addWidget(interested);
    split->setSizes({ 340, 300 });
    layout->addWidget(split);
    auto *empty = new QLabel(tr("Nothing planned."), d);
    empty->setAlignment(Qt::AlignCenter);
    layout->addWidget(empty);

    const auto fill = [store, guildId, list, empty] {
        const Snowflake was = list->currentItem() ? list->currentItem()->data(0, Qt::UserRole).value<Snowflake>() : 0;
        list->clear();
        const QList<ScheduledEvent> events = store->events.value(guildId);
        for (const ScheduledEvent &e : events) {
            auto *item = new QTreeWidgetItem(list, { e.name, when(e), e.userCount ? QString::number(e.userCount) : QString() });
            item->setData(0, Qt::UserRole, QVariant::fromValue(e.id));
            if (e.status == 2)
                item->setForeground(1, theme::colors().online);
            if (e.interested)
                item->setText(0, QStringLiteral("✓ ") + e.name);
            if (e.id == was)
                list->setCurrentItem(item);
        }
        empty->setVisible(events.isEmpty());
        list->parentWidget()->setVisible(!events.isEmpty());
        if (!list->currentItem() && list->topLevelItemCount())
            list->setCurrentItem(list->topLevelItem(0));
    };
    const auto showOne = [store, guildId, list, detail, interested] {
        const QTreeWidgetItem *item = list->currentItem();
        const Snowflake id = item ? item->data(0, Qt::UserRole).value<Snowflake>() : 0;
        for (const ScheduledEvent &e : store->events.value(guildId)) {
            if (e.id != id)
                continue;
            QString html = QStringLiteral("<h3>%1</h3><p>%2<br>%3").arg(e.name.toHtmlEscaped(), when(e).toHtmlEscaped(), where(store, e).toHtmlEscaped());
            if (e.end.isValid())
                html += tr("<br>until %1").arg(e.end.toLocalTime().toString(QStringLiteral("ddd d MMM, HH:mm")));
            html += QStringLiteral("</p>");
            if (!e.description.isEmpty())
                html += QStringLiteral("<p>%1</p>").arg(e.description.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
            if (e.creatorId)
                html += tr("<p style=\"color:%1\">Made by %2</p>").arg(theme::colors().textMuted.name(), store->nameIn(guildId, e.creatorId).toHtmlEscaped());
            detail->setHtml(html);
            interested->setEnabled(true);
            interested->setChecked(e.interested);
            interested->setText(e.interested ? tr("Interested (click to take it back)") : tr("I'm interested"));
            return;
        }
        detail->clear();
        interested->setEnabled(false);
    };
    QObject::connect(list, &QTreeWidget::currentItemChanged, d, showOne);
    QObject::connect(interested, &QPushButton::clicked, d, [client, guildId, list](bool on) {
        if (const QTreeWidgetItem *item = list->currentItem())
            client->setInterested(guildId, item->data(0, Qt::UserRole).value<Snowflake>(), on);
    });
    QObject::connect(client, &Client::eventsChanged, d, [guildId, fill, showOne](Snowflake g) {
        if (g == guildId) {
            fill();
            showOne();
        }
    });
    fill();
    showOne();
    client->fetchEvents(guildId);
    d->show();
}

} // namespace tc::eventsdialog
