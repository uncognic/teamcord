#include "ui/MessageView.h"

#include "ui/ClipPlayer.h"

#include "model/Prefs.h"
#include "net/ImageCache.h"
#include "ui/Animations.h"
#include "ui/Avatars.h"
#include "ui/Icons.h"
#include "ui/ImageViewer.h"
#include "ui/Markdown.h"
#include "ui/Theme.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QTextBlock>
#include <QTextCursor>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <climits>
#include <QDesktopServices>
#include <QLocale>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTimer>
#include <QToolButton>
#include <QTextDocument>
#include <QUrlQuery>
#include <QtMath>

namespace tc {

namespace {

// all spacing lives here so a density setting can drive it later
constexpr int Pad = 6;          // left/right edge
constexpr int Avatar = 28;
constexpr int AvatarGap = 6;
constexpr int GroupTop = 5;     // gap above a new author run
constexpr int ContTop = 1;      // gap above a continued message
constexpr int Bottom = 1;
constexpr int EmbedMax = 440;
constexpr int EmbedPad = 5;
constexpr int GroupMinutes = 7; // runs break after this long
constexpr int LoadMoreSpace = 28; // above the oldest message while there's more history
constexpr int ReactionEmoji = 16;
constexpr int StickerSize = 160;
constexpr int CachedDocs = 150; // a couple of tall screens' worth
constexpr int ImageMaxW = 400;
constexpr int ImageMaxH = 300;

// the first message there is, nothing older to load
bool atStart(const Store *st, Snowflake channelId)
{
    return channelId && st->historyComplete.contains(channelId);
}

bool hasMoreHistory(const Store *st, Snowflake channelId)
{
    return channelId && st->historyLoaded.contains(channelId) && !st->historyComplete.contains(channelId);
}

// without avatars the gutter is just wide enough for the hover time
int textLeft()
{
    if (pref(Prefs::ShowChatAvatars))
        return Pad + Avatar + AvatarGap;
    return Pad + QFontMetrics(theme::smallFont()).horizontalAdvance(QStringLiteral("00:00 PM")) + 6;
}

// custom emoji are <img src="emoji:ID?size=N">. they're looked up in the image cache on every
// paint rather than kept, so one still downloading appears as soon as it arrives
class EmojiDocument : public QTextDocument
{
protected:
    QVariant loadResource(int type, const QUrl &name) override
    {
        if (type != QTextDocument::ImageResource || name.scheme() != QLatin1String("emoji"))
            return QTextDocument::loadResource(type, name);
        const int size = qBound(1, QUrlQuery(name).queryItemValue(QStringLiteral("size")).toInt(), 128);

        const qreal dpr = qApp->devicePixelRatio();
        // not cached by the document, so an animated one gets its current frame each paint
        const QUrlQuery query(name);
        QPixmap pm = avatars::emoji(name.path().toULongLong(), size, dpr, query.hasQueryItem(QStringLiteral("animated")));
        if (pm.isNull()) {
            pm = QPixmap(qRound(size * dpr), qRound(size * dpr));
            pm.setDevicePixelRatio(dpr);
            pm.fill(Qt::transparent);
        }
        return pm;
    }
};

// in one line previews custom emoji are just their name
QString plainEmoji(QString text)
{
    static const QRegularExpression re(QStringLiteral("<a?:(\\w+):\\d+>"));
    return text.replace(re, QStringLiteral(":\\1:"));
}

// shown inline when discord told us how big it is (and images are on), everything else is a file row
bool isImage(const Attachment &a)
{
    return pref(Prefs::ShowImages) && a.contentType.startsWith(QLatin1String("image/")) && a.width > 0 && a.height > 0;
}

// custom emoji in reactions drawn as their image, or as :name: like in the text
bool emojiImage(const Reaction &r)
{
    return r.emojiId && pref(Prefs::CustomEmojiImages);
}

// sound that plays in the chat (when this build can play it): a player row, not a file row
bool isAudio(const Attachment &a)
{
    return ClipPlayer::instance() && (a.durationSecs > 0 || a.contentType.startsWith(QLatin1String("audio/")));
}

QString clock(qint64 ms)
{
    const qint64 s = ms / 1000;
    return QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0'));
}

constexpr int AudioHeight = 34;

bool isSpoiler(const Attachment &a)
{
    return a.filename.startsWith(QLatin1String("SPOILER_"));
}

// fits in maxW x ImageMaxH, never scaled up
QSize thumbSize(const Attachment &a, int maxW)
{
    const int w = qMin(maxW, ImageMaxW);
    QSize s(a.width, a.height);
    if (s.width() > w || s.height() > ImageMaxH)
        s.scale(w, ImageMaxH, Qt::KeepAspectRatio);
    return s.expandedTo(QSize(1, 1));
}

bool isVideo(const Attachment &a)
{
    return pref(Prefs::ShowImages) && a.contentType.startsWith(QLatin1String("video/")) && a.width > 0 && a.height > 0
           && !a.proxyUrl.isEmpty();
}

// the media proxy scales it down for us, so a huge photo arrives at thumbnail size, and for a
// video it makes a still of the first frame
QString sizedUrl(const QString &proxyUrl, const QString &url, QSize size, qreal dpr, bool still = false)
{
    if (proxyUrl.isEmpty())
        return url;
    const QChar sep = proxyUrl.contains(QLatin1Char('?')) ? QLatin1Char('&') : QLatin1Char('?');
    return proxyUrl + sep + QStringLiteral("width=%1&height=%2").arg(qRound(size.width() * dpr)).arg(qRound(size.height() * dpr))
           + (still ? QStringLiteral("&format=webp") : QString());
}

QString thumbUrl(const Attachment &a, QSize size, qreal dpr)
{
    return sizedUrl(a.proxyUrl, a.url, size, dpr, isVideo(a));
}

// fits in maxW x ImageMaxH, never scaled up. a picture without a size is a square
QSize mediaSize(const EmbedMedia &m, int maxW, int maxH = ImageMaxH)
{
    QSize s(m.width > 0 ? m.width : maxH, m.height > 0 ? m.height : maxH);
    if (s.width() > maxW || s.height() > maxH)
        s.scale(maxW, maxH, Qt::KeepAspectRatio);
    return s.expandedTo(QSize(1, 1));
}

// the picture a link preview shows big: its image, or for a video, gif or picture link its thumbnail
const EmbedMedia &bigMedia(const Embed &e)
{
    if (!e.image.isNull())
        return e.image;
    static const EmbedMedia none;
    const bool thumbIsBig = e.type == QLatin1String("video") || e.type == QLatin1String("gifv") || e.type == QLatin1String("image")
                            || e.mediaOnly();
    return thumbIsBig ? e.thumbnail : none;
}

// a link preview's picture the viewer can show: not a video's or a gif's still
bool viewableEmbed(const Embed &e)
{
    return pref(Prefs::ShowEmbeds) && pref(Prefs::ShowImages) && !bigMedia(e).isNull() && e.type != QLatin1String("video")
           && e.type != QLatin1String("gifv") && e.video.isNull();
}

// a play button over videos, a tag over gifs
void paintMediaBadge(QPainter *p, const QRect &r, bool video, bool gif)
{
    const auto &c = theme::colors();
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    if (video) {
        const int d = qMin(44, qMin(r.width(), r.height()) - 8);
        if (d > 12) {
            const QRectF circle(r.center().x() - d / 2.0, r.center().y() - d / 2.0, d, d);
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(0, 0, 0, 170));
            p->drawEllipse(circle);
            p->setBrush(Qt::white);
            const QPointF m = circle.center();
            const qreal s = d / 4.5;
            const QPointF tri[3] = { m + QPointF(-s * 0.7, -s), m + QPointF(-s * 0.7, s), m + QPointF(s * 1.1, 0) };
            p->drawPolygon(tri, 3);
        }
    }
    if (gif) {
        QFont f = theme::smallFont();
        f.setBold(true);
        const QFontMetrics fm(f);
        const QRect tag(r.left() + 4, r.top() + 4, fm.horizontalAdvance(QStringLiteral("GIF")) + 8, fm.height() + 2);
        p->setPen(Qt::NoPen);
        p->setBrush(QColor(0, 0, 0, 170));
        p->drawRoundedRect(tag, 3, 3);
        p->setFont(f);
        p->setPen(c.textBright);
        p->drawText(tag, Qt::AlignCenter, QStringLiteral("GIF"));
    }
    p->restore();
}

QString sizeText(qint64 bytes)
{
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

// only web links leave the app, whatever else a message manages to put in an href
bool openable(const QString &url)
{
    return url.startsWith(QLatin1String("https://")) || url.startsWith(QLatin1String("http://"));
}

QString timeText(const QDateTime &ts)
{
    // the day dividers already carry the date
    const bool seconds = pref(Prefs::ShowSeconds);
    if (pref(Prefs::Clock24h))
        return ts.toLocalTime().toString(seconds ? QStringLiteral("HH:mm:ss") : QStringLiteral("HH:mm"));
    return ts.toLocalTime().toString(seconds ? QStringLiteral("h:mm:ss AP") : QStringLiteral("h:mm AP"));
}

QString dayText(const QDate &d)
{
    if (d == QDate::currentDate())
        return QStringLiteral("Today");
    if (d == QDate::currentDate().addDays(-1))
        return QStringLiteral("Yesterday");
    return d.toString(QStringLiteral("dddd, d MMMM yyyy"));
}

} // namespace

// ---- model ----

MessageModel::MessageModel(const Store *store, QObject *parent)
    : QAbstractListModel(parent), st(store)
{
}

void MessageModel::setChannel(Snowflake channelId)
{
    channel = channelId;
    reload();
}

void MessageModel::reload()
{
    beginResetModel();
    msgs = st->messages.value(channel);
    endResetModel();
}

void MessageModel::insertMessage(const Message &m)
{
    // almost always the newest, but keep id order if not. ours in flight stay at the bottom
    qsizetype row = msgs.size();
    if (!m.pending)
        while (row > 0 && (msgs.at(row - 1).pending || msgs.at(row - 1).id > m.id))
            --row;
    if (row > 0 && msgs.at(row - 1).id == m.id)
        return;
    beginInsertRows({}, int(row), int(row));
    msgs.insert(row, m);
    endInsertRows();
    // the next message may no longer start a group
    if (row + 1 < msgs.size())
        emit dataChanged(index(int(row + 1)), index(int(row + 1)));
}

void MessageModel::updateMessage(const Message &m)
{
    for (qsizetype row = 0; row < msgs.size(); ++row) {
        if (msgs.at(row).id == m.id) {
            msgs[row] = m;
            emit dataChanged(index(int(row)), index(int(row)));
            return;
        }
    }
}

void MessageModel::removeMessage(Snowflake id)
{
    for (qsizetype row = 0; row < msgs.size(); ++row) {
        if (msgs.at(row).id != id)
            continue;
        beginRemoveRows({}, int(row), int(row));
        msgs.removeAt(row);
        endRemoveRows();
        // the one after may now start a group
        if (row < msgs.size())
            emit dataChanged(index(int(row)), index(int(row)));
        return;
    }
}

int MessageModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(msgs.size());
}

QVariant MessageModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || role != Qt::DisplayRole)
        return {};
    return msgs.at(index.row()).content;
}

int MessageModel::rowOf(Snowflake id) const
{
    // the newest are at the end and get asked about most
    for (qsizetype row = msgs.size() - 1; row >= 0; --row)
        if (msgs.at(row).id == id)
            return int(row);
    return -1;
}

