#include "ui/ThreadBrowser.h"

#include "net/Client.h"
#include "net/Json.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QButtonGroup>
#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QComboBox>
#include <QVBoxLayout>

namespace tc {

namespace {

enum Roles { IdRole = Qt::UserRole + 1, MoreRole };

// "5m", "3h", "2d", or a date
QString ago(const QDateTime &t)
{
    const qint64 s = t.secsTo(QDateTime::currentDateTimeUtc());
    if (s < 3600)
        return QStringLiteral("%1m").arg(qMax<qint64>(1, s / 60));
    if (s < 86400)
        return QStringLiteral("%1h").arg(s / 3600);
    if (s < 30 * 86400)
        return QStringLiteral("%1d").arg(s / 86400);
    return t.toLocalTime().date().toString(QStringLiteral("d MMM yyyy"));
}

class ThreadDelegate : public QStyledItemDelegate
{
public:
    ThreadDelegate(const Store *store, QObject *parent) : QStyledItemDelegate(parent), store(store) {}

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return QSize(100, QFontMetrics(theme::uiFont()).height() + 6);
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

        if (index.data(MoreRole).toBool()) {
            p->setFont(theme::smallFont());
            p->setPen(c.link);
            p->drawText(r, Qt::AlignCenter, index.data().toString());
            return;
        }
        const Channel *t = store->channel(index.data(IdRole).toULongLong());
        if (!t)
            return;
        const int cy = r.center().y();
        p->drawPixmap(r.left() + 5, cy - 6, icons::pixmap(QStringLiteral("thread"), 12, selected ? c.highlightText : c.textDim));

        // when it was last active on the right, the name gets the rest
        const QDateTime last = json::snowflakeTime(qMax(t->lastMessageId, t->id));
        const QString when = ago(last);
        const QFontMetrics sfm(theme::smallFont());
        const int whenW = sfm.horizontalAdvance(when);
        p->setFont(theme::smallFont());
        p->setPen(selected ? c.highlightText : c.textMuted);
        p->drawText(QRect(r.right() - 5 - whenW, r.top(), whenW, r.height()), Qt::AlignRight | Qt::AlignVCenter, when);

        QFont f = theme::uiFont();
        const bool unread = t->hasUnread() && t->joined;
        f.setBold(unread);
        p->setFont(f);
        p->setPen(selected ? c.highlightText : unread ? c.textBright : c.text);
        const int x = r.left() + 22;
        const int w = r.right() - 10 - whenW - x;
        QString name = t->name;
        if (t->locked)
            name += QStringLiteral(" (locked)");
        // a post's tags as small boxes after its name, the name gives way first
        QStringList tagNames;
        if (const Channel *forum = store->channel(t->parentId))
            for (Snowflake id : t->appliedTags)
                for (const ForumTag &tag : forum->tags)
                    if (tag.id == id)
                        tagNames << (tag.emoji.isEmpty() ? tag.name : tag.emoji + QLatin1Char(' ') + tag.name);
        int tagsW = 0;
        for (const QString &tn : std::as_const(tagNames))
            tagsW += sfm.horizontalAdvance(tn) + 10;
        tagsW = qMin(tagsW, w / 2);
        const QString shown = QFontMetrics(f).elidedText(name, Qt::ElideRight, w - tagsW);
        p->drawText(QRect(x, r.top(), w - tagsW, r.height()), Qt::AlignLeft | Qt::AlignVCenter, shown);
        int tx = x + QFontMetrics(f).horizontalAdvance(shown) + 6;
        p->setFont(theme::smallFont());
        for (const QString &tn : std::as_const(tagNames)) {
            const int tw = sfm.horizontalAdvance(tn) + 8;
            if (tx + tw > x + w)
                break;
            const QRect box(tx, cy - sfm.height() / 2 - 1, tw, sfm.height() + 2);
            p->setPen(Qt::NoPen);
            p->setBrush(selected ? c.highlight.darker(130) : c.embedBg);
            p->drawRoundedRect(box, 3, 3);
            p->setPen(selected ? c.highlightText : c.textDim);
            p->drawText(box, Qt::AlignCenter, tn);
            tx += tw + 2;
        }
    }

private:
    const Store *store;
};

} // namespace

