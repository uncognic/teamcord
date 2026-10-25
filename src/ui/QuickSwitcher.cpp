#include "ui/QuickSwitcher.h"

#include "ui/Avatars.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>

namespace tc {

namespace {

enum Roles { IdRole = Qt::UserRole + 1, WhereRole, UnreadRole };
constexpr int MaxResults = 50;

// how well name fits what was typed: the start beats the start of a word beats anywhere, -1 not at all
int matchScore(const QString &name, const QString &query)
{
    if (query.isEmpty())
        return 0;
    const qsizetype at = name.indexOf(query, 0, Qt::CaseInsensitive);
    if (at < 0)
        return -1;
    if (at == 0)
        return 300;
    const QChar before = name.at(at - 1);
    if (before == QLatin1Char('-') || before == QLatin1Char('_') || before == QLatin1Char(' ') || before == QLatin1Char('#'))
        return 200;
    return 100;
}

class ResultDelegate : public QStyledItemDelegate
{
public:
    ResultDelegate(const Store *store, QObject *parent) : QStyledItemDelegate(parent), store(store) {}

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return QSize(100, QFontMetrics(theme::uiFont()).height() + 8);
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const auto &c = theme::colors();
        const QRect r = option.rect;
        const bool selected = option.state & QStyle::State_Selected;
        if (selected)
            p->fillRect(r, c.highlight);
        else if (option.state & QStyle::State_MouseOver)
            p->fillRect(r, c.chatHover);
        const Snowflake id = index.data(IdRole).toULongLong();
        const Channel *ch = store->channel(id);
        if (!ch)
            return;
        const int cy = r.center().y();
        const qreal dpr = p->device()->devicePixelRatio();
        if (ch->isDm()) {
            p->drawPixmap(QRect(r.left() + 6, cy - 7, 14, 14), avatars::dm(*store, id, 14, dpr));
        } else {
            const QString icon = ch->kind == ChannelKind::Thread ? QStringLiteral("thread")
                                 : ch->kind == ChannelKind::Forum ? QStringLiteral("forum")
                                 : ch->kind == ChannelKind::Announcement ? QStringLiteral("announce")
                                                                          : QStringLiteral("hash");
            p->drawPixmap(r.left() + 7, cy - 6, icons::pixmap(icon, 12, selected ? c.highlightText : c.textDim));
        }

        const QString where = index.data(WhereRole).toString();
        const QFontMetrics sfm(theme::smallFont());
        const int whereW = qMin(sfm.horizontalAdvance(where), r.width() / 2);
        p->setFont(theme::smallFont());
        p->setPen(selected ? c.highlightText : c.textMuted);
        p->drawText(QRect(r.right() - 8 - whereW, r.top(), whereW, r.height()), Qt::AlignRight | Qt::AlignVCenter,
                    sfm.elidedText(where, Qt::ElideRight, whereW));