bool MessageModel::startsGroup(int row) const
{
    if (row == 0)
        return true;
    const Message &cur = msgs.at(row);
    const Message &prev = msgs.at(row - 1);
    return cur.authorId != prev.authorId || cur.replyTo != 0 || startsDay(row)
           || prev.timestamp.secsTo(cur.timestamp) > GroupMinutes * 60;
}

bool MessageModel::startsDay(int row) const
{
    if (row == 0)
        return true;
    return msgs.at(row).timestamp.toLocalTime().date() != msgs.at(row - 1).timestamp.toLocalTime().date();
}

// ---- delegate ----

MessageDelegate::MessageDelegate(MessageModel *model, QAbstractItemView *view)
    : QStyledItemDelegate(view), model(model), view(view), docs(CachedDocs), embedDocs(CachedDocs)
{
}

MessageDelegate::~MessageDelegate()
{
    clearCache();
}

void MessageDelegate::forget(Snowflake messageId)
{
    docs.remove(messageId);
    const QString id = QString::number(messageId);
    const QString prefix = id + QLatin1Char('/');
    for (const QString &key : embedDocs.keys())
        if (key.startsWith(prefix))
            embedDocs.remove(key);
    heights.removeIf([&](const auto &it) { return it.key() == id || it.key().startsWith(prefix); });
}

void MessageDelegate::clearCache()
{
    docs.clear();
    embedDocs.clear();
    heights.clear();
}

int MessageDelegate::viewWidth() const
{
    return view->viewport()->width();
}

static QTextDocument *makeDoc(const QString &html, const QFont &font, int width)
{
    auto *doc = new EmojiDocument;
    doc->setDefaultFont(font);
    doc->setDocumentMargin(0);
    doc->setDefaultStyleSheet(markdown::documentCss());
    doc->setHtml(html);
    doc->setTextWidth(width);
    return doc;
}

// a message with nothing to say in text: only files, embeds or reactions
// a message that's only the link of the gif or picture shown under it says nothing more, like discord
static bool onlyMediaLink(const Message &m)
{
    if (m.embeds.size() != 1 || !m.embeds.first().mediaOnly() || !pref(Prefs::ShowEmbeds) || !pref(Prefs::ShowImages))
        return false;
    const QString text = m.content.trimmed();
    return !text.isEmpty() && (text == m.embeds.first().url || text == bigMedia(m.embeds.first()).url);
}

static bool hasBody(const Message &m)
{
    return (!m.content.isEmpty() && !onlyMediaLink(m)) || !m.sendError.isEmpty() || (m.pending && !m.attachments.isEmpty());
}

QTextDocument *MessageDelegate::bodyDoc(const Message &m, Snowflake guildId, int width) const
{
    const bool uploading = m.pending && !m.attachments.isEmpty();
    if (!hasBody(m))
        return nullptr;
    if (QTextDocument *doc = docs.object(m.id)) {
        if (doc->textWidth() != width)
            doc->setTextWidth(width);
        return doc;
    }

    const Store *st = model->store();
    const auto &c = theme::colors();
    QString html = markdown::toHtml(m.content, markdown::names(st, guildId), revealed.value(m.id));
    if (m.edited)
        html += QStringLiteral(" <span style=\"color:%1;font-size:8pt\">(edited)</span>").arg(c.textMuted.name());
    if (m.deleted)
        html += QStringLiteral(" <span style=\"color:%1;font-size:8pt\">(deleted)</span>").arg(c.dnd.name());
    // what it said before each edit, oldest first, greyed out above what it says now
    QString earlier;
    for (const auto &[when, text] : m.previous)
        earlier += QStringLiteral("<span style=\"color:%1\">%2</span> <span style=\"color:%1;font-size:7pt\">(before %3)</span><br>")
                       .arg(c.textMuted.name(), markdown::toHtml(text, markdown::names(st, guildId)), timeText(when));
    if (uploading)
        html += QStringLiteral(" <span style=\"color:%1;font-size:8pt\">(uploading...)</span>").arg(c.textMuted.name());
    if (!m.sendError.isEmpty())
        html += QStringLiteral(" <span style=\"color:%1;font-size:8pt\">(not sent: %2)</span>")
                    .arg(c.dnd.name(), m.sendError.toHtmlEscaped());

    // not confirmed yet: greyed out, refused or deleted: red
    const QColor color = m.pending ? c.textMuted : !m.sendError.isEmpty() ? c.dnd : m.deleted ? c.dnd.lighter(120) : c.text;
    QTextDocument *doc = makeDoc(earlier + QStringLiteral("<span style=\"color:%1\">%2</span>").arg(color.name(), html),
                                 theme::chatFont(), width);
    docs.insert(m.id, doc);
    return doc;
}

QTextDocument *MessageDelegate::embedDoc(Snowflake msgId, int idx, const Embed &e, int width) const
{
    if (!e.hasText())
        return nullptr;
    const QString key = QStringLiteral("%1/%2").arg(msgId).arg(idx);
    if (QTextDocument *doc = embedDocs.object(key)) {
        if (doc->textWidth() != width)
            doc->setTextWidth(width);
        return doc;
    }
    const auto &c = theme::colors();
    QString html;
    if (!e.description.isEmpty())
        html += markdown::toHtml(e.description, {});
    // fields: a run of inline ones shares rows three across, the others get a row each
    if (!e.fields.isEmpty()) {
        html += QStringLiteral("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"2\" style=\"margin-top:3px\">");
        for (qsizetype i = 0; i < e.fields.size();) {
            QList<EmbedField> row;
            if (e.fields.at(i).inlined)
                while (i < e.fields.size() && e.fields.at(i).inlined && row.size() < 3)
                    row << e.fields.at(i++);
            else
                row << e.fields.at(i++);
            html += QStringLiteral("<tr>");
            for (const EmbedField &f : std::as_const(row))
                html += QStringLiteral("<td valign=\"top\" width=\"%1%\" colspan=\"%2\"><b style=\"color:%3\">%4</b><br>%5</td>")
                            .arg(row.size() == 1 && !f.inlined ? 100 : 33)
                            .arg(row.size() == 1 && !f.inlined ? 3 : 1)
                            .arg(c.textBright.name(), markdown::toHtml(f.name, {}), markdown::toHtml(f.value, {}));
            for (qsizetype k = row.size(); k < 3 && row.first().inlined; ++k)
                html += QStringLiteral("<td width=\"33%\"></td>");
            html += QStringLiteral("</tr>");
        }
        html += QStringLiteral("</table>");
    }
    QStringList foot;
    if (!e.footer.isEmpty())
        foot << e.footer.toHtmlEscaped();
    if (e.timestamp.isValid())
        foot << QLocale().toString(e.timestamp.toLocalTime(), QLocale::ShortFormat).toHtmlEscaped();
    if (!foot.isEmpty())
        html += QStringLiteral("<p style=\"margin-top:4px\"><span style=\"color:%1;font-size:8pt\">%2</span></p>")
                    .arg(c.textMuted.name(), foot.join(QStringLiteral(" &bull; ")));
    QTextDocument *doc = makeDoc(QStringLiteral("<div style=\"color:%1\">%2</div>").arg(c.text.name(), html), theme::chatFont(), width);
    embedDocs.insert(key, doc);
    return doc;
}

