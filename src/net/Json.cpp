#include "net/Json.h"

#include <QJsonDocument>
#include <QTimeZone>

namespace tc::json {

namespace {

constexpr qint64 DiscordEpochMs = 1420070400000;

// system messages get a short line instead of content
QString systemText(int type, const QJsonObject &o)
{
    switch (type) {
    case 1: return QStringLiteral("*added someone to the group.*");
    case 2: return QStringLiteral("*removed someone from the group.*");
    case 3: return QStringLiteral("*started a call.*");
    case 4: return QStringLiteral("*changed the channel name.*");
    case 5: return QStringLiteral("*changed the channel icon.*");
    case 6: return QStringLiteral("*pinned a message to this channel.*");
    case 7: return QStringLiteral("*joined the server.*");
    case 8: return QStringLiteral("*boosted the server.*");
    case 9:
    case 10:
    case 11: return QStringLiteral("*boosted the server to a new level.*");
    case 12: return QStringLiteral("*added a channel follow.*");
    case 18: return QStringLiteral("*started a thread: %1*").arg(o.value(QStringLiteral("content")).toString());
    case 46: return QStringLiteral("*poll result.*");
    default: return {};
    }
}

EmbedMedia embedMedia(const QJsonValue &v)
{
    const QJsonObject o = v.toObject();
    EmbedMedia m;
    m.url = o.value(QStringLiteral("url")).toString();
    m.proxyUrl = o.value(QStringLiteral("proxy_url")).toString();
    m.width = o.value(QStringLiteral("width")).toInt();
    m.height = o.value(QStringLiteral("height")).toInt();
    return m;
}

Embed embed(const QJsonObject &o)
{
    Embed e;
    e.type = o.value(QStringLiteral("type")).toString();
    e.image = embedMedia(o.value(QStringLiteral("image")));
    e.thumbnail = embedMedia(o.value(QStringLiteral("thumbnail")));
    e.video = embedMedia(o.value(QStringLiteral("video")));
    for (const QJsonValue &v : o.value(QStringLiteral("fields")).toArray()) {
        const QJsonObject f = v.toObject();
        e.fields << EmbedField { f.value(QStringLiteral("name")).toString(), f.value(QStringLiteral("value")).toString(),
                                 f.value(QStringLiteral("inline")).toBool() };
    }
    e.footer = o.value(QStringLiteral("footer")).toObject().value(QStringLiteral("text")).toString();
    if (o.contains(QStringLiteral("timestamp")))
        e.timestamp = QDateTime::fromString(o.value(QStringLiteral("timestamp")).toString(), Qt::ISODateWithMs);
    e.title = o.value(QStringLiteral("title")).toString();
    e.url = o.value(QStringLiteral("url")).toString();
    e.description = o.value(QStringLiteral("description")).toString();
    if (o.contains(QStringLiteral("color")))
        e.color = QColor::fromRgb(QRgb(o.value(QStringLiteral("color")).toInteger()));
    e.provider = o.value(QStringLiteral("provider")).toObject().value(QStringLiteral("name")).toString();
    if (e.provider.isEmpty())
        e.provider = o.value(QStringLiteral("author")).toObject().value(QStringLiteral("name")).toString();
    return e;
}

Attachment attachment(const QJsonObject &o)
{
    Attachment a;
    a.id = id(o.value(QStringLiteral("id")));
    a.filename = o.value(QStringLiteral("filename")).toString();
    a.url = o.value(QStringLiteral("url")).toString();
    a.proxyUrl = o.value(QStringLiteral("proxy_url")).toString();
    a.contentType = o.value(QStringLiteral("content_type")).toString();
    a.size = o.value(QStringLiteral("size")).toInteger();
    a.width = o.value(QStringLiteral("width")).toInt();
    a.height = o.value(QStringLiteral("height")).toInt();
    a.durationSecs = o.value(QStringLiteral("duration_secs")).toDouble();
    a.waveform = QByteArray::fromBase64(o.value(QStringLiteral("waveform")).toString().toLatin1());
    return a;
}

Reaction reaction(const QJsonObject &o)
{
    Reaction r = reactionEmoji(o.value(QStringLiteral("emoji")).toObject());
    r.count = o.value(QStringLiteral("count")).toInt();
    r.me = o.value(QStringLiteral("me")).toBool();
    r.burst = o.value(QStringLiteral("count_details")).toObject().value(QStringLiteral("burst")).toInt();
    r.meBurst = o.value(QStringLiteral("me_burst")).toBool();
    const QJsonArray colors = o.value(QStringLiteral("burst_colors")).toArray();
    if (!colors.isEmpty())
        r.burstColor = QColor(colors.first().toString());
    return r;
}

// who a message mentions as far as it says: us by name, everyone, roles. what counts in the end
// depends on our roles and settings, which the client knows
bool mentions(Message &m, const QJsonObject &o, Snowflake selfId)
{
    m.mentionsEveryone = o.value(QStringLiteral("mention_everyone")).toBool();
    m.mentionsDirect = false;
    for (const QJsonValue &v : o.value(QStringLiteral("mentions")).toArray())
        if (id(v.toObject().value(QStringLiteral("id"))) == selfId)
            m.mentionsDirect = true;
    m.mentionRoles.clear();
    for (const QJsonValue &v : o.value(QStringLiteral("mention_roles")).toArray())
        m.mentionRoles << id(v);
    return m.mentionsDirect || m.mentionsEveryone;
}

} // namespace

// ---- ordered writer ----

Raw::Raw(const QJsonValue &v)
{
    // QJsonDocument only takes objects or arrays, so wrap and strip
    QByteArray s = QJsonDocument(QJsonArray { v }).toJson(QJsonDocument::Compact);
    text = s.mid(1, s.size() - 2);
}

Raw object(const QList<Field> &fields)
{
    QByteArray out("{");
    bool first = true;
    for (const auto &[key, value] : fields) {
        if (!first)
            out += ',';
        first = false;
        out += Raw(QString::fromUtf8(key)).text;
        out += ':';
        out += value.text;
    }
    out += '}';
    return Raw::verbatim(out);
}

Raw array(const QList<Raw> &items)
{
    QByteArray out("[");
    for (int i = 0; i < items.size(); ++i) {
        if (i)
            out += ',';
        out += items.at(i).text;
    }
    out += ']';
    return Raw::verbatim(out);
}

// ---- basics ----

Snowflake id(const QJsonValue &v)
{
    if (v.isString())
        return v.toString().toULongLong();
    if (v.isDouble())
        return Snowflake(v.toInteger());
    return 0;
}

QString idString(Snowflake id)
{
    return QString::number(id);
}

QDateTime snowflakeTime(Snowflake id)
{
    return QDateTime::fromMSecsSinceEpoch(qint64(id >> 22) + DiscordEpochMs, QTimeZone::UTC);
}

Snowflake snowflakeFromTime(const QDateTime &t)
{
    return Snowflake(t.toMSecsSinceEpoch() - DiscordEpochMs) << 22;
}

Presence presence(const QString &status)
{
    if (status == QLatin1String("online"))
        return Presence::Online;
    if (status == QLatin1String("idle"))
        return Presence::Idle;
    if (status == QLatin1String("dnd"))
        return Presence::Dnd;
    return Presence::Offline;
}

QString activityText(const QJsonArray &activities)
{
    // custom status wins, then whatever they're doing
    for (const QJsonValue &v : activities) {
        const QJsonObject a = v.toObject();
        if (a.value(QStringLiteral("type")).toInt() == 4) {
            const QString state = a.value(QStringLiteral("state")).toString();
            if (!state.isEmpty())
                return state;
        }
    }
    for (const QJsonValue &v : activities) {
        const QJsonObject a = v.toObject();
        const QString name = a.value(QStringLiteral("name")).toString();
        switch (a.value(QStringLiteral("type")).toInt()) {
        case 0: return QStringLiteral("Playing %1").arg(name);
        case 1: return QStringLiteral("Streaming %1").arg(name);
        case 2: return QStringLiteral("Listening to %1").arg(name);
        case 3: return QStringLiteral("Watching %1").arg(name);
        case 5: return QStringLiteral("Competing in %1").arg(name);
        default: break;
        }
    }
    return {};
}

ChannelKind channelKind(int type)
{
    switch (type) {
    case 0: return ChannelKind::Text;
    case 1: return ChannelKind::Dm;
    case 2: return ChannelKind::Voice;
    case 3: return ChannelKind::GroupDm;
    case 4: return ChannelKind::Category;
    case 5: return ChannelKind::Announcement;
    case 10:
    case 11:
    case 12: return ChannelKind::Thread;
    case 13: return ChannelKind::Stage;
    case 15:
    case 16: return ChannelKind::Forum;
    default: return ChannelKind::Other;
    }
}

// ---- entities ----

User user(const QJsonObject &o)
{
    User u;
    u.id = id(o.value(QStringLiteral("id")));
    u.name = o.value(QStringLiteral("username")).toString();
    u.displayName = o.value(QStringLiteral("global_name")).toString();
    u.avatar = o.value(QStringLiteral("avatar")).toString();
    u.bot = o.value(QStringLiteral("bot")).toBool();
    return u;
}

Channel channel(const QJsonObject &o, Snowflake guildId)
{
    Channel c;
    c.id = id(o.value(QStringLiteral("id")));
    c.guildId = o.contains(QStringLiteral("guild_id")) ? id(o.value(QStringLiteral("guild_id"))) : guildId;
    c.parentId = id(o.value(QStringLiteral("parent_id")));
    c.kind = channelKind(o.value(QStringLiteral("type")).toInt());
    c.name = o.value(QStringLiteral("name")).toString();
    c.topic = o.value(QStringLiteral("topic")).toString();
    c.icon = o.value(QStringLiteral("icon")).toString();
    c.position = o.value(QStringLiteral("position")).toInt();
    c.lastMessageId = id(o.value(QStringLiteral("last_message_id")));
    c.slowmode = o.value(QStringLiteral("rate_limit_per_user")).toInt();
    c.userLimit = o.value(QStringLiteral("user_limit")).toInt();
    c.ownerId = id(o.value(QStringLiteral("owner_id")));
    const QJsonObject meta = o.value(QStringLiteral("thread_metadata")).toObject();
    c.archived = meta.value(QStringLiteral("archived")).toBool();
    c.locked = meta.value(QStringLiteral("locked")).toBool();
    // a thread object carries our thread member when we're in it
    c.joined = o.contains(QStringLiteral("member"));
    for (const QJsonValue &v : o.value(QStringLiteral("applied_tags")).toArray())
        c.appliedTags << id(v);
    for (const QJsonValue &v : o.value(QStringLiteral("available_tags")).toArray()) {
        const QJsonObject t = v.toObject();
        ForumTag tag;
        tag.id = id(t.value(QStringLiteral("id")));
        tag.name = t.value(QStringLiteral("name")).toString();
        tag.emoji = t.value(QStringLiteral("emoji_name")).toString();
        tag.emojiId = id(t.value(QStringLiteral("emoji_id")));
        tag.moderated = t.value(QStringLiteral("moderated")).toBool();
        c.tags << tag;
    }
    constexpr int RequireTag = 1 << 4;
    c.tagRequired = o.value(QStringLiteral("flags")).toInt() & RequireTag;

    // with DEDUPE_USER_OBJECTS dms carry recipient_ids, older payloads carry full users
    for (const QJsonValue &v : o.value(QStringLiteral("recipient_ids")).toArray())
        c.recipients << id(v);
    if (c.recipients.isEmpty())
        for (const QJsonValue &v : o.value(QStringLiteral("recipients")).toArray())
            c.recipients << id(v.toObject().value(QStringLiteral("id")));

    for (const QJsonValue &v : o.value(QStringLiteral("permission_overwrites")).toArray()) {
        const QJsonObject ow = v.toObject();
        Overwrite w;
        w.id = id(ow.value(QStringLiteral("id")));
        w.type = ow.value(QStringLiteral("type")).toInt();
        w.allow = ow.value(QStringLiteral("allow")).toString().toULongLong();
        w.deny = ow.value(QStringLiteral("deny")).toString().toULongLong();
        c.overwrites << w;
    }
    return c;
}

Role role(const QJsonObject &o)
{
    Role r;
    r.id = id(o.value(QStringLiteral("id")));
    r.name = o.value(QStringLiteral("name")).toString();
    const qint64 color = o.value(QStringLiteral("color")).toInteger();
    if (color)
        r.color = QColor::fromRgb(QRgb(color));
    r.position = o.value(QStringLiteral("position")).toInt();
    r.hoist = o.value(QStringLiteral("hoist")).toBool();
    r.permissions = o.value(QStringLiteral("permissions")).toString().toULongLong();
    return r;
}

Member member(const QJsonObject &o)
{
    Member m;
    m.userId = o.contains(QStringLiteral("user")) ? id(o.value(QStringLiteral("user")).toObject().value(QStringLiteral("id")))
                                                  : id(o.value(QStringLiteral("user_id")));
    m.nick = o.value(QStringLiteral("nick")).toString();
    for (const QJsonValue &v : o.value(QStringLiteral("roles")).toArray())
        m.roles << id(v);
    return m;
}

void readThread(Message &m, const QJsonObject &o)
{
    const QJsonObject t = o.value(QStringLiteral("thread")).toObject();
    if (!t.isEmpty()) {
        m.threadId = id(t.value(QStringLiteral("id")));
        m.threadName = t.value(QStringLiteral("name")).toString();
        m.threadCount = t.value(QStringLiteral("message_count")).toInt();
    } else if (m.type == 18) {
        // "started a thread": the thread is in the reference, its name is the content
        m.threadId = id(o.value(QStringLiteral("message_reference")).toObject().value(QStringLiteral("channel_id")));
        m.threadName = o.value(QStringLiteral("content")).toString();
    }
}

Reaction reactionEmoji(const QJsonObject &e)
{
    Reaction r;
    r.emojiId = id(e.value(QStringLiteral("id")));
    r.animated = e.value(QStringLiteral("animated")).toBool();
    r.name = e.value(QStringLiteral("name")).toString();
    r.emoji = r.emojiId ? QLatin1Char(':') + r.name + QLatin1Char(':') : r.name;
    return r;
}

ScheduledEvent scheduledEvent(const QJsonObject &o)
{
    ScheduledEvent e;
    e.id = id(o.value(QStringLiteral("id")));
    e.guildId = id(o.value(QStringLiteral("guild_id")));
    e.channelId = id(o.value(QStringLiteral("channel_id")));
    e.creatorId = id(o.value(QStringLiteral("creator_id")));
    e.name = o.value(QStringLiteral("name")).toString();
    e.description = o.value(QStringLiteral("description")).toString();
    e.location = o.value(QStringLiteral("entity_metadata")).toObject().value(QStringLiteral("location")).toString();
    e.start = QDateTime::fromString(o.value(QStringLiteral("scheduled_start_time")).toString(), Qt::ISODateWithMs);
    e.end = QDateTime::fromString(o.value(QStringLiteral("scheduled_end_time")).toString(), Qt::ISODateWithMs);
    e.status = o.value(QStringLiteral("status")).toInt(1);
    e.userCount = o.value(QStringLiteral("user_count")).toInt();
    return e;
}

Poll poll(const QJsonObject &o)
{
    Poll p;
    p.question = o.value(QStringLiteral("question")).toObject().value(QStringLiteral("text")).toString();
    p.expiry = QDateTime::fromString(o.value(QStringLiteral("expiry")).toString(), Qt::ISODateWithMs);
    p.multi = o.value(QStringLiteral("allow_multiselect")).toBool();
    for (const QJsonValue &v : o.value(QStringLiteral("answers")).toArray()) {
        const QJsonObject a = v.toObject();
        const QJsonObject media = a.value(QStringLiteral("poll_media")).toObject();
        Poll::Answer ans;
        ans.id = a.value(QStringLiteral("answer_id")).toInt();
        ans.text = media.value(QStringLiteral("text")).toString();
        const QJsonObject emoji = media.value(QStringLiteral("emoji")).toObject();
        if (!emoji.isEmpty())
            ans.emoji = emoji.value(QStringLiteral("id")).isNull() || emoji.value(QStringLiteral("id")).toString().isEmpty()
                            ? emoji.value(QStringLiteral("name")).toString()
                            : QStringLiteral(":%1:").arg(emoji.value(QStringLiteral("name")).toString());
        p.answers << ans;
    }
    applyPollResults(p, o.value(QStringLiteral("results")).toObject());
    return p;
}

void applyPollResults(Poll &p, const QJsonObject &results)
{
    if (results.isEmpty())
        return;
    p.finalized = results.value(QStringLiteral("is_finalized")).toBool();
    for (const QJsonValue &v : results.value(QStringLiteral("answer_counts")).toArray()) {
        const QJsonObject c = v.toObject();
        for (Poll::Answer &a : p.answers)
            if (a.id == c.value(QStringLiteral("id")).toInt()) {
                a.count = c.value(QStringLiteral("count")).toInt();
                a.me = c.value(QStringLiteral("me_voted")).toBool();
            }
    }
}

namespace {

Component component(const QJsonObject &o)
{
    Component c;
    c.type = o.value(QStringLiteral("type")).toInt();
    c.style = o.value(QStringLiteral("style")).toInt(2);
    c.label = o.value(QStringLiteral("label")).toString();
    if (c.label.isEmpty())
        c.label = o.value(QStringLiteral("placeholder")).toString();
    const QJsonObject emoji = o.value(QStringLiteral("emoji")).toObject();
    if (!emoji.isEmpty())
        c.emoji = emoji.value(QStringLiteral("id")).toString().isEmpty() ? emoji.value(QStringLiteral("name")).toString()
                                                                         : QStringLiteral(":%1:").arg(emoji.value(QStringLiteral("name")).toString());
    c.customId = o.value(QStringLiteral("custom_id")).toString();
    c.url = o.value(QStringLiteral("url")).toString();
    c.disabled = o.value(QStringLiteral("disabled")).toBool();
    c.minValues = o.value(QStringLiteral("min_values")).toInt(1);
    c.maxValues = o.value(QStringLiteral("max_values")).toInt(1);
    for (const QJsonValue &v : o.value(QStringLiteral("options")).toArray()) {
        const QJsonObject opt = v.toObject();
        c.options << Component::Option { opt.value(QStringLiteral("label")).toString(), opt.value(QStringLiteral("value")).toString(),
                                         opt.value(QStringLiteral("description")).toString() };
    }
    return c;
}

// components, old style (rows of buttons and selects) and new (text, sections, containers):
// the text joins the message's, what can be clicked goes in rows
void readComponents(const QJsonArray &list, Message &m, QStringList &text)
{
    for (const QJsonValue &v : list) {
        const QJsonObject o = v.toObject();
        const int type = o.value(QStringLiteral("type")).toInt();
        if (type == 1) { // action row
            QList<Component> row;
            for (const QJsonValue &c : o.value(QStringLiteral("components")).toArray())
                row << component(c.toObject());
            if (!row.isEmpty())
                m.components << row;
        } else if (type == 2 || (type >= 3 && type <= 8)) {
            m.components << QList<Component> { component(o) };
        } else if (type == 10) { // text display
            text << o.value(QStringLiteral("content")).toString();
        } else if (type == 9) { // section: text, and a button or picture beside it
            readComponents(o.value(QStringLiteral("components")).toArray(), m, text);
            const QJsonObject accessory = o.value(QStringLiteral("accessory")).toObject();
            if (accessory.value(QStringLiteral("type")).toInt() == 2)
                m.components << QList<Component> { component(accessory) };
        } else if (type == 17) { // container
            readComponents(o.value(QStringLiteral("components")).toArray(), m, text);
        } else if (type == 14) { // separator
            text << QString();
        }
    }
}

} // namespace

Message message(const QJsonObject &o, Snowflake selfId)
{
    Message m;
    m.id = id(o.value(QStringLiteral("id")));
    m.channelId = id(o.value(QStringLiteral("channel_id")));
    m.authorId = id(o.value(QStringLiteral("author")).toObject().value(QStringLiteral("id")));
    m.type = o.value(QStringLiteral("type")).toInt();
    m.timestamp = QDateTime::fromString(o.value(QStringLiteral("timestamp")).toString(), Qt::ISODateWithMs);
    if (!m.timestamp.isValid())
        m.timestamp = snowflakeTime(m.id);
    m.edited = !o.value(QStringLiteral("edited_timestamp")).toString().isEmpty();
    m.nonce = o.value(QStringLiteral("nonce")).toVariant().toString();
    m.mentionsMe = mentions(m, o, selfId);

    const QString sys = systemText(m.type, o);
    m.content = sys.isEmpty() ? o.value(QStringLiteral("content")).toString() : sys;

    const QJsonObject ref = o.value(QStringLiteral("message_reference")).toObject();
    if (m.type == 19 && !ref.isEmpty()) {
        m.replyTo = id(ref.value(QStringLiteral("message_id")));
        const QJsonObject orig = o.value(QStringLiteral("referenced_message")).toObject();
        if (!orig.isEmpty()) {
            m.replyAuthorId = id(orig.value(QStringLiteral("author")).toObject().value(QStringLiteral("id")));
            m.replyContent = orig.value(QStringLiteral("content")).toString();
        }
    }
    readThread(m, o);

    // a forward (reference type 1): the message it carries is a snapshot, shown quoted
    QJsonObject body = o;
    const QJsonArray snapshots = o.value(QStringLiteral("message_snapshots")).toArray();
    if (ref.value(QStringLiteral("type")).toInt() == 1 && !snapshots.isEmpty()) {
        body = snapshots.first().toObject().value(QStringLiteral("message")).toObject();
        QString quoted;
        for (const QString &line : body.value(QStringLiteral("content")).toString().split(QLatin1Char('\n')))
            quoted += QStringLiteral("> ") + line + QLatin1Char('\n');
        m.content = (m.content.isEmpty() ? QString() : m.content + QLatin1Char('\n')) + QStringLiteral("-# \u21aa *Forwarded*\n") + quoted.trimmed();
        m.forwarded = true;
    }

    for (const QJsonValue &v : body.value(QStringLiteral("embeds")).toArray()) {
        Embed e = embed(v.toObject());
        if (!e.title.isEmpty() || e.hasText() || e.mediaOnly())
            m.embeds << e;
    }
    for (const QJsonValue &v : body.value(QStringLiteral("attachments")).toArray())
        m.attachments << attachment(v.toObject());
    for (const QJsonValue &v : o.value(QStringLiteral("reactions")).toArray())
        m.reactions << reaction(v.toObject());
    if (o.value(QStringLiteral("poll")).isObject())
        m.poll = poll(o.value(QStringLiteral("poll")).toObject());
    m.flags = o.value(QStringLiteral("flags")).toInt();
    m.applicationId = id(o.value(QStringLiteral("application_id")));
    if (!m.applicationId)
        m.applicationId = id(o.value(QStringLiteral("interaction_metadata")).toObject().value(QStringLiteral("authorizing_integration_owners")).toObject().value(QStringLiteral("0")));
    if (!m.applicationId && o.value(QStringLiteral("author")).toObject().value(QStringLiteral("bot")).toBool())
        m.applicationId = m.authorId;
    {
        QStringList text;
        readComponents(o.value(QStringLiteral("components")).toArray(), m, text);
        if (!text.isEmpty())
            m.content += (m.content.isEmpty() ? QString() : QStringLiteral("\n")) + text.join(QLatin1Char('\n')).trimmed();
    }

    for (const QJsonValue &v : o.value(QStringLiteral("sticker_items")).toArray()) {
        const QJsonObject so = v.toObject();
        Sticker s;
        s.id = id(so.value(QStringLiteral("id")));
        s.name = so.value(QStringLiteral("name")).toString();
        s.format = so.value(QStringLiteral("format_type")).toInt(1);
        // lottie ones are vector animations we can't draw, they stay their name
        if (s.format == 3)
            m.content += (m.content.isEmpty() ? QString() : QStringLiteral("\n")) + QStringLiteral("*[sticker: %1]*").arg(s.name);
        else
            m.stickers << s;
    }
    return m;
}

void applyMessageUpdate(Message &m, const QJsonObject &o, Snowflake selfId)
{
    if (o.contains(QStringLiteral("content")) && systemText(m.type, o).isEmpty())
        m.content = o.value(QStringLiteral("content")).toString();
    if (o.contains(QStringLiteral("edited_timestamp")))
        m.edited = !o.value(QStringLiteral("edited_timestamp")).toString().isEmpty();
    if (o.contains(QStringLiteral("mentions")) || o.contains(QStringLiteral("mention_everyone")))
        m.mentionsMe = mentions(m, o, selfId);
    if (o.contains(QStringLiteral("embeds"))) {
        m.embeds.clear();
        for (const QJsonValue &v : o.value(QStringLiteral("embeds")).toArray()) {
            Embed e = embed(v.toObject());
            if (!e.title.isEmpty() || !e.description.isEmpty())
                m.embeds << e;
        }
    }
    if (o.contains(QStringLiteral("thread")))
        readThread(m, o);
    if (o.contains(QStringLiteral("components"))) {
        m.components.clear();
        QStringList text;
        readComponents(o.value(QStringLiteral("components")).toArray(), m, text);
        if (!text.isEmpty() && o.contains(QStringLiteral("content")))
            m.content += (m.content.isEmpty() ? QString() : QStringLiteral("\n")) + text.join(QLatin1Char('\n')).trimmed();
    }
    // a poll closing comes as an update with the final results
    if (o.value(QStringLiteral("poll")).isObject())
        m.poll = poll(o.value(QStringLiteral("poll")).toObject());
    if (o.contains(QStringLiteral("attachments"))) {
        m.attachments.clear();
        for (const QJsonValue &v : o.value(QStringLiteral("attachments")).toArray())
            m.attachments << attachment(v.toObject());
    }
}

} // namespace tc::json
