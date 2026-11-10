#include "ui/MessageListPopup.h"

#include "model/Prefs.h"
#include "ui/Avatars.h"
#include "ui/Markdown.h"
#include "ui/Theme.h"

#include <QGuiApplication>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QScreen>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

namespace tc {

namespace {

enum Roles { IndexRole = Qt::UserRole + 1, MoreRole };
constexpr int Rows = 2; // lines of text shown per message

class MessageRowDelegate : public QStyledItemDelegate
{
public:
    MessageRowDelegate(const Store *store, const QList<Message> *messages, bool showWhere, QObject *parent)
        : QStyledItemDelegate(parent), store(store), messages(messages), showWhere(showWhere)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        const QFontMetrics fm(theme::chatFont());
        return QSize(100, fm.height() + Rows * fm.lineSpacing() + 10);
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const auto &c = theme::colors();
        const QRect r = option.rect.adjusted(0, 0, 0, -1);
        const bool selected = option.state & QStyle::State_Selected;
        p->fillRect(r, selected ? c.highlight.darker(260) : option.state & QStyle::State_MouseOver ? c.chatHover : c.chatBg);
        p->setPen(c.border);
        p->drawLine(r.bottomLeft() + QPoint(0, 1), r.bottomRight() + QPoint(0, 1));

        if (index.data(MoreRole).toBool()) {
            p->setFont(theme::smallFont());
            p->setPen(c.link);
            p->drawText(r, Qt::AlignCenter, index.data().toString());
            return;
        }
        const int i = index.data(IndexRole).toInt();
        if (i < 0 || i >= messages->size())
            return;
        const Message &m = messages->at(i);
        const Channel *ch = store->channel(m.channelId);
        const Snowflake guildId = ch ? ch->guildId : 0;
        const QFont font = theme::chatFont();
        QFont bold = font;
        bold.setBold(true);
        const QFontMetrics fm(font);
        const QFontMetrics sfm(theme::smallFont());

        const int x = r.left() + 6 + 24 + 6;
        const int w = r.right() - 6 - x;
        p->drawPixmap(QRect(r.left() + 6, r.top() + 5, 24, 24), avatars::user(*store, m.authorId, 24, p->device()->devicePixelRatio()));

