#include "ui/CallBar.h"

#include "ui/Avatars.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <QHBoxLayout>
#include <QHelpEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QToolButton>
#include <QToolTip>

namespace tc {

namespace {
constexpr int Size = 28;
constexpr int Gap = 8;
constexpr int Left = 8;
} // namespace

CallBar::CallBar(const Store *s, QWidget *parent)
    : QFrame(parent), store(s)
{
    const auto &c = theme::colors();
    setObjectName(QStringLiteral("callBar"));
    setStyleSheet(QStringLiteral("#callBar { background: %1; border-bottom: 1px solid %2; }").arg(c.embedBg.name(), c.border.name()));
    setFixedHeight(Size + 12);
    setMouseTracking(true);

    auto *hl = new QHBoxLayout(this);
    hl->setContentsMargins(Left, 0, 6, 0);
    hl->setSpacing(4);
    hl->addStretch(1); // the avatars are painted, the stretch keeps their room
    label = new QLabel(this);
    label->setFont(theme::smallFont());
    label->setStyleSheet(QStringLiteral("color: %1;").arg(c.textDim.name()));
    hl->addWidget(label);

    const auto button = [&](const QString &icon, const QColor &color, const QString &text) {
        auto *b = new QToolButton(this);
        b->setIcon(icons::get(icon, color));
        b->setText(text);
        b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        b->setCursor(Qt::PointingHandCursor);
        b->setStyleSheet(QStringLiteral("QToolButton { background: %1; color: %2; border: 1px solid %3; padding: 2px 8px; }"
                                        "QToolButton:hover { background: %4; }")
                             .arg(c.chatBg.name(), c.textBright.name(), c.border.name(), c.chatHover.name()));
        hl->addWidget(b);
        return b;
    };
    joinBtn = button(QStringLiteral("phone"), c.online, tr("Join Call"));
    leaveBtn = button(QStringLiteral("hangup"), c.dnd, tr("Leave"));
    connect(joinBtn, &QToolButton::clicked, this, [this] { emit joinWanted(channel); });
    connect(leaveBtn, &QToolButton::clicked, this, &CallBar::leaveWanted);
    hide();
}

void CallBar::showChannel(Snowflake channelId)
{
    // who's talking stays: it's about our call, which goes on while other channels are looked at
    channel = channelId;
    refresh();
}

void CallBar::setOurCall(Snowflake channelId)
{
    ours = channelId;
    if (!ours)
        speaking.clear();
    refresh();
}

void CallBar::setSpeaking(Snowflake userId, bool on)
{
    if (on == speaking.contains(userId))
        return;
    if (on)
        speaking.insert(userId);
    else
        speaking.remove(userId);
    update();
}

void CallBar::clearSpeaking()
{
    speaking.clear();
    update();
}

void CallBar::refresh()
{
    people.clear();
    const Channel *c = channel ? store->channel(channel) : nullptr;
    const QList<Snowflake> in = c && c->isDm() ? store->callMembers.value(channel) : QList<Snowflake>();
    const QList<Snowflake> ringing = c && c->isDm() ? store->calls.value(channel) : QList<Snowflake>();
    // a call we started shows straight away, before discord says who's in it
    const bool here = ours && ours == channel;
    if (in.isEmpty() && ringing.isEmpty() && !here) {
        hide();
        return;
    }
    int x = Left;
    const auto add = [&](Snowflake id, bool ring) {
        for (const Person &p : std::as_const(people))
            if (p.id == id)
                return;
        people.append({ id, ring, QRect(x, (height() - Size) / 2, Size, Size) });
        x += Size + Gap;
    };
    if (here)
        add(store->selfId, false);
    for (Snowflake id : in)
        add(id, false);
    for (Snowflake id : ringing)
        add(id, true);

    const int inCall = int(std::count_if(people.cbegin(), people.cend(), [](const Person &p) { return !p.ringing; }));
    QStringList ringNames;
    for (Snowflake id : ringing)
        ringNames << (id == store->selfId ? tr("you") : store->nameIn(0, id));
    label->setText(ringing.isEmpty() || inCall == 0
                       ? tr("%n in the call", nullptr, inCall)
                       : tr("%n in the call, ringing %1", nullptr, inCall).arg(QLocale().createSeparatedList(ringNames)));
    joinBtn->setVisible(!here);
    joinBtn->setText(in.isEmpty() ? tr("Call") : tr("Join Call"));
    leaveBtn->setVisible(here);
    setMinimumWidth(0);
    show();
    update();
}

void CallBar::paintEvent(QPaintEvent *e)
{
    QFrame::paintEvent(e);
    QPainter p(this);
    const auto &c = theme::colors();
    const qreal dpr = devicePixelRatioF();
    for (const Person &person : std::as_const(people)) {
        const QRect r = person.rect;
        p.setOpacity(person.ringing ? 0.4 : 1.0);
        p.drawPixmap(r, avatars::user(*store, person.id, Size, dpr));
        p.setOpacity(1.0);
        if (speaking.contains(person.id)) {
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(c.online, 2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(r).adjusted(-1.5, -1.5, 1.5, 1.5));
            p.setRenderHint(QPainter::Antialiasing, false);
        }
        // muted or deafened: a small badge in the corner, red when a moderator did it
        const VoiceState vs = store->voiceStates.value(person.id);
        QString badge;
        bool forced = false;
        if (vs.deaf || vs.selfDeaf) {
            badge = QStringLiteral("headphones-off");
            forced = vs.deaf;
        } else if (vs.mute || vs.selfMute) {
            badge = QStringLiteral("mic-off");
            forced = vs.mute;
        }
        if (!person.ringing && !badge.isEmpty()) {
            const QRect b(r.right() - 9, r.bottom() - 9, 12, 12);
            p.setPen(Qt::NoPen);
            p.setBrush(c.embedBg);
            p.drawRect(b.adjusted(-1, -1, 1, 1));
            p.drawPixmap(b, icons::pixmap(badge, 12, forced ? c.dnd : c.textBright));
        }
        // going live: a tag across the top, click to watch
        if (!person.ringing && vs.streaming) {
            QFont tag = font();
            tag.setBold(true);
            tag.setPixelSize(8);
            p.setFont(tag);
            const QRect t(r.left(), r.top() - 1, r.width(), 10);
            p.setPen(Qt::NoPen);
            p.setBrush(c.dnd);
            p.drawRect(t);
            p.setPen(Qt::white);
            p.drawText(t, Qt::AlignCenter, QStringLiteral("LIVE"));
        }
    }
}

int CallBar::personAt(const QPoint &pos) const
{
    for (int i = 0; i < people.size(); ++i)
        if (people.at(i).rect.contains(pos))
            return i;
    return -1;
}

bool CallBar::event(QEvent *e)
{
    if (e->type() == QEvent::ToolTip) {
        auto *help = static_cast<QHelpEvent *>(e);
        const int i = personAt(help->pos());
        if (i < 0) {
            QToolTip::hideText();
            e->ignore();
            return true;
        }
        const Person &person = people.at(i);
        QString text = store->nameIn(0, person.id);
        if (person.ringing)
            text = tr("%1 (ringing)").arg(text);
        else if (store->voiceStates.value(person.id).streaming && person.id != store->selfId)
            text = tr("%1 is live, click to watch").arg(text);
        else if (speaking.contains(person.id))
            text = tr("%1 (talking)").arg(text);
        QToolTip::showText(help->globalPos(), text, this);
        return true;
    }
    return QFrame::event(e);
}

void CallBar::mousePressEvent(QMouseEvent *e)
{
    const int i = personAt(e->position().toPoint());
    if (i >= 0 && e->button() == Qt::LeftButton && !people.at(i).ringing && people.at(i).id != store->selfId
        && store->voiceStates.value(people.at(i).id).streaming) {
        emit streamWanted(people.at(i).id);
        return;
    }
    if (i >= 0 && e->button() == Qt::LeftButton) {
        const QRect r = people.at(i).rect;
        emit userCardWanted(people.at(i).id, mapToGlobal(QPoint(r.left(), r.bottom() + 2)), false);
        return;
    }
    QFrame::mousePressEvent(e);
}

} // namespace tc
