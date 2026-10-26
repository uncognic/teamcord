#include "ui/EmojiPicker.h"

#include "net/ImageCache.h"
#include "ui/Avatars.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QFile>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QScreen>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

namespace tc {

namespace {

constexpr int Cell = 28;
constexpr int Columns = 10;
constexpr int Glyph = 20;

enum Roles { NameRole = Qt::UserRole + 1, IdRole, AnimatedRole, GroupRole };

struct UnicodeEmoji {
    QString text;
    QString name;
};
struct EmojiGroup {
    QString name;
    QList<UnicodeEmoji> emoji;
};

// resources/emoji.txt, built from unicode's emoji-test.txt. read once
const QList<EmojiGroup> &unicodeGroups()
{
    static const QList<EmojiGroup> groups = [] {
        QList<EmojiGroup> out;
        QFile f(QStringLiteral(":/ui/emoji.txt"));
        if (!f.open(QIODevice::ReadOnly))
            return out;
        const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
        for (const QString &line : lines) {
            if (line.startsWith(QLatin1Char('#')) || line.isEmpty())
                continue;
            if (line.startsWith(QLatin1String("@ "))) {
                out << EmojiGroup { line.mid(2), {} };
                continue;
            }
            const qsizetype tab = line.indexOf(QLatin1Char('\t'));
            if (tab > 0 && !out.isEmpty())
                out.last().emoji << UnicodeEmoji { line.left(tab), line.mid(tab + 1) };
        }
        return out;
    }();
    return groups;
}

} // namespace

const QList<std::pair<QString, QString>> &emojiNames()
{
    static const QList<std::pair<QString, QString>> all = [] {
        QList<std::pair<QString, QString>> out;
        for (const EmojiGroup &g : unicodeGroups())
            for (const UnicodeEmoji &e : g.emoji)
                out.append({ e.text, e.name });
        return out;
    }();
    return all;
}

namespace {

QFont emojiFont(int px)
{
    QFont f;
    f.setFamilies({ QStringLiteral("Segoe UI Emoji"), QStringLiteral("Apple Color Emoji"), QStringLiteral("Noto Color Emoji") });
    f.setPixelSize(px);
    return f;
}

class EmojiDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return QSize(Cell, Cell); }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const auto &c = theme::colors();
        const QRect r = option.rect;
        if (option.state & (QStyle::State_MouseOver | QStyle::State_Selected))
            p->fillRect(r, option.state & QStyle::State_Selected ? c.highlight : c.chatHover);
        const QRect glyph(r.center().x() - Glyph / 2 + 1, r.center().y() - Glyph / 2 + 1, Glyph, Glyph);
        if (const Snowflake id = index.data(IdRole).toULongLong()) {
            const QPixmap pm = avatars::emoji(id, Glyph, p->device()->devicePixelRatio());
            if (!pm.isNull())
                p->drawPixmap(glyph, pm);
            return;
        }
        p->setFont(emojiFont(Glyph - 3));
        p->setPen(c.text);
        p->drawText(r, Qt::AlignCenter, index.data().toString());
    }
};

} // namespace