        QFont f = theme::uiFont();
        const bool unread = index.data(UnreadRole).toBool();
        f.setBold(unread);
        p->setFont(f);
        p->setPen(selected ? c.highlightText : unread ? c.textBright : c.text);
        const int x = r.left() + 26;
        const int w = r.right() - 16 - whereW - x;
        p->drawText(QRect(x, r.top(), w, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(f).elidedText(index.data().toString(), Qt::ElideRight, w));
    }

private:
    const Store *store;
};

} // namespace

QuickSwitcher::QuickSwitcher(const Store *store, const QList<Snowflake> &recent, QWidget *window)
    : QFrame(window, Qt::Popup), store(store), recent(recent)
{
    setAttribute(Qt::WA_DeleteOnClose);
    const auto &c = theme::colors();
    setObjectName(QStringLiteral("quickSwitcher"));
    setStyleSheet(QStringLiteral("#quickSwitcher { background: %1; border: 1px solid %2; }").arg(c.window.name(), c.border.name()));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    input = new QLineEdit(this);
    input->setPlaceholderText(tr("Where to?  # channels, @ direct messages"));
    root->addWidget(input);
    results = new QListWidget(this);
    results->setItemDelegate(new ResultDelegate(store, results));
    results->setUniformItemSizes(true);
    results->setMouseTracking(true);
    results->viewport()->setAttribute(Qt::WA_Hover);
    results->setFrameShape(QFrame::NoFrame);
    results->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    results->setStyleSheet(QStringLiteral("QListWidget { background: %1; }").arg(c.chatBg.name()));
    results->setFixedSize(460, 300);
    root->addWidget(results);

    connect(input, &QLineEdit::textChanged, this, &QuickSwitcher::search);
    connect(results, &QListWidget::itemClicked, this, [this] { choose(false); });
    input->installEventFilter(this);
    search({});
}

QuickSwitcher *QuickSwitcher::inbox(const Store *store, QWidget *window)
{
    auto *box = new QuickSwitcher(store, {}, window);
    box->unreadOnly = true;
    box->input->setPlaceholderText(tr("Filter unread channels"));
    box->search({});
    const int count = box->results->count();
    auto *bottom = new QHBoxLayout;
    auto *label = new QLabel(count == 1 ? tr("1 unread channel") : count ? tr("%1 unread channels").arg(count) : tr("All caught up."), box);
    label->setFont(theme::smallFont());
    auto *readAll = new QPushButton(tr("Mark All as Read"), box);
    readAll->setEnabled(count > 0);
    bottom->addWidget(label, 1);
    bottom->addWidget(readAll);
    static_cast<QVBoxLayout *>(box->layout())->addLayout(bottom);
    connect(readAll, &QPushButton::clicked, box, [box] {
        QList<Snowflake> ids;
        for (const Channel &ch : box->store->channels)
            if ((ch.hasUnread() && !ch.muted) || ch.mentions)
                ids << ch.id;
        box->close();
        emit box->markAllRead(ids);
    });
    return box;
}

void QuickSwitcher::search(const QString &typed)
{
    QString query = typed.trimmed();
    bool channelsOnly = false, dmsOnly = false;
    if (query.startsWith(QLatin1Char('#'))) {
        channelsOnly = true;
        query = query.mid(1);
    } else if (query.startsWith(QLatin1Char('@'))) {
        dmsOnly = true;
        query = query.mid(1);
    }

    struct Hit {
        Snowflake id;
        QString name;
        QString where;
        bool unread;
        int score;
    };
    QList<Hit> hits;
    for (const Channel &ch : store->channels) {
        const bool dm = ch.isDm();
        const bool thread = ch.kind == ChannelKind::Thread;
        if (ch.hidden || ch.kind == ChannelKind::Voice || ch.kind == ChannelKind::Category || ch.kind == ChannelKind::Stage
            || ch.kind == ChannelKind::Other)
            continue;
        if ((channelsOnly && dm) || (dmsOnly && !dm))
            continue;
        // threads only once we're in them, or there'd be thousands of old ones
        if (thread && (!ch.joined || ch.archived))
            continue;
        const QString name = dm ? store->channelTitle(ch.id) : thread ? ch.name : QLatin1Char('#') + ch.name;
        int score = matchScore(dm ? name : ch.name, query);
        if (score < 0)
            continue;
        // where you've been lately, then what's waiting for you
        const qsizetype seen = recent.indexOf(ch.id);
        if (seen >= 0)
            score += 60 - int(qMin<qsizetype>(seen, 50));
        const bool unread = ch.hasUnread() && !ch.muted;
        if (ch.mentions)
            score += unreadOnly ? 1000 + ch.mentions : 40;
        else if (unread)
            score += 10;
        if (unreadOnly && !unread && !ch.mentions)
            continue;
        if (query.isEmpty() && seen < 0 && !unread && !ch.mentions)
            continue; // an empty box only suggests, it doesn't list every channel
        QString where;
        if (dm)
            where = ch.kind == ChannelKind::Dm ? tr("Direct Message") : tr("Group");
        else if (thread)
            where = store->channelTitle(ch.parentId) + QStringLiteral(" - ") + store->guilds.value(ch.guildId).name;
        else
            where = store->guilds.value(ch.guildId).name;
        hits << Hit { ch.id, name, where, unread, score };
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) {
        return a.score != b.score ? a.score > b.score : a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });

    results->clear();
    for (const Hit &h : hits.mid(0, MaxResults)) {
        auto *item = new QListWidgetItem(h.name, results);
        item->setData(IdRole, QVariant::fromValue<qulonglong>(h.id));
        item->setData(WhereRole, h.where);
        item->setData(UnreadRole, h.unread);
    }
    results->setCurrentRow(0);
}

bool QuickSwitcher::eventFilter(QObject *watched, QEvent *e)
{
    if (watched == input && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        switch (ke->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter:
            choose(ke->modifiers() & Qt::ShiftModifier);
            return true;
        case Qt::Key_Down:
        case Qt::Key_Up:
        case Qt::Key_PageDown:
        case Qt::Key_PageUp:
            // typing stays in the box, moving goes to the list
            QCoreApplication::sendEvent(results, e);
            return true;
        default:
            break;
        }
    }
    return QFrame::eventFilter(watched, e);
}

void QuickSwitcher::choose(bool newTab)
{
    QListWidgetItem *item = results->currentItem();
    if (!item)
        return;
    const Snowflake id = item->data(IdRole).toULongLong();
    close();
    emit chosen(id, newTab);
}

void QuickSwitcher::popup()
{
    adjustSize();
    QWidget *w = parentWidget();
    const QPoint topCenter = w->mapToGlobal(QPoint(w->width() / 2, w->height() / 6));
    move(topCenter.x() - width() / 2, topCenter.y());
    show();
    input->setFocus();
}

} // namespace tc