MessageDelegate::Layout MessageDelegate::layoutFor(int row, int width, bool withDocs) const
{
    // the height of some laid out text, built (and remembered) unless an earlier one will do
    const auto textHeight = [this, withDocs](const QString &key, int w, const auto &build) {
        if (!withDocs) {
            const auto it = heights.constFind(key);
            if (it != heights.constEnd() && it->first == w)
                return std::pair<QTextDocument *, int> { nullptr, it->second };
        }
        QTextDocument *doc = build();
        const int h = doc ? qCeil(doc->size().height()) : 0;
        heights.insert(key, { w, h });
        return std::pair<QTextDocument *, int> { doc, h };
    };

    const Message &m = model->at(row);
    const Channel *ch = model->store()->channel(m.channelId);
    const Snowflake guildId = ch ? ch->guildId : 0;

    const QFontMetrics fm(theme::chatFont());
    const QFontMetrics sfm(theme::smallFont());
    const int textX = textLeft();
    const int textW = qMax(80, width - textX - Pad);

    Layout L;
    L.group = model->startsGroup(row);
    L.day = model->startsDay(row) && pref(Prefs::DayDividers);
    int y = 0;

    // room for the load more button, which the view puts there
    if (row == 0 && hasMoreHistory(model->store(), model->channelId())) {
        y += LoadMoreSpace;
    } else if (row == 0 && atStart(model->store(), model->channelId())) {
        y += 10;
        L.startRect = QRect(textLeft(), y, textW, fm.height() + 2 + sfm.height());
        y = L.startRect.bottom() + 1 + 6;
    }

    if (L.day) {
        y += 4;
        L.dayRect = QRect(0, y, width, sfm.height());
        y += sfm.height() + 2;
    }
    if (continuesBlocked(row)) {
        L.blocked = -1;
        return L;
    }
    // the first one we hadn't read gets a line above it
    if (unreadLineAt(row)) {
        y += 3;
        L.unreadRect = QRect(0, y, width, sfm.height());
        y += sfm.height() + 1;
    }
    L.top = !L.unreadRect.isNull() ? L.unreadRect.bottom() + 2 : L.day ? L.dayRect.bottom() + 3 : y;

    const int extra = prefInt(Prefs::ExtraSpacing);
    if (blockedHidden(row)) {
        // one line for the whole run
        int n = 1;
        while (row + n < model->rowCount() && continuesBlocked(row + n))
            ++n;
        L.group = false;
        L.blocked = n;
        y += GroupTop + extra;
        L.blockedRect = QRect(textX, y, textW, fm.height());
        y += fm.height() + GroupTop;
        L.height = y;
        return L;
    }
    if (L.group) {
        y += GroupTop + extra;
        if (m.replyTo) {
            L.replyRect = QRect(textX, y, textW, sfm.height());
            y += sfm.height() + 1;
        }
        if (pref(Prefs::ShowChatAvatars))
            L.avatarRect = QRect(Pad, y, Avatar, Avatar);
        L.headerRect = QRect(textX, y, textW, fm.height());
        y += fm.height();
    } else {
        y += ContTop + extra / 2;
    }

    if (hasBody(m)) {
        const auto [doc, h] = textHeight(QString::number(m.id), textW, [&] { return bodyDoc(m, guildId, textW); });
        L.body = doc;
        L.bodyRect = QRect(textX, y, textW, h);
        y += h;
    }

    if (m.poll) {
        // the question, a row per answer, a line saying how many voted and until when
        y += 4;
        const int rowH = fm.height() + 10;
        const int w = qMin(EmbedMax, textW);
        const int top = y;
        y += 6 + fm.height() + 6;
        for (int i = 0; i < m.poll->answers.size(); ++i) {
            L.pollAnswers << QRect(textX + 8, y, w - 16, rowH);
            y += rowH + 4;
        }
        y += QFontMetrics(theme::smallFont()).height() + 6;
        L.poll = QRect(textX, top, w, y - top);
    }

    for (const Attachment &a : m.attachments) {
        y += 3;
        if (isImage(a) || isVideo(a)) {
            const QSize s = thumbSize(a, textW);
            L.attachments << QRect(QPoint(textX, y), s);
            y += s.height();
        } else if (isAudio(a)) {
            L.attachments << QRect(textX, y, qMin(EmbedMax, textW), AudioHeight);
            y += AudioHeight;
        } else {
            const int h = fm.height() + 8;
            L.attachments << QRect(textX, y, qMin(EmbedMax, textW), h);
            y += h;
        }
    }

    for (int i = 0; i < m.stickers.size(); ++i) {
        // the picture, or with images off a row with its name
        y += 3;
        const int h = pref(Prefs::ShowImages) ? qMin(StickerSize, textW) : fm.height() + 8;
        L.stickers << QRect(textX, y, pref(Prefs::ShowImages) ? h : qMin(EmbedMax, textW), h);
        y += h;
    }

    for (int i = 0; i < m.embeds.size() && pref(Prefs::ShowEmbeds); ++i) {
        const Embed &e = m.embeds.at(i);
        const bool pictures = pref(Prefs::ShowImages);
        y += 3;
        EmbedLayout el;
        if (e.mediaOnly()) {
            // a picture link or a gif: just the picture, or with images off its address in a box
            const QSize s = pictures ? mediaSize(bigMedia(e), qMin(textW, ImageMaxW)) : QSize(qMin(EmbedMax, textW), fm.height() + 8);
            el.rect = el.media = QRect(QPoint(textX, y), s);
            el.bare = pictures;
            y += s.height();
            L.embeds << el;
            continue;
        }
        const int ew = qMin(EmbedMax, textW);
        int innerW = ew - 3 - EmbedPad * 2;
        const int innerX = textX + 3 + EmbedPad;
        const EmbedMedia &big = bigMedia(e);
        constexpr int Thumb = 80;
        // a small thumbnail sits right of the text, which gets narrower for it
        if (pictures && big.isNull() && !e.thumbnail.isNull() && innerW > Thumb * 2) {
            el.thumb = QRect(QPoint(textX + ew - EmbedPad - Thumb, y + EmbedPad), mediaSize(e.thumbnail, Thumb, Thumb));
            innerW -= Thumb + EmbedPad;
        }
        el.textW = innerW;
        int descH = 0;
        if (e.hasText()) {
            const auto [doc, h] = textHeight(QStringLiteral("%1/%2").arg(m.id).arg(i), innerW,
                                             [&] { return embedDoc(m.id, i, e, innerW); });
            el.desc = doc;
            descH = h;
        }
        int h = EmbedPad;
        if (!e.provider.isEmpty())
            h += sfm.height() + 1;
        if (!e.title.isEmpty()) {
            el.title = QRect(innerX, y + h, innerW, fm.height());
            h += fm.height() + 1;
        }
        el.descPos = QPoint(innerX, y + h);
        h += descH;
        if (pictures && !big.isNull()) {
            if (h > EmbedPad)
                h += 4;
            el.media = QRect(QPoint(innerX, y + h), mediaSize(big, ew - 3 - EmbedPad * 2));
            h += el.media.height();
        }
        if (!el.thumb.isNull())
            h = qMax(h, el.thumb.bottom() + 1 - y);
        h += EmbedPad;
        el.rect = QRect(textX, y, ew, h);
        y += h;
        L.embeds << el;
    }

    // a bot's buttons, a row each as it sent them, wrapping when narrow. a select is a wide box
    for (const QList<Component> &row : m.components) {
        y += 4;
        const int bh = fm.height() + 10;
        int x = textX;
        QList<QRect> rects;
        for (const Component &comp : row) {
            int w;
            if (comp.type == 2) {
                const QString text = (comp.emoji.isEmpty() ? QString() : comp.emoji + QLatin1Char(' ')) + comp.label;
                w = qMax(40, fm.horizontalAdvance(text) + 20 + (comp.style == 5 ? 14 : 0));
            } else {
                w = qMin(textW, 360);
            }
            if (x + w > textX + textW && x > textX) {
                x = textX;
                y += bh + 4;
            }
            rects << QRect(x, y, w, bh);
            x += w + 6;
        }
        y += bh;
        L.components << rects;
    }

    if (!m.reactions.isEmpty()) {
        y += 3;
        const int rh = fm.height() + 2;
        int x = textX;
        for (const Reaction &r : m.reactions) {
            const QString count = QLatin1Char(' ') + QString::number(r.count);
            const int w = (emojiImage(r) ? ReactionEmoji : fm.horizontalAdvance(r.emoji)) + fm.horizontalAdvance(count) + 10;
            if (x + w > textX + textW && x > textX) {
                x = textX;
                y += rh + 2;
            }
            L.reactions << QRect(x, y, w, rh);
            x += w + 3;
        }
        y += rh;
    }

    if (m.threadId) {
        y += 3;
        L.thread = QRect(textX, y, qMin(EmbedMax, textW), fm.height() + 6);
        y += L.thread.height();
    }

    if (L.group)
        y = qMax(y, L.avatarRect.bottom() + 1);
    y += Bottom;
    L.height = y;
    return L;
}

QString MessageDelegate::urlAt(int row, int width, const QPoint &pos) const
{
    const Message &m = model->at(row);
    const Layout L = layoutFor(row, width);
    auto anchor = [&pos](QTextDocument *doc, QPoint topLeft) {
        return doc ? doc->documentLayout()->anchorAt(pos - topLeft) : QString();
    };

    QString url;
    if (L.body && L.bodyRect.contains(pos))
        url = anchor(L.body, L.bodyRect.topLeft());
    for (int i = 0; url.isEmpty() && i < L.attachments.size(); ++i)
        if (L.attachments.at(i).contains(pos) && !isAudio(m.attachments.at(i)))
            url = m.attachments.at(i).url;
    for (int i = 0; url.isEmpty() && i < L.embeds.size(); ++i) {
        const EmbedLayout &el = L.embeds.at(i);
        if (!el.rect.contains(pos))
            continue;
        const Embed &e = m.embeds.at(i);
        if (el.media.contains(pos) || el.thumb.contains(pos)) {
            const EmbedMedia &shown = el.thumb.contains(pos) ? e.thumbnail : bigMedia(e);
            url = !e.url.isEmpty() ? e.url : shown.url;
        } else if (el.title.contains(pos) && pos.x() < el.title.left() + QFontMetrics(theme::chatFont()).horizontalAdvance(e.title) + 8)
            url = e.url;
        else
            url = anchor(el.desc, el.descPos);
    }
    return openable(url) || url.startsWith(QLatin1String("channel:")) ? url : QString();
}

Snowflake MessageDelegate::authorAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width, false);
    if (!L.group)
        return 0;
    const Message &m = model->at(row);
    if (L.avatarRect.contains(pos))
        return m.authorId;
    // the name, not the whole header line
    const Channel *ch = model->store()->channel(m.channelId);
    QFont bold = theme::chatFont();
    bold.setBold(true);
    const int nameW = QFontMetrics(bold).horizontalAdvance(model->store()->nameIn(ch ? ch->guildId : 0, m.authorId));
    const QRect name(L.headerRect.left(), L.headerRect.top(), nameW, L.headerRect.height());
    return name.contains(pos) ? m.authorId : 0;
}

bool MessageDelegate::blockedHidden(int row) const
{
    const Message &m = model->at(row);
    return pref(Prefs::HideBlocked) && model->store()->relationships.value(m.authorId) == Relationship::Blocked
           && !shownBlocked.contains(m.id);
}

bool MessageDelegate::unreadLineAt(int row) const
{
    const Message &m = model->at(row);
    return unreadAfter && m.id > unreadAfter && (row == 0 || model->at(row - 1).id <= unreadAfter) && pref(Prefs::UnreadDivider);
}

bool MessageDelegate::continuesBlocked(int row) const
{
    // a day or the new line breaks the run, the next part gets its own line
    return row > 0 && blockedHidden(row) && blockedHidden(row - 1) && !(model->startsDay(row) && pref(Prefs::DayDividers))
           && !unreadLineAt(row);
}

bool MessageDelegate::blockedAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width, false);
    return L.blocked > 0 && L.blockedRect.contains(pos);
}

void MessageDelegate::showBlocked(int row)
{
    if (!blockedHidden(row))
        return;
    // the whole run first: once its first is shown the rest wouldn't count as continuing it
    int end = row + 1;
    while (end < model->rowCount() && continuesBlocked(end))
        ++end;
    for (int r = row; r < end; ++r)
        shownBlocked.insert(model->at(r).id);
}

int MessageDelegate::textPosAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width);
    if (!L.body)
        return -1;
    const int end = L.body->characterCount() - 1;
    if (pos.y() < L.bodyRect.top())
        return 0;
    if (pos.y() > L.bodyRect.bottom())
        return end;
    // left of the text is the line's start, right of it the line's end
    const QPointF inside(qBound(0, pos.x() - L.bodyRect.left(), L.bodyRect.width()), pos.y() - L.bodyRect.top());
    const int at = L.body->documentLayout()->hitTest(inside, Qt::FuzzyHit);
    return at < 0 ? end : qBound(0, at, end);
}

int MessageDelegate::textEnd(int row, int width) const
{
    const Layout L = layoutFor(row, width);
    return L.body ? L.body->characterCount() - 1 : -1;
}

std::pair<int, int> MessageDelegate::wordAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width);
    if (!L.body || !L.bodyRect.contains(pos))
        return { -1, -1 };
    const int at = L.body->documentLayout()->hitTest(pos - L.bodyRect.topLeft(), Qt::FuzzyHit);
    if (at < 0)
        return { -1, -1 };
    QTextCursor cur(L.body);
    cur.setPosition(at);
    cur.select(QTextCursor::WordUnderCursor);
    if (!cur.hasSelection())
        return { -1, -1 };
    return { cur.selectionStart(), cur.selectionEnd() };
}

QString MessageDelegate::textOf(int row, int width, int from, int to) const
{
    const Layout L = layoutFor(row, width);
    if (!L.body)
        return {};
    const Message &m = model->at(row);
    const int end = L.body->characterCount() - 1;
    from = qBound(0, from, end);
    to = qBound(0, to, end);
    // custom emoji are pictures in the text, their names are in what the message says
    QHash<QString, QString> emojiNames;
    static const QRegularExpression custom(QStringLiteral("<a?:(\\w+):(\\d+)>"));
    for (auto it = custom.globalMatch(m.content); it.hasNext();) {
        const auto match = it.next();
        emojiNames.insert(match.captured(2), QLatin1Char(':') + match.captured(1) + QLatin1Char(':'));
    }
    QString out;
    for (QTextBlock b = L.body->begin(); b.isValid() && b.position() < to; b = b.next()) {
        // the break before this paragraph, if it's inside
        if (b.position() > 0 && b.position() - 1 >= from)
            out += QLatin1Char('\n');
        for (auto it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            const int s = qMax(from, f.position());
            const int e = qMin(to, f.position() + f.length());
            if (s >= e)
                continue;
            if (f.charFormat().isImageFormat()) {
                const QString name = emojiNames.value(QUrl(f.charFormat().toImageFormat().name()).path());
                for (int i = s; i < e; ++i)
                    out += name;
            } else {
                out += f.text().mid(s - f.position(), e - s);
            }
        }
    }
    out.replace(QChar::Nbsp, QLatin1Char(' '));
    out.replace(QChar::LineSeparator, QLatin1Char('\n'));
    // what we add after the text isn't part of the message
    if (to >= end && (m.edited || m.pending || !m.sendError.isEmpty())) {
        static const QRegularExpression status(QStringLiteral("\\s*\\((edited|uploading\\.\\.\\.|not sent: .*)\\)\\s*$"));
        out.remove(status);
    }
    return out;
}