        // name, then when and where on the right
        QString meta = m.timestamp.toLocalTime().toString(pref(Prefs::Clock24h) ? QStringLiteral("d MMM yyyy HH:mm")
                                                                                : QStringLiteral("d MMM yyyy h:mm AP"));
        if (showWhere && ch)
            meta = store->channelTitle(ch->id) + (guildId ? QStringLiteral(" - ") + store->guilds.value(guildId).name : QString())
                   + QStringLiteral("  ") + meta;
        // where and when can take most of the line, names are short
        const int metaW = qMin(sfm.horizontalAdvance(meta), w * 2 / 3);
        p->setFont(theme::smallFont());
        p->setPen(c.textMuted);
        const QRect head(x, r.top() + 4, w, fm.height());
        p->drawText(head, Qt::AlignRight | Qt::AlignVCenter, sfm.elidedText(meta, Qt::ElideMiddle, metaW));
        const QColor nc = pref(Prefs::RoleColors) ? store->colorIn(guildId, m.authorId) : QColor();
        p->setFont(bold);
        p->setPen(nc.isValid() ? nc : c.textBright);
        p->drawText(QRect(x, head.top(), w - metaW - 8, head.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(bold).elidedText(store->nameIn(guildId, m.authorId), Qt::ElideRight, w - metaW - 8));

        // the text, a couple of lines of it
        QString text = markdown::plainText(m.content, [this, guildId](Snowflake id) { return store->nameIn(guildId, id); });
        if (text.isEmpty() && !m.stickers.isEmpty())
            text = QStringLiteral("[sticker: %1]").arg(m.stickers.first().name);
        for (const Attachment &a : m.attachments)
            text += (text.isEmpty() ? QString() : QStringLiteral(" ")) + QStringLiteral("[%1]").arg(a.filename);
        if (text.isEmpty() && !m.embeds.isEmpty())
            text = m.embeds.first().title.isEmpty() ? m.embeds.first().description : m.embeds.first().title;
        p->setFont(font);
        p->setPen(c.text);
        const QRect body(x, head.bottom() + 2, w, Rows * fm.lineSpacing());
        // elide the last line ourselves, drawText would cut it mid glyph
        QStringList lines;
        QString rest = text;
        for (int line = 0; line < Rows && !rest.isEmpty(); ++line) {
            if (line == Rows - 1) {
                lines << fm.elidedText(rest, Qt::ElideRight, w);
                break;
            }
            int fit = int(rest.size());
            while (fit > 0 && fm.horizontalAdvance(rest.left(fit)) > w)
                fit = int(rest.lastIndexOf(QLatin1Char(' '), fit - 1));
            if (fit <= 0)
                fit = qMax(1, int(rest.size() * w / qMax(1, fm.horizontalAdvance(rest))));
            lines << rest.left(fit);
            rest = rest.mid(fit).trimmed();
        }
        p->drawText(body, Qt::AlignLeft | Qt::AlignTop, lines.join(QLatin1Char('\n')));
    }

private:
    const Store *store;
    const QList<Message> *messages;
    bool showWhere;
};

} // namespace

MessageListPopup::MessageListPopup(const Store *store, const QString &title, bool showWhere, QWidget *parent)
    : QFrame(parent, Qt::Popup), store(store)
{
    setAttribute(Qt::WA_DeleteOnClose);
    const auto &c = theme::colors();
    setObjectName(QStringLiteral("messageList"));
    setStyleSheet(QStringLiteral("#messageList { background: %1; border: 1px solid %2; }").arg(c.window.name(), c.border.name()));
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(3, 3, 3, 3);
    root->setSpacing(3);
    heading = new QLabel(title, this);
    QFont bold = theme::uiFont();
    bold.setBold(true);
    heading->setFont(bold);
    root->addWidget(heading);
    list = new QListWidget(this);
    list->setItemDelegate(new MessageRowDelegate(store, &messages, showWhere, list));
    list->setUniformItemSizes(true);
    list->setMouseTracking(true);
    list->viewport()->setAttribute(Qt::WA_Hover);
    list->setFrameShape(QFrame::NoFrame);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setStyleSheet(QStringLiteral("QListWidget { background: %1; }").arg(c.chatBg.name()));
    list->setFixedSize(440, 360);
    root->addWidget(list);
    status = new QLabel(tr("Loading..."), this);
    status->setFont(theme::smallFont());
    status->setStyleSheet(QStringLiteral("color: %1;").arg(c.textDim.name()));
    status->setWordWrap(true);
    root->addWidget(status);
    auto open = [this](QListWidgetItem *item) {
        if (item->data(MoreRole).toBool()) {
            delete list->takeItem(list->row(item));
            emit moreWanted();
            return;
        }
        const int i = item->data(IndexRole).toInt();
        if (i < 0 || i >= this->messages.size())
            return;
        const Message m = this->messages.at(i);
        close();
        emit messageChosen(m.channelId, m.id);
    };
    connect(list, &QListWidget::itemClicked, this, open);
}

void MessageListPopup::setMessages(const QList<Message> &found, const QString &emptyText)
{
    messages = found;
    list->clear();
    for (int i = 0; i < messages.size(); ++i) {
        auto *item = new QListWidgetItem(list);
        item->setData(IndexRole, i);
    }
    status->setText(messages.isEmpty() ? emptyText : QString());
    status->setVisible(messages.isEmpty());
}

void MessageListPopup::appendMessages(const QList<Message> &more)
{
    for (const Message &m : more) {
        auto *item = new QListWidgetItem(list);
        item->setData(IndexRole, int(messages.size()));
        messages << m;
    }
}

void MessageListPopup::setHasMore(bool more)
{
    if (more) {
        auto *item = new QListWidgetItem(tr("Load more"), list);
        item->setData(MoreRole, true);
    }
}

void MessageListPopup::setTitle(const QString &title)
{
    heading->setText(title);
}

void MessageListPopup::setError(const QString &error)
{
    status->setText(error);
    status->show();
}

void MessageListPopup::popup(const QPoint &globalPos)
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