ThreadBrowser::ThreadBrowser(const Store *store, Client *client, Snowflake channelId, QWidget *parent)
    : QFrame(parent, Qt::Popup), store(store), client(client), channelId(channelId)
{
    setAttribute(Qt::WA_DeleteOnClose);
    const auto &c = theme::colors();
    setObjectName(QStringLiteral("threadBrowser"));
    setStyleSheet(QStringLiteral("#threadBrowser { background: %1; border: 1px solid %2; }"
                                 "#threadBrowser QToolButton { border: none; padding: 2px 8px; color: %3; }"
                                 "#threadBrowser QToolButton:checked { color: %4; border-bottom: 2px solid %5; }"
                                 "#threadBrowser QToolButton:hover { background: %6; }")
                      .arg(c.window.name(), c.border.name(), c.textDim.name(), c.textBright.name(), c.link.name(),
                           c.chatHover.name()));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(3, 3, 3, 3);
    root->setSpacing(3);

    auto *top = new QHBoxLayout;
    top->setSpacing(0);
    const Channel *ch = store->channel(channelId);
    const bool forum = ch && ch->kind == ChannelKind::Forum;
    auto *title = new QLabel((forum ? tr("Posts in #%1") : tr("Threads in #%1")).arg(ch ? ch->name : QString()), this);
    QFont bold = theme::uiFont();
    bold.setBold(true);
    title->setFont(bold);
    top->addWidget(title, 1);
    activeBtn = new QToolButton(this);
    activeBtn->setText(tr("Active"));
    archivedBtn = new QToolButton(this);
    archivedBtn->setText(tr("Archived"));
    auto *tabs = new QButtonGroup(this);
    for (QToolButton *b : { activeBtn, archivedBtn }) {
        b->setCheckable(true);
        tabs->addButton(b);
        top->addWidget(b);
    }
    activeBtn->setChecked(true);
    if (forum && !ch->tags.isEmpty()) {
        // only the posts with one tag
        auto *tagBox = new QComboBox(this);
        tagBox->addItem(tr("All tags"), 0);
        for (const ForumTag &t : ch->tags)
            tagBox->addItem(t.emoji.isEmpty() ? t.name : t.emoji + QLatin1Char(' ') + t.name, QVariant::fromValue<qulonglong>(t.id));
        tagBox->setFont(theme::smallFont());
        top->insertWidget(1, tagBox);
        connect(tagBox, &QComboBox::currentIndexChanged, this, [this, tagBox] {
            tagFilter = tagBox->currentData().toULongLong();
            load(false);
        });
    }
    auto *create = new QToolButton(this);
    create->setText(forum ? tr("New Post...") : tr("New Thread..."));
    create->setIcon(icons::get(QStringLiteral("plus")));
    create->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    top->addSpacing(8);
    top->addWidget(create);
    connect(create, &QToolButton::clicked, this, [this] {
        const Snowflake id = this->channelId;
        close();
        emit newThreadWanted(id);
    });
    root->addLayout(top);

    list = new QListWidget(this);
    list->setItemDelegate(new ThreadDelegate(store, list));
    list->setUniformItemSizes(true);
    list->setMouseTracking(true);
    list->viewport()->setAttribute(Qt::WA_Hover);
    list->setFrameShape(QFrame::NoFrame);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setStyleSheet(QStringLiteral("QListWidget { background: %1; }").arg(c.chatBg.name()));
    list->setMinimumWidth(320);
    list->setFixedHeight(280);
    root->addWidget(list);

    status = new QLabel(this);
    status->setFont(theme::smallFont());
    status->setStyleSheet(QStringLiteral("color: %1;").arg(c.textDim.name()));
    status->setWordWrap(true);
    root->addWidget(status);

    connect(activeBtn, &QToolButton::clicked, this, [this] {
        archived = false;
        load(false);
    });
    connect(archivedBtn, &QToolButton::clicked, this, [this] {
        archived = true;
        load(false);
    });
    connect(list, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) { choose(item, false); });
    connect(list, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) { choose(item, false); });
    // middle click opens in a new tab, like in the channel tree
    list->viewport()->installEventFilter(this);

    load(false);
}

bool ThreadBrowser::eventFilter(QObject *watched, QEvent *e)
{
    if (watched == list->viewport() && e->type() == QEvent::MouseButtonRelease) {
        auto *me = static_cast<QMouseEvent *>(e);
        if (me->button() == Qt::MiddleButton) {
            if (QListWidgetItem *item = list->itemAt(me->position().toPoint()))
                choose(item, true);
            return true;
        }
    }
    return QFrame::eventFilter(watched, e);
}

void ThreadBrowser::choose(QListWidgetItem *item, bool newTab)
{
    if (item->data(MoreRole).toBool()) {
        load(true);
        return;
    }
    if (std::exchange(chosen, true))
        return;
    emit threadChosen(item->data(IdRole).toULongLong(), newTab);
    close();
}

void ThreadBrowser::load(bool more)
{
    const quint64 mine = ++generation;
    if (!more) {
        offset = 0;
        list->clear();
    } else if (list->count() && list->item(list->count() - 1)->data(MoreRole).toBool()) {
        delete list->takeItem(list->count() - 1);
    }
    status->setText(tr("Loading..."));
    QPointer<ThreadBrowser> self(this);
    client->searchThreads(channelId, archived, offset, tagFilter, [self, mine](const ThreadPage &page) {
        if (!self || self->generation != mine)
            return;
        if (!page.error.isEmpty()) {
            self->status->setText(page.error);
            return;
        }
        for (Snowflake id : page.threads) {
            auto *item = new QListWidgetItem(self->list);
            item->setData(IdRole, QVariant::fromValue<qulonglong>(id));
            if (const Channel *t = self->store->channel(id))
                item->setToolTip(t->name);
        }
        self->offset += int(page.threads.size());
        if (page.hasMore) {
            auto *more = new QListWidgetItem(tr("Load more"), self->list);
            more->setData(MoreRole, true);
        }
        const Channel *ch = self->store->channel(self->channelId);
        const bool forum = ch && ch->kind == ChannelKind::Forum;
        self->status->setText(self->list->count() ? QString()
                              : self->archived ? (forum ? tr("No archived posts.") : tr("No archived threads."))
                                               : (forum ? tr("No posts.") : tr("No active threads.")));
        self->status->setVisible(!self->status->text().isEmpty());
    });
}

void ThreadBrowser::popupBeside(const QRect &globalRect)
{
    adjustSize();
    popup(QPoint(globalRect.right() + 1 + width(), globalRect.top()));
}

void ThreadBrowser::popup(const QPoint &globalPos)
{
    adjustSize();
    QPoint pos(globalPos.x() - width(), globalPos.y());
    if (const QScreen *screen = QGuiApplication::screenAt(globalPos)) {
        const QRect area = screen->availableGeometry();
        pos.setX(qBound(area.left(), pos.x(), area.right() - width()));
        pos.setY(qBound(area.top(), pos.y(), area.bottom() - height()));
    }
    move(pos);
    show();
    list->setFocus();
}

} // namespace tc