std::pair<int, double> MessageDelegate::audioAt(int row, int width, const QPoint &pos) const
{
    const Message &m = model->at(row);
    const Layout L = layoutFor(row, width, false);
    for (int i = 0; i < m.attachments.size() && i < L.attachments.size(); ++i) {
        const QRect r = L.attachments.at(i);
        if (!isAudio(m.attachments.at(i)) || !r.contains(pos))
            continue;
        // the button plays and pauses, the waveform goes to that point
        const QRect wave = r.adjusted(AudioHeight, 0, -60, 0);
        if (pos.x() < wave.left())
            return { i, -1 };
        return { i, std::clamp(double(pos.x() - wave.left()) / qMax(1, wave.width()), 0.0, 1.0) };
    }
    return { -1, -1 };
}

std::pair<int, int> MessageDelegate::componentAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width, false);
    for (int r = 0; r < L.components.size(); ++r)
        for (int i = 0; i < L.components.at(r).size(); ++i)
            if (L.components.at(r).at(i).contains(pos))
                return { r, i };
    return { -1, -1 };
}

int MessageDelegate::pollAnswerAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width, false);
    for (int i = 0; i < L.pollAnswers.size(); ++i)
        if (L.pollAnswers.at(i).contains(pos))
            return i;
    return -1;
}

int MessageDelegate::imageAt(int row, int width, const QPoint &pos) const
{
    const Message &m = model->at(row);
    const Layout L = layoutFor(row, width, false);
    int n = 0;
    for (int i = 0; i < m.attachments.size(); ++i) {
        if (!isImage(m.attachments.at(i)))
            continue;
        if (i < L.attachments.size() && L.attachments.at(i).contains(pos))
            return n;
        ++n;
    }
    for (int i = 0; i < m.embeds.size() && i < L.embeds.size(); ++i) {
        if (!viewableEmbed(m.embeds.at(i)))
            continue;
        if (L.embeds.at(i).media.contains(pos))
            return n;
        ++n;
    }
    return -1;
}

QString MessageDelegate::stickerAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width, false);
    for (int i = 0; i < L.stickers.size(); ++i)
        if (L.stickers.at(i).contains(pos))
            return model->at(row).stickers.value(i).name;
    return {};
}

int MessageDelegate::spoilerAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width);
    if (!L.body || !L.bodyRect.contains(pos))
        return -1;
    const QString anchor = L.body->documentLayout()->anchorAt(pos - L.bodyRect.topLeft());
    return anchor.startsWith(QLatin1String("spoiler:")) ? anchor.mid(8).toInt() : -1;
}

void MessageDelegate::reveal(Snowflake messageId, int spoiler)
{
    revealed[messageId].insert(spoiler);
    forget(messageId);
}

Snowflake MessageDelegate::replyAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width, false);
    return L.replyRect.contains(pos) ? model->at(row).replyTo : 0;
}

Snowflake MessageDelegate::threadAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width);
    return L.thread.contains(pos) ? model->at(row).threadId : 0;
}

int MessageDelegate::reactionAt(int row, int width, const QPoint &pos) const
{
    const Layout L = layoutFor(row, width);
    for (int i = 0; i < L.reactions.size(); ++i)
        if (L.reactions.at(i).contains(pos))
            return i;
    return -1;
}

QSize MessageDelegate::sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const
{
    return QSize(viewWidth(), layoutFor(index.row(), viewWidth(), false).height);
}