EmojiPicker::EmojiPicker(const Store *store, Snowflake guildId, QWidget *parent)
    : QFrame(parent, Qt::Popup)
{
    setAttribute(Qt::WA_DeleteOnClose);
    const auto &c = theme::colors();
    setObjectName(QStringLiteral("emojiPicker"));
    setStyleSheet(QStringLiteral("#emojiPicker { background: %1; border: 1px solid %2; }"
                                 "#emojiPicker QToolButton { border: none; padding: 1px; }"
                                 "#emojiPicker QToolButton:hover { background: %3; }")
                      .arg(c.window.name(), c.border.name(), c.chatHover.name()));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(3, 3, 3, 3);
    root->setSpacing(3);

    search = new QLineEdit(this);
    search->setPlaceholderText(tr("Search emoji"));
    search->setClearButtonEnabled(true);
    root->addWidget(search);

    auto *groupsRow = new QHBoxLayout;
    groupsRow->setSpacing(0);
    root->addLayout(groupsRow);

    grid = new QListWidget(this);
    grid->setViewMode(QListView::IconMode);
    grid->setFlow(QListView::LeftToRight);
    grid->setWrapping(true);
    grid->setResizeMode(QListView::Adjust);
    grid->setMovement(QListView::Static);
    grid->setUniformItemSizes(true);
    grid->setGridSize(QSize(Cell, Cell));
    grid->setSpacing(0);
    grid->setMouseTracking(true);
    grid->setFrameShape(QFrame::NoFrame);
    grid->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    grid->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    grid->setItemDelegate(new EmojiDelegate(grid));
    grid->viewport()->setAttribute(Qt::WA_Hover);
    grid->setStyleSheet(QStringLiteral("QListWidget { background: %1; }").arg(c.chatBg.name()));
    const int scrollW = grid->verticalScrollBar()->sizeHint().width();
    grid->setFixedSize(Columns * Cell + scrollW + 2, 8 * Cell);
    root->addWidget(grid);
    if (ImageCache *images = avatars::imageCache())
        connect(images, &ImageCache::loaded, grid->viewport(), qOverload<>(&QWidget::update));

    nameLabel = new QLabel(this);
    nameLabel->setFont(theme::smallFont());
    nameLabel->setStyleSheet(QStringLiteral("color: %1;").arg(c.textDim.name()));
    root->addWidget(nameLabel);

    // a button per group that jumps to it, showing the group's first emoji
    auto addGroupButton = [&](const QString &title, int firstRow, const QIcon &icon, const QString &text) {
        auto *b = new QToolButton(this);
        b->setToolTip(title);
        b->setFixedSize(24, 22);
        if (!icon.isNull()) {
            b->setIcon(icon);
            b->setIconSize(QSize(16, 16));
        } else {
            b->setFont(emojiFont(14));
            b->setText(text);
        }
        connect(b, &QToolButton::clicked, this, [this, firstRow] {
            grid->scrollToItem(grid->item(firstRow), QAbstractItemView::PositionAtTop);
        });
        groupsRow->addWidget(b);
        groupButtons << b;
    };

    // the server's own. without nitro: this server only and nothing animated
    const bool nitro = store->selfPremium;
    int group = 0;
    auto g = store->guilds.constFind(guildId);
    if (g != store->guilds.constEnd()) {
        const int first = grid->count();
        for (const GuildEmoji &e : g->emojis) {
            if (!e.available || (e.animated && !nitro))
                continue;
            auto *item = new QListWidgetItem(grid);
            item->setData(NameRole, e.name);
            item->setData(IdRole, QVariant::fromValue<qulonglong>(e.id));
            item->setData(AnimatedRole, e.animated);
            item->setData(GroupRole, group);
            item->setToolTip(QLatin1Char(':') + e.name + QLatin1Char(':'));
        }
        if (grid->count() > first) {
            addGroupButton(g->name, first, QIcon(avatars::guild(*store, guildId, 16, devicePixelRatioF())), {});
            ++group;
        }
    }
    for (const EmojiGroup &eg : unicodeGroups()) {
        if (eg.emoji.isEmpty())
            continue;
        addGroupButton(eg.name, grid->count(), {}, eg.emoji.first().text);
        for (const UnicodeEmoji &e : eg.emoji) {
            auto *item = new QListWidgetItem(e.text, grid);
            item->setData(NameRole, e.name);
            item->setData(GroupRole, group);
            item->setToolTip(e.name);
        }
        ++group;
    }
    groupsRow->addStretch(1);

    connect(search, &QLineEdit::textChanged, this, &EmojiPicker::filter);
    connect(search, &QLineEdit::returnPressed, this, [this] {
        for (int i = 0; i < grid->count(); ++i)
            if (!grid->item(i)->isHidden()) {
                choose(i);
                return;
            }
    });
    connect(grid, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) { choose(grid->row(item)); });
    connect(grid, &QListWidget::itemEntered, this, [this](QListWidgetItem *item) {
        const bool custom = item->data(IdRole).toULongLong();
        nameLabel->setText(custom ? QLatin1Char(':') + item->data(NameRole).toString() + QLatin1Char(':')
                                  : item->data(NameRole).toString());
    });
    // arrows in the search box move through the grid
    search->installEventFilter(this);
    search->setFocus();
}

bool EmojiPicker::eventFilter(QObject *watched, QEvent *e)
{
    if (watched == search && e->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(e)->key();
        if (key == Qt::Key_Down || key == Qt::Key_Up || key == Qt::Key_PageDown || key == Qt::Key_PageUp) {
            QApplication::sendEvent(grid, e);
            return true;
        }
    }
    return QFrame::eventFilter(watched, e);
}

void EmojiPicker::filter(const QString &text)
{
    const QString needle = text.trimmed();
    for (int i = 0; i < grid->count(); ++i) {
        QListWidgetItem *item = grid->item(i);
        item->setHidden(!needle.isEmpty() && !item->data(NameRole).toString().contains(needle, Qt::CaseInsensitive));
    }
    // jumping to a group means nothing while filtered
    for (QToolButton *b : std::as_const(groupButtons))
        b->setEnabled(needle.isEmpty());
    grid->scrollToTop();
}

void EmojiPicker::choose(int row)
{
    QListWidgetItem *item = grid->item(row);
    if (!item)
        return;
    Reaction r;
    r.emojiId = item->data(IdRole).toULongLong();
    const QString name = item->data(NameRole).toString();
    QString markup;
    if (r.emojiId) {
        r.name = name;
        r.emoji = QLatin1Char(':') + name + QLatin1Char(':');
        markup = QStringLiteral("<%1:%2:%3>").arg(item->data(AnimatedRole).toBool() ? QStringLiteral("a") : QString(), name)
                     .arg(r.emojiId);
    } else {
        r.name = item->text();
        r.emoji = item->text();
        markup = item->text();
    }
    emit picked(r, markup);
    close();
}

void EmojiPicker::popup(const QPoint &globalPos)
{
    adjustSize();
    QPoint pos(globalPos.x(), globalPos.y() - height());
    if (const QScreen *screen = QGuiApplication::screenAt(globalPos)) {
        const QRect area = screen->availableGeometry();
        pos.setX(qBound(area.left(), pos.x(), area.right() - width()));
        pos.setY(qBound(area.top(), pos.y(), area.bottom() - height()));
    }
    move(pos);
    show();
    search->setFocus();
}

} // namespace tc