void MessageDelegate::paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const auto &c = theme::colors();
    const Store *st = model->store();
    const Message &m = model->at(index.row());
    const Channel *ch = st->channel(m.channelId);
    const Snowflake guildId = ch ? ch->guildId : 0;
    const Layout L = layoutFor(index.row(), option.rect.width());
    const QRect r = option.rect;
    const QPoint o = r.topLeft();

    const bool hover = option.state & QStyle::State_MouseOver;
    const bool mentionsMe = m.mentionsMe || m.content.contains(QStringLiteral("<@%1>").arg(st->selfId));

    p->save();
    p->setClipRect(r);
    p->fillRect(r, c.chatBg);

    if (!L.startRect.isNull()) {
        const QRect sr = L.startRect.translated(o);
        const Channel *chan = st->channel(model->channelId());
        const QString title = st->channelTitle(model->channelId());
        const bool dm = chan && (chan->kind == ChannelKind::Dm || chan->kind == ChannelKind::GroupDm);
        QFont big = theme::chatFont();
        big.setBold(true);
        p->setFont(big);
        p->setPen(c.textBright);
        p->drawText(QRect(sr.left(), sr.top(), sr.width(), QFontMetrics(big).height()), Qt::AlignLeft | Qt::AlignVCenter, title);
        p->setFont(theme::smallFont());
        p->setPen(c.textMuted);
        const QFontMetrics sfm(theme::smallFont());
        const QString line = dm ? tr("This is the start of your conversation with %1.").arg(title)
                                : tr("This is the start of %1.").arg(title);
        p->drawText(QRect(sr.left(), sr.bottom() + 1 - sfm.height(), sr.width(), sfm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    sfm.elidedText(line, Qt::ElideRight, sr.width()));
    }

    // day divider: thin rule with the date in the middle
    if (L.day) {
        const QRect dr = L.dayRect.translated(o);
        p->setFont(theme::smallFont());
        const QString label = dayText(m.timestamp.toLocalTime().date());
        const int tw = QFontMetrics(theme::smallFont()).horizontalAdvance(label) + 12;
        const int mid = dr.center().y();
        p->setPen(c.sectionBg);
        p->drawLine(dr.left() + Pad, mid, dr.center().x() - tw / 2, mid);
        p->drawLine(dr.center().x() + tw / 2, mid, dr.right() - Pad, mid);
        p->setPen(c.textDim);
        p->drawText(dr, Qt::AlignCenter, label);
    }

    if (!L.unreadRect.isNull()) {
        // a red rule with "new" at its right end
        const QRect nr = L.unreadRect.translated(o);
        const QFontMetrics sfm(theme::smallFont());
        const QString label = tr("NEW");
        QFont tag = theme::smallFont();
        tag.setBold(true);
        const int tw = QFontMetrics(tag).horizontalAdvance(label) + 8;
        const QRect box(nr.right() - Pad - tw, nr.top(), tw, nr.height());
        p->fillRect(QRect(nr.left() + Pad, nr.center().y(), box.left() - nr.left() - Pad, 1), c.dnd);
        p->fillRect(box, c.dnd);
        p->setFont(tag);
        p->setPen(Qt::white);
        p->drawText(box, Qt::AlignCenter, label);
    }

    if (L.blocked) {
        if (L.blocked > 0) {
            const QRect br = L.blockedRect.translated(o);
            const QString what = L.blocked == 1 ? tr("1 blocked message") : tr("%1 blocked messages").arg(L.blocked);
            p->setFont(theme::chatFont());
            p->setPen(c.textMuted);
            p->drawText(br, Qt::AlignLeft | Qt::AlignVCenter, what);
            const int x = br.left() + QFontMetrics(theme::chatFont()).horizontalAdvance(what + QLatin1String("  "));
            p->setPen(hover ? c.textBright : c.link);
            p->drawText(QRect(x, br.top(), br.right() - x, br.height()), Qt::AlignLeft | Qt::AlignVCenter, tr("Show"));
        }
        p->restore();
        return;
    }

    // highlight only the message itself, not the day divider above it
    const QRect msgRect(r.left(), r.top() + L.top, r.width(), r.height() - L.top);
    if (m.id == highlighted) {
        p->fillRect(msgRect, c.highlight.darker(260));
        p->fillRect(QRect(msgRect.left(), msgRect.top(), 2, msgRect.height()), c.link);
    } else if (m.deleted) {
        // a red wash and bar, like a mention's but for what's gone
        p->fillRect(msgRect, QColor(c.dnd.red(), c.dnd.green(), c.dnd.blue(), 28));
        p->fillRect(QRect(msgRect.left(), msgRect.top(), 2, msgRect.height()), c.dnd.darker(130));
    } else if (mentionsMe) {
        p->fillRect(msgRect, c.mentionRowBg);
        p->fillRect(QRect(msgRect.left(), msgRect.top(), 2, msgRect.height()), c.mentionBar);
    } else if (hover) {
        p->fillRect(msgRect, c.chatHover);
    }

    const QFont font = theme::chatFont();
    QFont bold = font;
    bold.setBold(true);
    const QFontMetrics fm(font);

    if (L.group) {
        if (!L.replyRect.isNull()) {
            const QRect rr = L.replyRect.translated(o);
            // the original if it's loaded, else the copy discord sent along with the reply
            const Message *orig = st->message(m.channelId, m.replyTo);
            const Snowflake origAuthor = orig ? orig->authorId : m.replyAuthorId;
            const QString who = origAuthor ? st->nameIn(guildId, origAuthor) : QStringLiteral("unknown");
            QString preview = orig ? orig->content
                              : origAuthor ? m.replyContent
                                           : QStringLiteral("original message was deleted");
            preview = plainEmoji(preview.replace(QLatin1Char('\n'), QLatin1Char(' ')));

            p->setFont(theme::smallFont());
            const QFontMetrics sfm(theme::smallFont());
            p->setPen(c.textMuted);
            const QString arrow = QStringLiteral("↳ ");
            p->drawText(rr, Qt::AlignLeft | Qt::AlignVCenter, arrow);
            int x = rr.left() + sfm.horizontalAdvance(arrow);
            QFont sb = theme::smallFont();
            sb.setBold(true);
            p->setFont(sb);
            const QColor oc = origAuthor && pref(Prefs::RoleColors) ? st->colorIn(guildId, origAuthor) : QColor();
            p->setPen(oc.isValid() ? oc : c.textDim);
            p->drawText(QRect(x, rr.top(), rr.right() - x, rr.height()), Qt::AlignLeft | Qt::AlignVCenter, who);
            x += QFontMetrics(sb).horizontalAdvance(who) + 5;
            p->setFont(theme::smallFont());
            p->setPen(c.textDim);
            p->drawText(QRect(x, rr.top(), rr.right() - x, rr.height()), Qt::AlignLeft | Qt::AlignVCenter,
                        sfm.elidedText(preview, Qt::ElideRight, rr.right() - x));
        }

        if (!L.avatarRect.isNull())
            p->drawPixmap(L.avatarRect.translated(o), avatars::user(*st, m.authorId, Avatar, p->device()->devicePixelRatio()));

        const QRect hr = L.headerRect.translated(o);
        const QString name = st->nameIn(guildId, m.authorId);
        const QColor nc = pref(Prefs::RoleColors) ? st->colorIn(guildId, m.authorId) : QColor();
        p->setFont(bold);
        p->setPen(nc.isValid() ? nc : c.textBright);
        p->drawText(hr, Qt::AlignLeft | Qt::AlignVCenter, name);

        p->setFont(theme::smallFont());
        p->setPen(c.textMuted);
        p->drawText(hr, Qt::AlignRight | Qt::AlignVCenter, timeText(m.timestamp));
    } else if (hover) {
        // continued lines show their time in the gutter on hover, irc style
        p->setFont(theme::smallFont());
        p->setPen(c.textMuted);
        const QRect gutter(r.left(), L.bodyRect.translated(o).top(), textLeft() - 4, fm.height());
        // the gutter fits the time, not the seconds
        const QString t = timeText(m.timestamp);
        p->drawText(gutter, Qt::AlignRight | Qt::AlignVCenter,
                    pref(Prefs::ShowSeconds) ? QFontMetrics(theme::smallFont()).elidedText(t, Qt::ElideLeft, gutter.width()) : t);
    }

    if (L.body) {
        const QRect br = L.bodyRect.translated(o);
        p->save();
        p->translate(br.topLeft());
        QAbstractTextDocumentLayout::PaintContext ctx;
        ctx.palette.setColor(QPalette::Text, c.text);
        const int row = index.row();
        if (selection.fromRow >= 0 && row >= selection.fromRow && row <= selection.toRow) {
            const int end = L.body->characterCount() - 1;
            const int a = qBound(0, row == selection.fromRow ? selection.fromPos : 0, end);
            const int b = qBound(0, row == selection.toRow ? selection.toPos : end, end);
            if (b > a) {
                QAbstractTextDocumentLayout::Selection sel;
                sel.cursor = QTextCursor(L.body);
                sel.cursor.setPosition(a);
                sel.cursor.setPosition(b, QTextCursor::KeepAnchor);
                sel.format.setBackground(c.highlight);
                sel.format.setForeground(c.highlightText);
                ctx.selections << sel;
            }
        }
        L.body->documentLayout()->draw(p, ctx);
        p->restore();
    }

    const qreal dpr = p->device()->devicePixelRatio();
    if (m.poll && L.poll.isValid()) {
        const Poll &poll = *m.poll;
        const QRect pr = L.poll.translated(o);
        p->fillRect(pr, c.embedBg);
        p->setPen(c.border);
        p->drawRect(pr.adjusted(0, 0, -1, -1));
        QFont bold = font;
        bold.setBold(true);
        p->setFont(bold);
        p->setPen(c.textBright);
        p->drawText(QRect(pr.left() + 8, pr.top() + 6, pr.width() - 16, fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    fm.elidedText(poll.question, Qt::ElideRight, pr.width() - 16));
        const int total = poll.total();
        const bool voted = std::any_of(poll.answers.cbegin(), poll.answers.cend(), [](const Poll::Answer &a) { return a.me; });
        // results show once we've voted, or once it's over
        const bool showCounts = voted || !poll.open();
        for (int i = 0; i < L.pollAnswers.size() && i < poll.answers.size(); ++i) {
            const Poll::Answer &a = poll.answers.at(i);
            const QRect ar = L.pollAnswers.at(i).translated(o);
            p->fillRect(ar, c.chatBg);
            if (showCounts && total > 0) {
                QColor fill = a.me ? c.link : c.textMuted;
                fill.setAlpha(a.me ? 90 : 60);
                p->fillRect(QRect(ar.left(), ar.top(), ar.width() * a.count / total, ar.height()), fill);
            }
            p->setPen(a.me ? c.link : c.border);
            p->drawRect(ar.adjusted(0, 0, -1, -1));
            const QString right = showCounts ? QStringLiteral("%1  %2%").arg(a.count).arg(total ? qRound(100.0 * a.count / total) : 0) : QString();
            const int rightW = QFontMetrics(theme::smallFont()).horizontalAdvance(right) + 8;
            p->setFont(font);
            p->setPen(c.text);
            const QString label = (a.me ? QStringLiteral("\u2713 ") : QString()) + (a.emoji.isEmpty() ? QString() : a.emoji + QLatin1Char(' ')) + a.text;
            p->drawText(ar.adjusted(8, 0, -rightW, 0), Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(label, Qt::ElideRight, ar.width() - 16 - rightW));
            p->setFont(theme::smallFont());
            p->setPen(c.textDim);
            p->drawText(ar.adjusted(0, 0, -8, 0), Qt::AlignRight | Qt::AlignVCenter, right);
        }
        QString footer = total == 1 ? tr("1 vote") : tr("%1 votes").arg(total);
        if (!poll.open())
            footer += tr(", final results");
        else if (poll.expiry.isValid()) {
            const qint64 secs = QDateTime::currentDateTimeUtc().secsTo(poll.expiry);
            const auto left = [](qint64 n, const QString &one, const QString &many) { return n == 1 ? one : many.arg(n); };
            footer += secs >= 86400 ? left(secs / 86400, tr(", 1 day left"), tr(", %1 days left"))
                      : secs >= 3600 ? left(secs / 3600, tr(", 1 hour left"), tr(", %1 hours left"))
                                     : left(qMax<qint64>(1, secs / 60), tr(", 1 minute left"), tr(", %1 minutes left"));
        }
        if (poll.open())
            footer += poll.multi ? tr(". Click answers to pick any number") : tr(". Click an answer to vote");
        p->setFont(theme::smallFont());
        p->setPen(c.textMuted);
        const int fh = QFontMetrics(theme::smallFont()).height();
        p->drawText(QRect(pr.left() + 8, pr.bottom() - fh - 4, pr.width() - 16, fh), Qt::AlignLeft | Qt::AlignVCenter, footer);
    }
    for (int i = 0; i < L.attachments.size(); ++i) {
        const Attachment &a = m.attachments.at(i);
        const QRect ar = L.attachments.at(i).translated(o);
        if (isImage(a) || isVideo(a)) {
            QPixmap pm;
            if (!isSpoiler(a))
                if (ImageCache *images = avatars::imageCache())
                    pm = images->get(thumbUrl(a, ar.size(), dpr), ar.size(), dpr);
            if (!pm.isNull()) {
                p->drawPixmap(ar, pm);
                if (isVideo(a))
                    paintMediaBadge(p, ar, true, false);
                continue;
            }
            // still loading, or hidden: a box the size it'll be
            p->fillRect(ar, isSpoiler(a) ? c.sectionBg : c.embedBg);
            p->setPen(c.border);
            p->drawRect(ar.adjusted(0, 0, -1, -1));
            if (isSpoiler(a)) {
                p->setFont(theme::smallFont());
                p->setPen(c.textDim);
                p->drawText(ar, Qt::AlignCenter, tr("Spoiler, click to open"));
            }
            continue;
        }
        if (isAudio(a)) {
            p->fillRect(ar, c.embedBg);
            p->setPen(c.border);
            p->drawRect(ar.adjusted(0, 0, -1, -1));
            ClipPlayer *player = ClipPlayer::instance();
            const bool playing = player->isPlaying(a.url);
            const qint64 at = player->position(a.url);
            const qint64 length = qint64(a.durationSecs * 1000);
            // the button: a triangle, or two bars while it plays
            const QRect button(ar.left() + 6, ar.center().y() - 10, 20, 20);
            p->save();
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(Qt::NoPen);
            p->setBrush(c.link);
            p->drawEllipse(button);
            p->setBrush(c.chatBg);
            if (playing) {
                p->drawRect(QRectF(button.center().x() - 4.5, button.top() + 6, 3, 8));
                p->drawRect(QRectF(button.center().x() + 1.5, button.top() + 6, 3, 8));
            } else {
                const QPointF tri[3] = { QPointF(button.left() + 8, button.top() + 5), QPointF(button.left() + 8, button.bottom() - 4),
                                         QPointF(button.right() - 4, button.center().y() + 0.5) };
                p->drawPolygon(tri, 3);
            }
            p->restore();
            // the waveform (a voice message's), or a plain bar for any other sound
            const QRect wave = ar.adjusted(AudioHeight, 8, -60, -8);
            const double done = length > 0 ? std::clamp(double(at) / double(length), 0.0, 1.0) : 0.0;
            if (!a.waveform.isEmpty()) {
                const int bars = qMax(1, wave.width() / 3);
                for (int b = 0; b < bars; ++b) {
                    const int sample = quint8(a.waveform.at(qMin<qsizetype>(a.waveform.size() - 1, qsizetype(b) * a.waveform.size() / bars)));
                    const int h = qMax(2, sample * wave.height() / 255);
                    const QColor col = double(b) / bars < done ? c.link : c.textMuted;
                    p->fillRect(QRect(wave.left() + b * 3, wave.center().y() - h / 2, 2, h), col);
                }
            } else {
                p->fillRect(QRect(wave.left(), wave.center().y() - 1, wave.width(), 3), c.textMuted);
                p->fillRect(QRect(wave.left(), wave.center().y() - 1, int(wave.width() * done), 3), c.link);
            }
            p->setFont(theme::smallFont());
            p->setPen(c.textDim);
            p->drawText(ar.adjusted(0, 0, -6, 0), Qt::AlignRight | Qt::AlignVCenter,
                        length > 0 ? (at > 0 ? clock(at) + QStringLiteral(" / ") + clock(length) : clock(length)) : a.filename);
            continue;
        }
        p->fillRect(ar, c.embedBg);
        p->setPen(c.border);
        p->drawRect(ar.adjusted(0, 0, -1, -1));
        const QRect inner = ar.adjusted(6, 0, -6, 0);
        const QString size = sizeText(a.size);
        p->setFont(theme::smallFont());
        p->setPen(c.textMuted);
        p->drawText(inner, Qt::AlignRight | Qt::AlignVCenter, size);
        const int nameW = inner.width() - QFontMetrics(theme::smallFont()).horizontalAdvance(size) - 8;
        p->setFont(font);
        p->setPen(c.link);
        p->drawText(inner, Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(a.filename, Qt::ElideMiddle, nameW));
    }

    for (int i = 0; i < L.stickers.size(); ++i) {
        const Sticker &s = m.stickers.at(i);
        const QRect sr = L.stickers.at(i).translated(o);
        QPixmap pm;
        if (pref(Prefs::ShowImages)) {
            // the cdn makes them 160 or 320, gifs move like animated emoji do
            const int px = dpr > 1 ? 320 : 160;
            const bool gif = s.format == 4;
            const QString url = QStringLiteral("https://media.discordapp.net/stickers/%1.%2?size=%3").arg(s.id).arg(gif ? "gif" : "png").arg(px);
            if (gif && Animations::enabled())
                pm = Animations::instance().frame(url, sr.width(), dpr);
            if (pm.isNull())
                if (ImageCache *images = avatars::imageCache())
                    pm = images->get(url, sr.size(), dpr);
        }
        if (!pm.isNull()) {
            // keep its shape inside the square
            const QSize fit = pm.deviceIndependentSize().toSize().scaled(sr.size(), Qt::KeepAspectRatio);
            p->drawPixmap(QRect(sr.topLeft() + QPoint((sr.width() - fit.width()) / 2, (sr.height() - fit.height()) / 2), fit), pm);
            continue;
        }
        p->fillRect(sr, c.embedBg);
        p->setPen(c.border);
        p->drawRect(sr.adjusted(0, 0, -1, -1));
        p->setFont(theme::smallFont());
        p->setPen(c.textDim);
        p->drawText(sr.adjusted(6, 0, -6, 0), pref(Prefs::ShowImages) ? Qt::AlignCenter | Qt::TextWordWrap : Qt::AlignLeft | Qt::AlignVCenter,
                    tr("Sticker: %1").arg(s.name));
    }

    for (int i = 0; i < L.embeds.size(); ++i) {
        const Embed &e = m.embeds.at(i);
        const EmbedLayout &el = L.embeds.at(i);
        const QRect er = el.rect.translated(o);
        const bool video = e.type == QLatin1String("video") || !e.video.isNull();
        const bool gif = e.type == QLatin1String("gifv");
        // a picture from the preview, through the proxy at the size it's shown
        const auto picture = [&](const EmbedMedia &media, const QRect &at) {
            ImageCache *images = avatars::imageCache();
            const QPixmap pm = images ? images->get(sizedUrl(media.proxyUrl, media.url, at.size(), dpr), at.size(), dpr) : QPixmap();
            if (pm.isNull()) {
                p->fillRect(at, c.sectionBg);
                return;
            }
            p->drawPixmap(at, pm);
        };
        if (e.mediaOnly()) {
            if (el.bare) {
                picture(bigMedia(e), er);
                paintMediaBadge(p, er, video && !gif, gif);
            } else {
                p->fillRect(er, c.embedBg);
                p->setPen(c.border);
                p->drawRect(er.adjusted(0, 0, -1, -1));
                p->setFont(font);
                p->setPen(c.link);
                p->drawText(er.adjusted(6, 0, -6, 0), Qt::AlignLeft | Qt::AlignVCenter,
                            fm.elidedText(e.url.isEmpty() ? bigMedia(e).url : e.url, Qt::ElideMiddle, er.width() - 12));
            }
            continue;
        }
        p->fillRect(er, c.embedBg);
        p->fillRect(QRect(er.left(), er.top(), 3, er.height()), e.color.isValid() ? e.color : c.sectionBg);
        if (!el.media.isNull()) {
            picture(bigMedia(e), el.media.translated(o));
            paintMediaBadge(p, el.media.translated(o), video && !gif, gif);
        }
        if (!el.thumb.isNull())
            picture(e.thumbnail, el.thumb.translated(o));

        int x = er.left() + 3 + EmbedPad;
        int y = er.top() + EmbedPad;
        const int w = el.textW;
        if (!e.provider.isEmpty()) {
            const QFontMetrics sfm(theme::smallFont());
            p->setFont(theme::smallFont());
            p->setPen(c.textDim);
            p->drawText(QRect(x, y, w, sfm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                        sfm.elidedText(e.provider, Qt::ElideRight, w));
            y += sfm.height() + 1;
        }
        if (!e.title.isEmpty()) {
            p->setFont(bold);
            p->setPen(e.url.isEmpty() ? c.textBright : c.link);
            p->drawText(QRect(x, y, w, fm.height()), Qt::AlignLeft | Qt::AlignVCenter,
                        QFontMetrics(bold).elidedText(e.title, Qt::ElideRight, w));
            y += fm.height() + 1;
        }
        if (el.desc) {
            p->save();
            p->translate(x, y);
            QAbstractTextDocumentLayout::PaintContext ctx;
            el.desc->documentLayout()->draw(p, ctx);
            p->restore();
        }
    }

    // buttons in discord's colours (the style says which), selects as a box with an arrow
    for (int r = 0; r < L.components.size() && r < m.components.size(); ++r)
        for (int i = 0; i < L.components.at(r).size() && i < m.components.at(r).size(); ++i) {
            const Component &comp = m.components.at(r).at(i);
            const QRect br = L.components.at(r).at(i).translated(o);
            if (comp.type == 2) {
                static const QColor styles[] = { QColor(0x58, 0x65, 0xf2), QColor(0x4e, 0x50, 0x58), QColor(0x24, 0x80, 0x46), QColor(0xda, 0x37, 0x3c),
                                                 QColor(0x4e, 0x50, 0x58) };
                QColor bg = comp.style >= 1 && comp.style <= 5 ? styles[comp.style - 1] : styles[1];
                if (comp.disabled)
                    bg = bg.darker(160);
                p->fillRect(br, bg);
                p->setPen(comp.disabled ? QColor(0x99, 0x99, 0x99) : Qt::white);
                p->setFont(font);
                const QString text = (comp.emoji.isEmpty() ? QString() : comp.emoji + QLatin1Char(' ')) + comp.label;
                p->drawText(br.adjusted(0, 0, comp.style == 5 ? -12 : 0, 0), Qt::AlignCenter, text);
                if (comp.style == 5)
                    p->drawText(br.adjusted(0, 0, -6, 0), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("\u2197"));
            } else {
                p->fillRect(br, c.embedBg);
                p->setPen(c.border);
                p->drawRect(br.adjusted(0, 0, -1, -1));
                p->setFont(font);
                p->setPen(comp.disabled ? c.textMuted : c.textDim);
                const QString shown = comp.label.isEmpty() ? tr("Make a selection") : comp.label;
                p->drawText(br.adjusted(8, 0, -20, 0), Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(shown, Qt::ElideRight, br.width() - 28));
                p->drawText(br.adjusted(0, 0, -8, 0), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("\u25be"));
            }
        }

    p->setFont(font);
    for (int i = 0; i < L.reactions.size(); ++i) {
        const Reaction &rc = m.reactions.at(i);
        const QRect rr = L.reactions.at(i).translated(o);
        p->fillRect(rr, rc.me || rc.meBurst ? c.mentionBg : c.embedBg);
        p->setPen(rc.me ? c.link : c.sectionBg);
        p->drawRect(rr.adjusted(0, 0, -1, -1));
        // super reactions: their colour around it, and a spark in the corner
        if (rc.burst > 0) {
            const QColor glow = rc.burstColor.isValid() ? rc.burstColor : QColor(0xf0, 0xb2, 0x32);
            p->setPen(QPen(glow, 1));
            p->drawRect(rr.adjusted(1, 1, -2, -2));
            p->fillRect(QRect(rr.right() - 4, rr.top() + 1, 3, 3), glow);
        }
        p->setPen(c.text);
        const QString count = QLatin1Char(' ') + QString::number(rc.count);
        if (!emojiImage(rc)) {
            p->drawText(rr, Qt::AlignCenter, rc.emoji + count);
            continue;
        }
        const QRect img(rr.left() + 5, rr.top() + (rr.height() - ReactionEmoji) / 2, ReactionEmoji, ReactionEmoji);
        const QPixmap pm = avatars::emoji(rc.emojiId, ReactionEmoji, dpr, rc.animated);
        if (!pm.isNull())
            p->drawPixmap(img, pm);
        p->drawText(QRect(img.right() + 1, rr.top(), rr.right() - img.right(), rr.height()), Qt::AlignLeft | Qt::AlignVCenter, count);
    }

    if (!L.thread.isNull()) {
        const QRect box = L.thread.translated(o);
        p->fillRect(box, c.embedBg);
        p->setPen(c.border);
        p->drawRect(box.adjusted(0, 0, -1, -1));
        p->drawPixmap(box.left() + 6, box.center().y() - 6, icons::pixmap(QStringLiteral("thread"), 12, c.textDim));
        // how many messages on the right, the name gets the rest
        const Channel *t = st->channel(m.threadId);
        const QString countText = m.threadCount == 1 ? tr("1 message")
                                  : m.threadCount  ? tr("%1 messages").arg(m.threadCount)
                                                   : tr("Open thread");
        const QFontMetrics sfm(theme::smallFont());
        const int countW = sfm.horizontalAdvance(countText);
        p->setFont(theme::smallFont());
        p->setPen(c.textMuted);
        p->drawText(QRect(box.right() - 6 - countW, box.top(), countW, box.height()), Qt::AlignRight | Qt::AlignVCenter, countText);
        const QString name = t ? t->name : m.threadName;
        const int x = box.left() + 24;
        const int w = box.right() - 12 - countW - x;
        p->setFont(bold);
        p->setPen(c.link);
        p->drawText(QRect(x, box.top(), w, box.height()), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(bold).elidedText(name, Qt::ElideRight, w));
    }

    p->restore();
}

// ---- view ----

MessageView::MessageView(const Store *store, QWidget *parent)
    : QListView(parent)
{
    // any display preference changes how every message looks
    connect(&Prefs::instance(), &Prefs::changed, this, [this] { refresh(); });
    model = new MessageModel(store, this);
    if (ClipPlayer *player = ClipPlayer::instance())
        connect(player, &ClipPlayer::changed, viewport(), qOverload<>(&QWidget::update));
    delegate = new MessageDelegate(model, this);
    setModel(model);
    setItemDelegate(delegate);

    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    verticalScrollBar()->setSingleStep(16);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // selecting is ours, across messages' text
    setSelectionMode(QAbstractItemView::NoSelection);
    setAutoScroll(false);
    dragScroll = new QTimer(this);
    dragScroll->setInterval(30);
    connect(dragScroll, &QTimer::timeout, this, [this] {
        const QPoint p = viewport()->mapFromGlobal(QCursor::pos());
        const int h = viewport()->height();
        const int over = p.y() < 0 ? p.y() : p.y() >= h ? p.y() - h + 1 : 0;
        if (!selecting || !over) {
            dragScroll->stop();
            return;
        }
        // faster the further out
        QScrollBar *bar = verticalScrollBar();
        bar->setValue(bar->value() + qBound(-60, over, 60) / 2 + (over < 0 ? -2 : 2));
        selHead = selEndAt(p);
        updateSelection();
    });
    connect(model, &QAbstractItemModel::rowsInserted, this, &MessageView::updateSelection);
    connect(model, &QAbstractItemModel::rowsRemoved, this, &MessageView::updateSelection);
    connect(model, &QAbstractItemModel::modelReset, this, &MessageView::updateSelection);
    setResizeMode(QListView::Adjust);
    setUniformItemSizes(false);
    setMouseTracking(true);
    setFrameShape(QFrame::NoFrame);
    viewport()->setAttribute(Qt::WA_Hover);
    setStyleSheet(QStringLiteral("QListView { background: %1; }").arg(theme::colors().chatBg.name()));
    if (ImageCache *images = avatars::imageCache())
        connect(images, &ImageCache::loaded, viewport(), qOverload<>(&QWidget::update));

    // animated emoji in the text and reactions
    connect(&Animations::instance(), &Animations::tick, viewport(), qOverload<>(&QWidget::update));
    loadMoreBtn = new QToolButton(viewport());
    loadMoreBtn->setFont(theme::smallFont());
    loadMoreBtn->setCursor(Qt::PointingHandCursor);
    const auto &c = theme::colors();
    loadMoreBtn->setStyleSheet(QStringLiteral("QToolButton { background: %1; border: 1px solid %2; padding: 2px 12px; color: %3; }"
                                              "QToolButton:hover { background: %4; color: %5; }"
                                              "QToolButton:disabled { color: %6; }")
                                   .arg(c.embedBg.name(), c.border.name(), c.text.name(), c.chatHover.name(),
                                        c.textBright.name(), c.textMuted.name()));
    loadMoreBtn->hide();
    setLoadingOlder(false);
    connect(loadMoreBtn, &QToolButton::clicked, this, [this] {
        if (loadingOlder)
            return;
        setLoadingOlder(true);
        emit olderWanted();
    });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, &MessageView::placeLoadMore);

    presentBtn = new QToolButton(viewport());
    presentBtn->setFont(theme::smallFont());
    presentBtn->setCursor(Qt::PointingHandCursor);
    presentBtn->setText(tr("You're viewing older messages. Jump to Present"));
    presentBtn->setStyleSheet(QStringLiteral("QToolButton { background: %1; border: 1px solid %2; padding: 3px 12px; color: %3; }"
                                             "QToolButton:hover { background: %4; }")
                                  .arg(c.highlight.darker(200).name(), c.link.name(), c.textBright.name(), c.highlight.darker(160).name()));
    presentBtn->hide();
    connect(presentBtn, &QToolButton::clicked, this, &MessageView::presentWanted);
}

void MessageView::setLoadingOlder(bool on)
{
    loadingOlder = on;
    loadMoreBtn->setText(on ? tr("Loading...") : tr("Load more messages"));
    loadMoreBtn->setEnabled(!on);
    loadMoreBtn->adjustSize();
    placeLoadMore();
}

void MessageView::placePresent()
{
    const bool show = model->channelId() && model->store()->detached.contains(model->channelId());
    presentBtn->setVisible(show);
    if (show) {
        presentBtn->adjustSize();
        presentBtn->move((viewport()->width() - presentBtn->width()) / 2, viewport()->height() - presentBtn->height() - 8);
        presentBtn->raise();
    }
}

void MessageView::setUnreadMarker(Snowflake lastRead)
{
    if (delegate->unreadAfter == lastRead)
        return;
    delegate->unreadAfter = lastRead;
    doItemsLayout();
    viewport()->update();
}

void MessageView::scrollToMessage(Snowflake id)
{
    for (int row = 0; row < model->rowCount(); ++row) {
        if (model->at(row).id != id)
            continue;
        doItemsLayout();
        scrollTo(model->index(row), QAbstractItemView::PositionAtCenter);
        delegate->highlighted = id;
        viewport()->update();
        placeLoadMore();
        placePresent();
        // fades back to normal after a moment, unless another jump took over
        QTimer::singleShot(2500, this, [this, id] {
            if (delegate->highlighted == id) {
                delegate->highlighted = 0;
                viewport()->update();
            }
        });
        return;
    }
}

void MessageView::placeLoadMore()
{
    if (!hasMoreHistory(model->store(), model->channelId()) || model->rowCount() == 0) {
        loadMoreBtn->hide();
        return;
    }
    // first row's top is where the reserved space is, even when scrolled away
    const QRect first = visualRect(model->index(0));
    const int y = first.top() + (LoadMoreSpace - loadMoreBtn->height()) / 2;
    loadMoreBtn->move((viewport()->width() - loadMoreBtn->width()) / 2, y);
    loadMoreBtn->setVisible(y + loadMoreBtn->height() > 0);
}

void MessageView::olderLoaded()
{
    // the same distance from the bottom is the same messages on screen
    QScrollBar *bar = verticalScrollBar();
    const int fromBottom = bar->maximum() - bar->value();
    model->reload();
    doItemsLayout();
    bar->setValue(bar->maximum() - fromBottom);
    viewport()->update();
    setLoadingOlder(false);
}

void MessageView::setChannel(Snowflake channelId)
{
    delegate->clearCache();
    model->setChannel(channelId);
    doItemsLayout();
    scrollToBottom();
    // a page still coming for the channel we left answers to that one, not this
    setLoadingOlder(false);
    delegate->highlighted = 0;
    delegate->unreadAfter = 0;
    delegate->revealed.clear();
    delegate->shownBlocked.clear();
    clearSelection();
    placePresent();
}

void MessageView::reload()
{
    delegate->clearCache();
    model->reload();
    doItemsLayout();
    scrollToBottom();
    placeLoadMore();
    placePresent();
}

bool MessageView::atBottom() const
{
    return verticalScrollBar()->value() >= verticalScrollBar()->maximum() - 4;
}

void MessageView::settle(bool stickToBottom)
{
    // row heights depend on grouping, which a neighbour's change can flip
    doItemsLayout();
    if (stickToBottom)
        scrollToBottom();
    viewport()->update();
    placeLoadMore();
    placePresent();
}

void MessageView::refresh()
{
    const bool bottom = atBottom();
    delegate->clearCache();
    settle(bottom);
}

void MessageView::messageAdded(Snowflake id)
{
    const Message *m = model->store()->message(model->channelId(), id);
    if (!m)
        return;
    // our own new message always brings the view down to it
    const bool bottom = atBottom() || m->pending;
    model->insertMessage(*m);
    settle(bottom);
}

void MessageView::messageChanged(Snowflake id)
{
    const Message *m = model->store()->message(model->channelId(), id);
    if (!m)
        return;
    const bool bottom = atBottom();
    delegate->forget(id);
    model->updateMessage(*m);
    settle(bottom);
}

void MessageView::messageRemoved(Snowflake id)
{
    const bool bottom = atBottom();
    delegate->forget(id);
    model->removeMessage(id);
    settle(bottom);
}

void MessageView::contextMenuEvent(QContextMenuEvent *e)
{
    const QModelIndex index = indexAt(e->pos());
    if (index.isValid())
        emit messageMenuRequested(model->at(index.row()).id, e->globalPos());
}

QString MessageView::urlAt(const QPoint &viewportPos) const
{
    const QModelIndex index = indexAt(viewportPos);
    if (!index.isValid())
        return {};
    const QRect r = visualRect(index);
    return delegate->urlAt(index.row(), r.width(), viewportPos - r.topLeft());
}

std::pair<Snowflake, int> MessageView::reactionAt(const QPoint &viewportPos) const
{
    const QModelIndex index = indexAt(viewportPos);
    if (!index.isValid())
        return { 0, -1 };
    const QRect r = visualRect(index);
    const int i = delegate->reactionAt(index.row(), r.width(), viewportPos - r.topLeft());
    return { i >= 0 ? model->at(index.row()).id : 0, i };
}

Snowflake MessageView::authorAt(const QPoint &viewportPos) const
{
    const QModelIndex index = indexAt(viewportPos);
    if (!index.isValid())
        return 0;
    const QRect r = visualRect(index);
    return delegate->authorAt(index.row(), r.width(), viewportPos - r.topLeft());
}

std::pair<Snowflake, int> MessageView::spoilerAt(const QPoint &viewportPos) const
{
    const QModelIndex index = indexAt(viewportPos);
    if (!index.isValid())
        return { 0, -1 };
    const QRect r = visualRect(index);
    const int n = delegate->spoilerAt(index.row(), r.width(), viewportPos - r.topLeft());
    return { n >= 0 ? model->at(index.row()).id : 0, n };
}

Snowflake MessageView::replyAt(const QPoint &viewportPos) const
{
    const QModelIndex index = indexAt(viewportPos);
    if (!index.isValid())
        return 0;
    const QRect r = visualRect(index);
    return delegate->replyAt(index.row(), r.width(), viewportPos - r.topLeft());
}

Snowflake MessageView::threadAt(const QPoint &viewportPos) const
{
    const QModelIndex index = indexAt(viewportPos);
    if (!index.isValid())
        return 0;
    const QRect r = visualRect(index);
    return delegate->threadAt(index.row(), r.width(), viewportPos - r.topLeft());
}

void MessageView::mouseMoveEvent(QMouseEvent *e)
{
    const QPoint pos = e->position().toPoint();
    if (dragArmed && (e->buttons() & Qt::LeftButton)) {
        if (!selecting && (pos - pressPos).manhattanLength() >= QApplication::startDragDistance()) {
            // a drag, not a click: nothing that was pressed fires
            selecting = true;
            selAnchor = pressedAt;
            pressedUrl.clear();
            pressedReaction = { 0, -1 };
            pressedThread = pressedAuthor = pressedReply = 0;
            pressedSpoiler = { 0, -1 };
            pressedImage = { 0, -1 };
            setFocus();
        }
        if (selecting) {
            selHead = selEndAt(pos);
            updateSelection();
            viewport()->setCursor(Qt::IBeamCursor);
            if ((pos.y() < 0 || pos.y() >= viewport()->height()) && !dragScroll->isActive())
                dragScroll->start();
            return;
        }
    }
    const QString url = urlAt(pos);
    const auto [msgId, reaction] = reactionAt(pos);
    const Snowflake thread = threadAt(pos);
    QString tip = thread ? tr("Open the thread, middle click for a new tab") : url;
    const Message *m = reaction >= 0 ? model->store()->message(model->channelId(), msgId) : nullptr;
    if (m && reaction < m->reactions.size()) {
        const Reaction &r = m->reactions.at(reaction);
        tip = r.me ? tr("%1, click to remove yours").arg(r.emoji) : tr("%1, click to add yours").arg(r.emoji);
        if (r.burst > 0)
            tip += r.burst == 1 ? tr(" (1 super reaction)") : tr(" (%1 super reactions)").arg(r.burst);
    }
    const Snowflake author = authorAt(pos);
    const Snowflake reply = replyAt(pos);
    if (reply)
        tip = tr("Go to the message this answers");
    bool spoiler = spoilerAt(pos).second >= 0;
    if (spoiler)
        tip = tr("Spoiler, click to show");
    if (const QModelIndex index = indexAt(pos); index.isValid()) {
        const QRect r = visualRect(index);
        if (const QString sticker = delegate->stickerAt(index.row(), r.width(), pos - r.topLeft()); !sticker.isEmpty())
            tip = tr("Sticker: %1").arg(sticker);
        if (delegate->blockedAt(index.row(), r.width(), pos - r.topLeft())) {
            tip = tr("From someone you blocked, click to show");
            spoiler = true;
        }
    }
    viewport()->setCursor(url.isEmpty() && reaction < 0 && !thread && !author && !reply && !spoiler ? Qt::ArrowCursor
                                                                                                      : Qt::PointingHandCursor);
    viewport()->setToolTip(tip);
    QListView::mouseMoveEvent(e);
}

MessageView::SelEnd MessageView::selEndAt(const QPoint &p) const
{
    const int rows = model->rowCount();
    if (!rows)
        return {};
    const QPoint clamped(qBound(0, p.x(), viewport()->width() - 1), qBound(0, p.y(), viewport()->height() - 1));
    QModelIndex index = indexAt(clamped);
    if (!index.isValid()) {
        // the empty space below the newest, or above the oldest in a short channel
        const QModelIndex last = model->index(rows - 1);
        index = clamped.y() >= visualRect(last).top() ? last : model->index(0);
    }
    const QRect r = visualRect(index);
    return { model->at(index.row()).id, qMax(0, delegate->textPosAt(index.row(), r.width(), p - r.topLeft())) };
}

void MessageView::updateSelection()
{
    MessageDelegate::Selection s;
    int a = selAnchor.id ? model->rowOf(selAnchor.id) : -1;
    int b = selHead.id ? model->rowOf(selHead.id) : -1;
    if (a >= 0 && b >= 0) {
        int ap = selAnchor.pos;
        int bp = selHead.pos;
        if (a > b || (a == b && ap > bp)) {
            std::swap(a, b);
            std::swap(ap, bp);
        }
        if (a != b || ap != bp)
            s = { a, ap, b, bp };
    } else {
        // one end's message went away
        selAnchor = selHead = {};
    }
    delegate->selection = s;
    viewport()->update();
}

bool MessageView::hasSelection() const
{
    return delegate->selection.fromRow >= 0;
}

void MessageView::clearSelection()
{
    selAnchor = selHead = {};
    selecting = false;
    dragScroll->stop();
    updateSelection();
}

QString MessageView::selectedText() const
{
    const MessageDelegate::Selection s = delegate->selection;
    if (s.fromRow < 0)
        return {};
    const int w = viewport()->width();
    if (s.fromRow == s.toRow)
        return delegate->textOf(s.fromRow, w, s.fromPos, s.toPos);
    // across messages: who said each, irc style, and their files' links too
    const Store *st = model->store();
    const Channel *ch = st->channel(model->channelId());
    QStringList lines;
    for (int row = s.fromRow; row <= s.toRow; ++row) {
        if (delegate->blockedHidden(row))
            continue;
        const Message &m = model->at(row);
        const int to = row == s.toRow ? s.toPos : INT_MAX;
        QString text = delegate->textOf(row, w, row == s.fromRow ? s.fromPos : 0, to);
        const int end = delegate->textEnd(row, w);
        if (row < s.toRow || end < 0 || to >= end)
            for (const Attachment &a : m.attachments)
                text += (text.isEmpty() ? QString() : QStringLiteral(" ")) + a.url;
        lines << QStringLiteral("[%1] %2: %3").arg(timeText(m.timestamp), st->nameIn(ch ? ch->guildId : 0, m.authorId), text);
    }
    return lines.join(QLatin1Char('\n'));
}

void MessageView::copySelection() const
{
    const QString text = selectedText();
    if (!text.isEmpty())
        QGuiApplication::clipboard()->setText(text);
}

void MessageView::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton) {
        QListView::mouseDoubleClickEvent(e);
        return;
    }
    const QModelIndex index = indexAt(e->position().toPoint());
    if (!index.isValid())
        return;
    const QRect r = visualRect(index);
    const auto [from, to] = delegate->wordAt(index.row(), r.width(), e->position().toPoint() - r.topLeft());
    if (from < 0)
        return;
    const Snowflake id = model->at(index.row()).id;
    selAnchor = { id, from };
    selHead = { id, to };
    keepOnRelease = true;
    setFocus();
    updateSelection();
    if (QGuiApplication::clipboard()->supportsSelection())
        QGuiApplication::clipboard()->setText(selectedText(), QClipboard::Selection);
}

void MessageView::keyPressEvent(QKeyEvent *e)
{
    if (e->matches(QKeySequence::Copy)) {
        copySelection();
        return;
    }
    if (e->key() == Qt::Key_Escape && hasSelection()) {
        clearSelection();
        return;
    }
    // typing while the chat has focus goes to the message box, like ripcord
    const QString text = e->text();
    if (!text.isEmpty() && text.at(0).isPrint() && !(e->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
        emit textTyped(text);
        return;
    }
    QListView::keyPressEvent(e);
}

void MessageView::mousePressEvent(QMouseEvent *e)
{
    const bool left = e->button() == Qt::LeftButton;
    if (left && (e->modifiers() & Qt::AltModifier)) {
        if (const QModelIndex index = indexAt(e->position().toPoint()); index.isValid())
            emit markUnreadRequested(model->at(index.row()).id);
        return;
    }
    if (left) {
        // shift extends what's selected to here
        if ((e->modifiers() & Qt::ShiftModifier) && selAnchor.id) {
            selHead = selEndAt(e->position().toPoint());
            selecting = true;
            dragArmed = true;
            updateSelection();
            return;
        }
        pressPos = e->position().toPoint();
        pressedAt = selEndAt(pressPos);
        dragArmed = true;
    }
    pressedUrl = left ? urlAt(e->position().toPoint()) : QString();
    pressedReaction = left ? reactionAt(e->position().toPoint()) : std::pair<Snowflake, int> { 0, -1 };
    pressedThread = left || e->button() == Qt::MiddleButton ? threadAt(e->position().toPoint()) : 0;
    pressedAuthor = left ? authorAt(e->position().toPoint()) : 0;
    pressedReply = left ? replyAt(e->position().toPoint()) : 0;
    pressedSpoiler = left ? spoilerAt(e->position().toPoint()) : std::pair<Snowflake, int> { 0, -1 };
    pressedBlocked = 0;
    pressedImage = { 0, -1 };
    pressedAudio = { 0, -1 };
    pressedPoll = { 0, -1 };
    pressedComponentMsg = 0;
    pressedComponent = { -1, -1 };
    if (const QModelIndex index = indexAt(e->position().toPoint()); left && index.isValid()) {
        const QRect r = visualRect(index);
        if (const int answer = delegate->pollAnswerAt(index.row(), r.width(), e->position().toPoint() - r.topLeft()); answer >= 0)
            pressedPoll = { model->at(index.row()).id, answer };
        if (const auto comp = delegate->componentAt(index.row(), r.width(), e->position().toPoint() - r.topLeft()); comp.first >= 0) {
            pressedComponentMsg = model->at(index.row()).id;
            pressedComponent = comp;
        }
        if (const auto [clip, where] = delegate->audioAt(index.row(), r.width(), e->position().toPoint() - r.topLeft()); clip >= 0) {
            // sound plays on the press, like a button
            const Message &m = model->at(index.row());
            const QString url = m.attachments.at(clip).url;
            if (where < 0)
                ClipPlayer::instance()->toggle(url);
            else
                ClipPlayer::instance()->seek(url, where);
            pressedAudio = { m.id, clip };
            return;
        }
        if (pref(Prefs::OpenImagesInViewer))
            if (const int img = delegate->imageAt(index.row(), r.width(), e->position().toPoint() - r.topLeft()); img >= 0)
                pressedImage = { model->at(index.row()).id, img };
        if (delegate->blockedAt(index.row(), r.width(), e->position().toPoint() - r.topLeft()))
            pressedBlocked = model->at(index.row()).id;
    }
    QListView::mousePressEvent(e);
}

void MessageView::mouseReleaseEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton) {
        dragArmed = false;
        if (selecting) {
            selecting = false;
            dragScroll->stop();
            viewport()->unsetCursor();
            if (QGuiApplication::clipboard()->supportsSelection() && hasSelection())
                QGuiApplication::clipboard()->setText(selectedText(), QClipboard::Selection);
            return;
        }
        // a plain click drops what was selected, except the release of a double click
        if (!std::exchange(keepOnRelease, false) && hasSelection())
            clearSelection();
    }
    const QString url = std::exchange(pressedUrl, QString());
    const auto reaction = std::exchange(pressedReaction, { 0, -1 });
    const bool left = e->button() == Qt::LeftButton;
    const auto image = std::exchange(pressedImage, { 0, -1 });
    const auto pollPress = std::exchange(pressedPoll, { 0, -1 });
    const Snowflake compMsg = std::exchange(pressedComponentMsg, 0);
    const auto compPress = std::exchange(pressedComponent, { -1, -1 });
    if (left && compMsg) {
        const QModelIndex index = indexAt(e->position().toPoint());
        if (index.isValid() && model->at(index.row()).id == compMsg) {
            const QRect r = visualRect(index);
            if (delegate->componentAt(index.row(), r.width(), e->position().toPoint() - r.topLeft()) == compPress) {
                emit componentClicked(compMsg, compPress.first, compPress.second, e->globalPosition().toPoint());
                return;
            }
        }
    }
    if (left && pollPress.second >= 0) {
        const QModelIndex index = indexAt(e->position().toPoint());
        if (index.isValid() && model->at(index.row()).id == pollPress.first) {
            const QRect r = visualRect(index);
            if (delegate->pollAnswerAt(index.row(), r.width(), e->position().toPoint() - r.topLeft()) == pollPress.second) {
                emit pollAnswerClicked(pollPress.first, pollPress.second);
                return;
            }
        }
    }
    const auto imageNow = [&] {
        const QModelIndex index = indexAt(e->position().toPoint());
        if (!index.isValid())
            return std::pair<Snowflake, int> { 0, -1 };
        const QRect r = visualRect(index);
        return std::pair<Snowflake, int> { model->at(index.row()).id,
                                           delegate->imageAt(index.row(), r.width(), e->position().toPoint() - r.topLeft()) };
    };
    if (left && image.second >= 0 && imageNow() == image)
        emit imageClicked(image.first, image.second);
    else if (left && !url.isEmpty() && urlAt(e->position().toPoint()) == url) {
        // channel mentions and links to discord messages stay in here
        static const QRegularExpression discordLink(
            QStringLiteral("^https://(?:(?:ptb|canary)\\.)?discord(?:app)?\\.com/channels/(?:\\d+|@me)/(\\d+)(?:/(\\d+))?/?$"));
        const auto link = discordLink.match(url);
        if (url.startsWith(QLatin1String("channel:")))
            emit linkToChannel(url.mid(8).toULongLong(), 0);
        else if (link.hasMatch() && model->store()->channel(link.captured(1).toULongLong()))
            emit linkToChannel(link.captured(1).toULongLong(), link.captured(2).toULongLong());
        else
            QDesktopServices::openUrl(QUrl(url));
    }
    else if (left && reaction.second >= 0 && reactionAt(e->position().toPoint()) == reaction)
        emit reactionClicked(reaction.first, reaction.second);
    else if (const Snowflake thread = std::exchange(pressedThread, 0); thread && threadAt(e->position().toPoint()) == thread)
        emit threadClicked(thread, e->button() == Qt::MiddleButton);
    else if (const Snowflake author = std::exchange(pressedAuthor, 0); author && authorAt(e->position().toPoint()) == author)
        emit userClicked(author, e->globalPosition().toPoint() + QPoint(8, 8));
    else if (const Snowflake reply = std::exchange(pressedReply, 0); reply && replyAt(e->position().toPoint()) == reply)
        emit replyClicked(reply);
    else if (const auto spoiler = std::exchange(pressedSpoiler, { 0, -1 }); spoiler.second >= 0 && spoilerAt(e->position().toPoint()) == spoiler) {
        const Message *m = model->store()->message(model->channelId(), spoiler.first);
        delegate->reveal(spoiler.first, spoiler.second);
        if (m)
            model->updateMessage(*m);
        settle(atBottom());
    } else if (const Snowflake blocked = std::exchange(pressedBlocked, 0); blocked) {
        const int row = model->rowOf(blocked);
        const QModelIndex index = model->index(row);
        const QRect r = visualRect(index);
        if (row >= 0 && delegate->blockedAt(row, r.width(), e->position().toPoint() - r.topLeft())) {
            delegate->showBlocked(row);
            settle(false);
        }
    }
    QListView::mouseReleaseEvent(e);
}

void MessageView::leaveEvent(QEvent *e)
{
    viewport()->unsetCursor();
    QListView::leaveEvent(e);
}

void MessageView::wheelEvent(QWheelEvent *e)
{
    // a wheel step is so many lines of chat text, a touchpad scrolls by its pixels
    const int sign = pref(Prefs::InvertScroll) ? -1 : 1;
    QScrollBar *bar = verticalScrollBar();
    int dy = 0;
    if (!e->pixelDelta().isNull())
        dy = e->pixelDelta().y();
    else
        dy = e->angleDelta().y() * prefInt(Prefs::ScrollLines) * QFontMetrics(theme::chatFont()).lineSpacing() / 120;
    bar->setValue(bar->value() - sign * dy);
    e->accept();
}

void MessageView::resizeEvent(QResizeEvent *e)
{
    const bool atBottom = verticalScrollBar()->value() >= verticalScrollBar()->maximum() - 4;
    QListView::resizeEvent(e);
    if (atBottom)
        scrollToBottom();
    placeLoadMore();
    placePresent();
}

QList<ViewImage> viewImages(const Message &m)
{
    QList<ViewImage> out;
    for (const Attachment &a : m.attachments)
        if (isImage(a))
            out << ViewImage { a.url, a.proxyUrl, a.filename, a.width, a.height };
    for (const Embed &e : m.embeds)
        if (viewableEmbed(e)) {
            const EmbedMedia &media = bigMedia(e);
            out << ViewImage { media.url, media.proxyUrl, QUrl(media.url).fileName(), media.width, media.height };
        }
    return out;
}

} // namespace tc
