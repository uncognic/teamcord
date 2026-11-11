#include "net/Client.h"

#include "model/Prefs.h"
#include "net/Http.h"
#include "net/Identity.h"
#include "net/Json.h"
#include "net/Protobuf.h"

#include <QDateTime>
#include <QFile>
#include <QJsonObject>
#include <QNetworkProxyFactory>
#include <QPointer>
#include <QTimeZone>
#include <QTimer>
#include <QUrlQuery>

#include <algorithm>
#include <optional>

namespace tc {

namespace {

constexpr quint64 PermAdministrator = 1ull << 3;
constexpr quint64 PermViewChannel = 1ull << 10;
constexpr quint64 PermManageMessages = 1ull << 13;
constexpr quint64 PermManageChannels = 1ull << 4;
constexpr quint64 PermBypassSlowmode = 1ull << 52;
constexpr quint64 PermManageThreads = 1ull << 34;
constexpr quint64 PermConnect = 1ull << 20;
constexpr quint64 PermMoveMembers = 1ull << 24;
constexpr quint64 AllPermissions = ~0ull;

// messages per history request, the most the api gives
// messages per page, discord's maximum is 100
int historyPage() { return qBound(10, prefInt(Prefs::HistoryPageSize), 100); }

// at most one ack per channel this often, a burst in between gets one trailing ack
constexpr qint64 AckThrottleMs = 2000;

// discord shows someone typing for 10s after each TYPING_START. we resend a bit sooner
// while still typing, so the indicator doesn't flicker off for others
constexpr qint64 TypingShowMs = 10000;
constexpr qint64 TypingResendMs = 8000;

// read state entries of this type are channels, others are things like notification centers
constexpr int ReadStateChannel = 0;

// USER_SETTINGS_PROTO_UPDATE type for the main settings message (PreloadedUserSettings)
constexpr int SettingsTypePreloaded = 1;

// protobuf field numbers we read
constexpr int SettingsGuildFolders = 14; // PreloadedUserSettings.guild_folders
constexpr int SettingsStatus = 11;       // PreloadedUserSettings.status, a StatusSettings
constexpr int FoldersList = 1;           // GuildFolders.folders
constexpr int FoldersPositions = 2;      // GuildFolders.guild_positions, the old flat order
constexpr int FolderGuildIds = 1;        // GuildFolder.guild_ids
constexpr int FolderId = 2;              // GuildFolder.id, an Int64Value
constexpr int FolderName = 3;            // GuildFolder.name, a StringValue
constexpr int FolderColor = 4;           // GuildFolder.color, a UInt64Value

// google.protobuf wrapper types keep their value in field 1
quint64 wrappedVarint(QByteArrayView msg)
{
    pb::Reader r(msg);
    while (r.next())
        if (r.field() == 1)
            return r.varint();
    return 0;
}

QString wrappedString(QByteArrayView msg)
{
    pb::Reader r(msg);
    while (r.next())
        if (r.field() == 1)
            return r.string();
    return {};
}

GuildFolder parseFolder(QByteArrayView msg)
{
    GuildFolder f;
    pb::Reader r(msg);
    while (r.next()) {
        switch (r.field()) {
        case FolderGuildIds:
            for (quint64 id : r.fixed64s())
                f.guildIds << Snowflake(id);
            break;
        case FolderId: f.id = qint64(wrappedVarint(r.bytes())); break;
        case FolderName: f.name = wrappedString(r.bytes()); break;
        case FolderColor: f.color = QColor::fromRgb(QRgb(wrappedVarint(r.bytes()))); break;
        default: break;
        }
    }
    return f;
}

// the whole GuildFolders message. accounts that never used folders may only have positions
QList<GuildFolder> parseFolders(QByteArrayView msg)
{
    QList<GuildFolder> folders;
    QList<Snowflake> positions;
    pb::Reader r(msg);
    while (r.next()) {
        if (r.field() == FoldersList)
            folders << parseFolder(r.bytes());
        else if (r.field() == FoldersPositions)
            for (quint64 id : r.fixed64s())
                positions << Snowflake(id);
    }
    if (folders.isEmpty())
        for (Snowflake id : std::as_const(positions))
            folders << GuildFolder { 0, {}, {}, { id } };
    return folders;
}

QString str(const char *s)
{
    return QString::fromLatin1(s);
}

bool isVoiceLike(ChannelKind k)
{
    return k == ChannelKind::Voice || k == ChannelKind::Stage;
}

// "last_viewed" in an ack counts days, starting at 1 on discord's epoch (2015-01-01)
int daysSinceDiscordEpoch()
{
    static const QDateTime epoch(QDate(2015, 1, 1), QTime(0, 0), QTimeZone::UTC);
    return int(epoch.daysTo(QDateTime::currentDateTimeUtc())) + 1;
}

// a snowflake for right now, which is what discord's own client sends as a nonce
Snowflake snowflakeNow(quint32 seq)
{
    constexpr qint64 DiscordEpochMs = 1420070400000;
    return (quint64(QDateTime::currentMSecsSinceEpoch() - DiscordEpochMs) << 22) | (seq & 0x3FFFFF);
}

bool muteActive(const QJsonObject &o)
{
    if (!o.value(str("muted")).toBool())
        return false;
    // timed mutes carry an end time, expired ones still say muted
    const QString end = o.value(str("mute_config")).toObject().value(str("end_time")).toString();
    if (end.isEmpty())
        return true;
    return QDateTime::fromString(end, Qt::ISODateWithMs) > QDateTime::currentDateTimeUtc();
}

} // namespace

Client::Client(Store *store, Http *http, QObject *parent)
    : QObject(parent),
      store(store),
      http(http),
      rest(http)
{
    connect(&gateway, &Gateway::dispatch, this, &Client::onDispatch);
    connect(&gateway, &Gateway::stateChanged, this, &Client::stateChanged);
    customExpiry.setSingleShot(true);
    connect(&customExpiry, &QTimer::timeout, this, [this] { setCustomStatus({}); });
    connect(&gateway, &Gateway::latency, this, &Client::latencyChanged);
    connect(&gateway, &Gateway::fatal, this, [this](int, const QString &reason) { emit loginFailed(reason); });
    typingTimer.setInterval(1000);
    connect(&typingTimer, &QTimer::timeout, this, &Client::pruneTyping);
    applyProxy();
    connect(&Prefs::instance(), &Prefs::changed, this, [this](Prefs::Key k) {
        if (k == Prefs::ProxyMode || k == Prefs::ProxyHost || k == Prefs::ProxyPort)
            applyProxy();
    });
}

void Client::login(const QString &token)
{
    gateway.stop();
    store->clear();
    loading.clear();
    loadingOlder.clear();
    requestedMembers.clear();
    subscribedChannel.clear();
    subscribedRows.clear();
    memberListIds.clear();
    active = 0;
    lastAck.clear();
    bulkAcks.clear();
    bulkAckInFlight = false;
    outgoingFiles.clear();
    lastTypingSent.clear();
    typingTimer.stop();
    rest.setToken(token);
    const quint64 mine = ++attempt;
    // the build number goes in the identify properties, so get it first
    QPointer<Client> self(this);
    Identity::instance().ensureBuildNumber(http, [self, mine, token] {
        if (self && self->attempt == mine)
            self->gateway.start(token);
    });
}

void Client::logout()
{
    ++attempt;
    // a call doesn't outlive the account being here
    leaveVoice();
    gateway.stop();
    rest.setToken({});
    store->clear();
    loading.clear();
    loadingOlder.clear();
    requestedMembers.clear();
    subscribedChannel.clear();
    subscribedRows.clear();
    memberListIds.clear();
    active = 0;
    lastAck.clear();
    bulkAcks.clear();
    bulkAckInFlight = false;
    outgoingFiles.clear();
    lastTypingSent.clear();
    typingTimer.stop();
}

void Client::openChannel(Snowflake channelId)
{
    // leaving a channel marked unread ends that, coming back reads it as usual
    if (active != channelId)
        heldUnread.remove(active);
    active = channelId;
    if (store->channel(channelId) && !store->historyLoaded.contains(channelId))
        fetchHistory(channelId);
    subscribeMembers(channelId);
    if (windowActive && pref(Prefs::MarkReadOnView))
        markRead(channelId, false);
}

void Client::viewChannel(Snowflake channelId)
{
    // shown beside the active one: its history, read, without taking over as the active channel
    alsoShown.insert(channelId);
    if (store->channel(channelId) && !store->historyLoaded.contains(channelId))
        fetchHistory(channelId);
    if (windowActive && pref(Prefs::MarkReadOnView))
        markRead(channelId, false);
}

void Client::unviewChannel(Snowflake channelId)
{
    alsoShown.remove(channelId);
}

void Client::setWindowActive(bool a)
{
    windowActive = a;
    if (a && active && pref(Prefs::MarkReadOnView))
        markRead(active, false);
    if (a && pref(Prefs::MarkReadOnView))
        for (Snowflake id : std::as_const(alsoShown))
            markRead(id, false);
}

void Client::markRead(Snowflake channelId, bool byHand)
{
    if (!byHand && heldUnread.contains(channelId))
        return;
    heldUnread.remove(channelId);
    auto c = store->channels.find(channelId);
    if (c == store->channels.end() || (!c->hasUnread() && !c->mentions && !c->unread))
        return;
    c->lastReadId = c->lastMessageId;
    c->mentions = 0;
    c->unread = 0;
    emit channelStateChanged(channelId);

    const qint64 wait = AckThrottleMs - (QDateTime::currentMSecsSinceEpoch() - lastAck.value(channelId));
    if (wait <= 0) {
        sendAck(channelId);
    } else if (!ackQueued.contains(channelId)) {
        ackQueued.insert(channelId);
        const quint64 mine = attempt;
        QTimer::singleShot(int(wait), this, [this, channelId, mine] {
            ackQueued.remove(channelId);
            if (attempt == mine)
                sendAck(channelId);
        });
    }
}

void Client::markAllRead(const QList<Snowflake> &channelIds)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (Snowflake id : channelIds) {
        auto c = store->channels.find(id);
        if (c == store->channels.end() || !c->lastMessageId || (!c->hasUnread() && !c->mentions && !c->unread))
            continue;
        c->lastReadId = c->lastMessageId;
        c->mentions = 0;
        c->unread = 0;
        lastAck.insert(id, now);
        bulkAcks.append({ id, c->lastMessageId });
        emit channelStateChanged(id);
    }
    if (!bulkAckInFlight)
        sendBulkAcks();
}

void Client::sendBulkAcks()
{
    constexpr int PerRequest = 100;
    constexpr int GapMs = 1000;
    bulkAckInFlight = !bulkAcks.isEmpty();
    if (!bulkAckInFlight)
        return;

    QList<json::Raw> states;
    for (const auto &[channelId, messageId] : bulkAcks.mid(0, PerRequest))
        states << json::object({ { "channel_id", json::idString(channelId) }, { "message_id", json::idString(messageId) },
                                 { "read_state_type", 0 } });
    bulkAcks.remove(0, states.size());

    const quint64 mine = attempt;
    rest.post(QStringLiteral("/read-states/ack-bulk"), json::object({ { "read_states", json::array(states) } }).text,
              [this, mine](const RestReply &r) {
                  if (attempt != mine)
                      return;
                  if (!r.ok()) {
                      // shown as read here anyway, the next ack or a restart sorts it out
                      bulkAcks.clear();
                      bulkAckInFlight = false;
                      emit requestFailed(tr("Couldn't mark as read: %1").arg(r.error));
                      return;
                  }
                  QTimer::singleShot(GapMs, this, [this, mine] {
                      if (attempt == mine)
                          sendBulkAcks();
                  });
              });
}

Snowflake Client::markUnread(Snowflake channelId, Snowflake messageId)
{
    auto c = store->channels.find(channelId);
    if (c == store->channels.end() || !messageId)
        return 0;
    // read up to the one before it. what's after counts again, ours aside
    Snowflake before = messageId - 1;
    int unread = 0;
    int mentions = 0;
    for (const Message &m : store->messages.value(channelId)) {
        if (m.id < messageId) {
            before = m.id;
            continue;
        }
        if (m.pending || m.authorId == store->selfId)
            continue;
        ++unread;
        mentions += m.mentionsMe;
    }
    c->lastReadId = before;
    c->unread = unread;
    c->mentions = c->muted ? 0 : mentions;
    heldUnread.insert(channelId);
    emit channelStateChanged(channelId);
    lastAck.insert(channelId, QDateTime::currentMSecsSinceEpoch());
    const quint64 mine = attempt;
    rest.post(QStringLiteral("/channels/%1/messages/%2/ack").arg(channelId).arg(before),
              json::object({ { "manual", true }, { "mention_count", mentions } }).text, [this, mine](const RestReply &r) {
                  if (attempt == mine && !r.ok())
                      emit requestFailed(tr("Couldn't mark as unread: %1").arg(r.error));
              });
    return before;
}

void Client::sendAck(Snowflake channelId)
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->lastMessageId)
        return;
    lastAck.insert(channelId, QDateTime::currentMSecsSinceEpoch());
    const int flags = c->guildId ? 1 : 0; // IS_GUILD_CHANNEL
    rest.post(QStringLiteral("/channels/%1/messages/%2/ack").arg(channelId).arg(c->lastMessageId),
              json::object({ { "flags", flags }, { "last_viewed", daysSinceDiscordEpoch() }, { "token", nullptr } }).text);
}

void Client::handleAck(const QJsonObject &d)
{
    // read here or on another device, the gateway tells every session
    auto c = store->channels.find(json::id(d.value(str("channel_id"))));
    if (c == store->channels.end())
        return;
    const Snowflake upTo = json::id(d.value(str("message_id")));
    if (upTo < c->lastReadId)
        return;
    c->lastReadId = upTo;
    c->mentions = d.value(str("mention_count")).toInt();
    if (!c->hasUnread())
        c->unread = 0;
    emit channelStateChanged(c->id);
}

void Client::sendMessage(Snowflake channelId, const QString &text, Snowflake replyTo, bool mentionReplied,
                         const QList<OutgoingFile> &files)
{
    if (!store->channel(channelId) || (text.isEmpty() && files.isEmpty()))
        return;

    const Snowflake localId = snowflakeNow(nonceSeq++);
    const QString nonce = QString::number(localId);
    // the next thing typed here is a new message, others should see that straight away
    lastTypingSent.remove(channelId);
    if (const Channel *c = store->channel(channelId); c->slowmode && !slowmodeExempt(channelId))
        startSlowmode(channelId, QDateTime::currentDateTimeUtc().addSecs(c->slowmode));
    if (tracksMessages(channelId)) {
        Message m;
        m.id = localId;
        m.channelId = channelId;
        m.authorId = store->selfId;
        m.timestamp = QDateTime::currentDateTimeUtc();
        m.content = text;
        m.pending = true;
        m.nonce = nonce;
        if (replyTo) {
            m.type = 19; // reply
            m.replyTo = replyTo;
            m.replyPing = mentionReplied;
            if (const Message *orig = store->message(channelId, replyTo)) {
                m.replyAuthorId = orig->authorId;
                m.replyContent = orig->content;
            }
        }
        // shown as file rows until discord's copy with the real links replaces it
        for (const OutgoingFile &f : files) {
            Attachment a;
            a.filename = f.filename;
            a.size = f.size;
            a.contentType = f.mimeType;
            a.durationSecs = f.durationSecs;
            a.waveform = f.waveform;
            m.attachments << a;
        }
        store->messages[channelId] << m;
        emit messageAdded(channelId, localId);
    }

    if (files.isEmpty()) {
        postMessage(channelId, localId, nonce, text, replyTo, mentionReplied, {});
    } else {
        outgoingFiles.insert(localId, files);
        uploadAndSend(channelId, localId, nonce, text, replyTo, mentionReplied, files);
    }
}

void Client::postMessage(Snowflake channelId, Snowflake localId, const QString &nonce, const QString &text, Snowflake replyTo,
                         bool mentionReplied, const QByteArray &attachments, int flags)
{
    const Channel *c = store->channel(channelId);
    const Snowflake guildId = c ? c->guildId : 0;
    const quint64 mine = attempt;
    QList<json::Field> fields { { "mobile_network_type", "unknown" },
                                { "content", text },
                                { "nonce", nonce },
                                { "tts", false } };
    if (replyTo) {
        QList<json::Field> ref;
        if (guildId)
            ref << json::Field { "guild_id", QString::number(guildId) };
        ref << json::Field { "channel_id", QString::number(channelId) }
            << json::Field { "message_id", QString::number(replyTo) } << json::Field { "type", 0 };
        fields << json::Field { "message_reference", json::object(ref) };
        if (!mentionReplied)
            fields << json::Field { "allowed_mentions",
                                    json::object({ { "parse", json::array({ "users", "roles", "everyone" }) },
                                                   { "replied_user", false } }) };
    }
    if (!attachments.isEmpty())
        fields << json::Field { "attachments", json::Raw::verbatim(attachments) };
    fields << json::Field { "flags", flags };
    const QByteArray body = json::object(fields).text;
    rest.post(QStringLiteral("/channels/%1/messages").arg(channelId), body,
              [this, channelId, localId, mine](const RestReply &r) {
                  if (attempt != mine)
                      return;
                  if (r.ok()) {
                      outgoingFiles.remove(localId);
                      // usually the gateway was faster, this is a no-op then
                      handleMessageCreate(r.json.object());
                      return;
                  }
                  if (r.status == 429 && r.json.object().value(str("code")).toInt() == 20016) {
                      // slowmode we didn't know about (sent from somewhere else): wait as long as discord says
                      const double wait = r.json.object().value(str("retry_after")).toDouble();
                      startSlowmode(channelId, QDateTime::currentDateTimeUtc().addMSecs(qint64(wait * 1000)));
                      failSend(channelId, localId, tr("Slowmode, send it again when the countdown ends"));
                      return;
                  }
                  failSend(channelId, localId, r.error);
              });
}

void Client::failSend(Snowflake channelId, Snowflake localId, const QString &error)
{
    Message *m = store->messageMut(channelId, localId);
    if (!m || !m->pending) {
        // nowhere to show it or resend from
        outgoingFiles.remove(localId);
        return;
    }
    m->pending = false;
    m->sendError = error;
    emit messageChanged(channelId, localId);
}

void Client::uploadAndSend(Snowflake channelId, Snowflake localId, const QString &nonce, const QString &text, Snowflake replyTo,
                           bool mentionReplied, const QList<OutgoingFile> &files)
{
    // read everything up front, a file that's gone fails before anything is sent
    QList<QByteArray> data;
    for (const OutgoingFile &f : files) {
        if (!f.data.isEmpty()) {
            data << f.data;
            continue;
        }
        QFile file(f.path);
        if (!file.open(QIODevice::ReadOnly)) {
            failSend(channelId, localId, tr("couldn't read %1").arg(f.filename));
            return;
        }
        data << file.readAll();
    }

    QList<json::Raw> wanted;
    for (qsizetype i = 0; i < files.size(); ++i)
        wanted << json::object({ { "filename", files.at(i).filename }, { "file_size", qint64(data.at(i).size()) },
                                { "id", QString::number(i) }, { "is_clip", false } });
    const quint64 mine = attempt;
    rest.post(QStringLiteral("/channels/%1/attachments").arg(channelId), json::object({ { "files", json::array(wanted) } }).text,
              [=, this](const RestReply &r) {
                  if (attempt != mine)
                      return;
                  if (!r.ok()) {
                      failSend(channelId, localId, r.error);
                      return;
                  }
                  struct Upload {
                      qsizetype left = 0;
                      QString error;
                      QStringList names; // where discord put each one
                      QList<bool> done;
                  };
                  auto up = std::make_shared<Upload>();
                  up->left = files.size();
                  up->names.resize(files.size());
                  up->done.resize(files.size());
                  QStringList urls(files.size());
                  for (const QJsonValue &v : r.json.object().value(str("attachments")).toArray()) {
                      const QJsonObject s = v.toObject();
                      const qsizetype i = s.value(str("id")).toVariant().toLongLong();
                      if (i < 0 || i >= files.size())
                          continue;
                      urls[i] = s.value(str("upload_url")).toString();
                      up->names[i] = s.value(str("upload_filename")).toString();
                  }
                  if (urls.contains(QString())) {
                      failSend(channelId, localId, tr("discord didn't say where to upload"));
                      return;
                  }

                  const Identity &id = Identity::instance();
                  for (qsizetype i = 0; i < files.size(); ++i) {
                      HttpRequest req;
                      req.method = "PUT";
                      req.url = urls.at(i).toUtf8();
                      req.body = data.at(i);
                      req.timeoutMs = 30 * 60 * 1000; // big files on slow links
                      req.headers = {
                          "User-Agent: " + id.userAgent().toUtf8(),
                          "Content-Type: "
                              + (files.at(i).mimeType.isEmpty() ? QByteArray("application/octet-stream") : files.at(i).mimeType.toUtf8()),
                          "Accept: */*",
                          "Origin: https://discord.com",
                          "Sec-Fetch-Site: cross-site",
                          "Sec-Fetch-Mode: cors",
                          "Sec-Fetch-Dest: empty",
                          "Referer: https://discord.com/",
                          "Accept-Language: " + id.acceptLanguage().toUtf8(),
                      };
                      rest.http()->send(std::move(req), [=, this](const HttpResponse &resp) {
                          if (attempt != mine)
                              return;
                          const bool ok = resp.error.isEmpty() && resp.status >= 200 && resp.status < 300;
                          up->done[i] = ok;
                          if (!ok && up->error.isEmpty())
                              up->error = resp.error.isEmpty() ? tr("upload failed (HTTP %1)").arg(resp.status) : resp.error;
                          if (--up->left > 0)
                              return;
                          if (!up->error.isEmpty()) {
                              // the ones that made it would sit there unused
                              for (qsizetype j = 0; j < files.size(); ++j)
                                  if (up->done.at(j))
                                      rest.del(QStringLiteral("/attachments/") + up->names.at(j));
                              failSend(channelId, localId, up->error);
                              return;
                          }
                          QList<json::Raw> uploaded;
                          int flags = 0;
                          for (qsizetype j = 0; j < files.size(); ++j) {
                              QList<json::Field> att { { "id", QString::number(j) }, { "filename", files.at(j).filename },
                                                       { "uploaded_filename", up->names.at(j) } };
                              // a voice message: discord draws its waveform and player from these
                              if (files.at(j).durationSecs > 0) {
                                  att << json::Field { "duration_secs", json::Raw(QJsonValue(files.at(j).durationSecs)) }
                                      << json::Field { "waveform", QString::fromLatin1(files.at(j).waveform.toBase64()) };
                                  flags |= 1 << 13; // IS_VOICE_MESSAGE
                              }
                              uploaded << json::object(att);
                          }
                          postMessage(channelId, localId, nonce, text, replyTo, mentionReplied, json::array(uploaded).text, flags);
                      });
                  }
              });
}

void Client::resendMessage(Snowflake channelId, Snowflake messageId)
{
    const Message *m = store->message(channelId, messageId);
    if (!m || m->sendError.isEmpty())
        return;
    const QString text = m->content;
    const Snowflake replyTo = m->replyTo;
    const bool ping = m->replyPing;
    const QList<OutgoingFile> files = outgoingFiles.take(messageId);
    handleMessageDelete(channelId, messageId);
    sendMessage(channelId, text, replyTo, ping, files);
}

void Client::editMessage(Snowflake channelId, Snowflake messageId, const QString &text)
{
    Message *m = store->messageMut(channelId, messageId);
    if (!m || m->pending || !m->sendError.isEmpty() || text.isEmpty() || m->content == text)
        return;
    const QString before = m->content;
    const bool wasEdited = m->edited;
    m->content = text;
    m->edited = true;
    emit messageChanged(channelId, messageId);

    // MESSAGE_UPDATE brings discord's version of it (embeds and all) afterwards
    const quint64 mine = attempt;
    rest.patch(QStringLiteral("/channels/%1/messages/%2").arg(channelId).arg(messageId),
               json::object({ { "content", text } }).text,
               [this, channelId, messageId, before, wasEdited, text, mine](const RestReply &r) {
                   if (attempt != mine || r.ok())
                       return;
                   Message *m = store->messageMut(channelId, messageId);
                   if (m && m->content == text) {
                       m->content = before;
                       m->edited = wasEdited;
                       emit messageChanged(channelId, messageId);
                   }
                   emit requestFailed(tr("Couldn't edit the message: %1").arg(r.error));
               });
}

void Client::deleteMessage(Snowflake channelId, Snowflake messageId)
{
    if (const Message *m = store->message(channelId, messageId)) {
        if (m->pending)
            return; // in flight, nothing to take back yet
        if (!m->sendError.isEmpty()) {
            outgoingFiles.remove(messageId);
            handleMessageDelete(channelId, messageId);
            return;
        }
    }
    // MESSAGE_DELETE takes it off the screen once discord has done it
    const quint64 mine = attempt;
    rest.del(QStringLiteral("/channels/%1/messages/%2").arg(channelId).arg(messageId), [this, mine](const RestReply &r) {
        if (attempt == mine && !r.ok())
            emit requestFailed(tr("Couldn't delete the message: %1").arg(r.error));
    });
}

void Client::toggleReaction(Snowflake channelId, Snowflake messageId, int index)
{
    const Message *m = store->message(channelId, messageId);
    if (!m || m->deleted || index < 0 || index >= m->reactions.size())
        return;
    const Reaction r = m->reactions.at(index);
    setReaction(channelId, messageId, r, !r.me);
}

void Client::addReaction(Snowflake channelId, Snowflake messageId, const Reaction &emoji)
{
    const Message *m = store->message(channelId, messageId);
    if (!m)
        return;
    for (const Reaction &r : m->reactions)
        if (r.sameEmoji(emoji) && r.me)
            return;
    setReaction(channelId, messageId, emoji, true);
}

void Client::setReaction(Snowflake channelId, Snowflake messageId, const Reaction &r, bool add)
{
    Message *m = store->messageMut(channelId, messageId);
    if (!m || m->pending || !m->sendError.isEmpty() || r.name.isEmpty())
        return;
    // shown right away, the gateway's echo of it is then a no-op
    applyReaction(*m, r, add ? 1 : -1, true, false);
    emit messageChanged(channelId, messageId);

    const QString key = QString::fromLatin1(
        QUrl::toPercentEncoding(r.emojiId ? r.name + QLatin1Char(':') + QString::number(r.emojiId) : r.name, ":"));
    const QString base = QStringLiteral("/channels/%1/messages/%2/reactions/").arg(channelId).arg(messageId) + key;
    const quint64 mine = attempt;
    auto done = [this, mine, channelId, messageId, r, add](const RestReply &reply) {
        if (attempt != mine || reply.ok())
            return;
        // put it back how it was
        if (Message *m = store->messageMut(channelId, messageId); m && applyReaction(*m, r, add ? -1 : 1, true, false))
            emit messageChanged(channelId, messageId);
        emit requestFailed(add ? tr("Couldn't add the reaction: %1").arg(reply.error)
                               : tr("Couldn't remove the reaction: %1").arg(reply.error));
    };
    if (add)
        rest.put(base + QStringLiteral("/%40me?location=Message&type=0"), {}, done);
    else
        rest.del(base + QStringLiteral("/0/%40me?location=Message&burst=false"), done);
}

bool Client::applyReaction(Message &m, const Reaction &emoji, int delta, bool mine, bool burst)
{
    for (qsizetype i = 0; i < m.reactions.size(); ++i) {
        Reaction &r = m.reactions[i];
        if (!r.sameEmoji(emoji))
            continue;
        if (mine && !burst) {
            if (r.me == (delta > 0))
                return false;
            r.me = delta > 0;
        }
        if (burst) {
            r.burst = qMax(0, r.burst + delta);
            if (mine)
                r.meBurst = delta > 0;
        }
        r.count += delta;
        if (r.count <= 0)
            m.reactions.removeAt(i);
        return true;
    }
    if (delta < 0)
        return false;
    Reaction r = emoji;
    r.count = 1;
    r.me = mine && !burst;
    r.burst = burst ? 1 : 0;
    r.meBurst = mine && burst;
    m.reactions << r;
    return true;
}

void Client::handleReaction(const QString &type, const QJsonObject &d)
{
    const Snowflake channelId = json::id(d.value(str("channel_id")));
    const Snowflake messageId = json::id(d.value(str("message_id")));
    Message *m = store->messageMut(channelId, messageId);
    if (!m)
        return;
    const Reaction emoji = json::reactionEmoji(d.value(str("emoji")).toObject());
    const bool mine = json::id(d.value(str("user_id"))) == store->selfId;
    const bool burst = d.value(str("burst")).toBool() || d.value(str("type")).toInt() == 1;

    bool changed = false;
    if (type == QLatin1String("MESSAGE_REACTION_ADD")) {
        changed = applyReaction(*m, emoji, 1, mine, burst);
    } else if (type == QLatin1String("MESSAGE_REACTION_REMOVE")) {
        changed = applyReaction(*m, emoji, -1, mine, burst);
    } else if (type == QLatin1String("MESSAGE_REACTION_ADD_MANY")) {
        // busy messages get their reactions batched
        for (const QJsonValue &v : d.value(str("reactions")).toArray()) {
            const QJsonObject batch = v.toObject();
            const Reaction e = json::reactionEmoji(batch.value(str("emoji")).toObject());
            for (const QJsonValue &u : batch.value(str("users")).toArray())
                changed |= applyReaction(*m, e, 1, json::id(u) == store->selfId, false);
            for (const QJsonValue &u : batch.value(str("burst_users")).toArray())
                changed |= applyReaction(*m, e, 1, json::id(u) == store->selfId, true);
        }
    } else if (type == QLatin1String("MESSAGE_REACTION_REMOVE_ALL")) {
        changed = !m->reactions.isEmpty();
        m->reactions.clear();
    } else if (type == QLatin1String("MESSAGE_REACTION_REMOVE_EMOJI")) {
        changed = m->reactions.removeIf([&emoji](const Reaction &r) { return r.sameEmoji(emoji); }) > 0;
    }
    if (changed)
        emit messageChanged(channelId, messageId);
}

void Client::startedTyping(Snowflake channelId)
{
    if (!store->selfId || !store->channel(channelId) || !pref(Prefs::SendTyping))
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (now - lastTypingSent.value(channelId) < TypingResendMs)
        return;
    lastTypingSent.insert(channelId, now);
    rest.post(QStringLiteral("/channels/%1/typing").arg(channelId), {});
}

void Client::handleTypingStart(const QJsonObject &d)
{
    const Snowflake channelId = json::id(d.value(str("channel_id")));
    const Snowflake userId = json::id(d.value(str("user_id")));
    const Channel *c = store->channel(channelId);
    if (!c || !userId || userId == store->selfId)
        return;
    // in servers it comes with the member, so the name shows as their nick
    if (c->guildId)
        storeMember(c->guildId, d.value(str("member")).toObject());
    store->typing[channelId].insert(userId, QDateTime::currentMSecsSinceEpoch() + TypingShowMs);
    if (!typingTimer.isActive())
        typingTimer.start();
    emit typingChanged(channelId);
}

void Client::stopTyping(Snowflake channelId, Snowflake userId)
{
    auto t = store->typing.find(channelId);
    if (t == store->typing.end() || !t->remove(userId))
        return;
    if (t->isEmpty())
        store->typing.erase(t);
    emit typingChanged(channelId);
}

void Client::pruneTyping()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<Snowflake> changed;
    for (auto ch = store->typing.begin(); ch != store->typing.end();) {
        const qsizetype before = ch->size();
        ch->removeIf([now](const auto &entry) { return entry.value() <= now; });
        if (ch->size() != before)
            changed << ch.key();
        ch = ch->isEmpty() ? store->typing.erase(ch) : std::next(ch);
    }
    if (store->typing.isEmpty())
        typingTimer.stop();
    for (Snowflake id : std::as_const(changed))
        emit typingChanged(id);
}

void Client::startCall(Snowflake channelId)
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->isDm())
        return;
    const bool going = store->calls.contains(channelId) || !store->callMembers.value(channelId).isEmpty();
    joinVoice(channelId);
    // nobody in it yet: ring them
    if (!going) {
        const quint64 mine = attempt;
        rest.post(QStringLiteral("/channels/%1/call/ring").arg(channelId), QByteArrayLiteral("{\"recipients\":null}"),
                  [this, mine](const RestReply &r) {
                      if (attempt == mine && !r.ok())
                          emit requestFailed(tr("Couldn't ring them: %1").arg(r.error));
                  });
    }
}

void Client::declineCall(Snowflake channelId)
{
    rest.post(QStringLiteral("/channels/%1/call/stop-ringing").arg(channelId),
              json::object({ { "recipients", json::array({ json::idString(store->selfId) }) } }).text);
    // for us it's over, the call goes on without us
    if (auto it = store->calls.find(channelId); it != store->calls.end()) {
        it->removeAll(store->selfId);
        emit callChanged(channelId, false);
    }
}

void Client::handleCall(const QString &type, const QJsonObject &d)
{
    const Snowflake channelId = json::id(d.value(str("channel_id")));
    if (!channelId)
        return;
    if (type == QLatin1String("CALL_DELETE")) {
        store->calls.remove(channelId);
        store->callMembers.remove(channelId);
        emit callChanged(channelId, false);
        return;
    }
    QList<Snowflake> ringing;
    for (const QJsonValue &v : d.value(str("ringing")).toArray())
        ringing << json::id(v);
    store->calls.insert(channelId, ringing);
    QList<Snowflake> members;
    for (const QJsonValue &v : d.value(str("voice_states")).toArray()) {
        members << json::id(v.toObject().value(str("user_id")));
        store->voiceStates.insert(members.last(), readVoiceState(v.toObject()));
    }
    if (d.contains(str("voice_states")))
        store->callMembers.insert(channelId, members);
    // a call from someone we blocked rings for nobody
    const Channel *c = store->channel(channelId);
    bool blocked = false;
    if (c)
        for (Snowflake r : c->recipients)
            blocked = blocked || store->relationships.value(r) == Relationship::Blocked;
    emit callChanged(channelId, ringing.contains(store->selfId) && voiceChannelId != channelId && !blocked);
}

void Client::joinVoice(Snowflake channelId)
{
    const Channel *c = store->channel(channelId);
    if (!c)
        return;
    // the server we're in a call on changes: leave the old one first, discord moves us anyway
    voiceChannelId = channelId;
    voiceGuildId = c->guildId;
    voiceSessionId.clear();
    voiceServer = {};
    gateway.updateVoiceState(voiceGuildId, channelId, voiceMute, voiceDeaf, voiceVideo);
}

void Client::shutdown()
{
    leaveVoice();
    gateway.stop();
}

QString Client::streamKey(Snowflake ownerId) const
{
    const Channel *c = store->channel(voiceChannelId);
    if (!c)
        return {};
    return c->guildId ? QStringLiteral("guild:%1:%2:%3").arg(c->guildId).arg(c->id).arg(ownerId)
                      : QStringLiteral("call:%1:%2").arg(c->id).arg(ownerId);
}

QString Client::watchStream(Snowflake ownerId)
{
    // only from inside the call it's in
    const QString key = streamKey(ownerId);
    if (key.isEmpty() || watching.contains(key))
        return key;
    VoiceServer s;
    s.streamKey = key;
    s.streamOwner = ownerId;
    s.guildId = voiceGuildId;
    s.userId = store->selfId;
    watching.insert(key, s);
    gateway.watchStream(key);
    return key;
}

QString Client::startStream()
{
    const QString key = streamKey(store->selfId);
    if (key.isEmpty() || watching.contains(key))
        return key;
    VoiceServer s;
    s.streamKey = key;
    s.streamOwner = store->selfId;
    s.guildId = voiceGuildId;
    s.userId = store->selfId;
    watching.insert(key, s);
    gateway.createStream(voiceGuildId, voiceChannelId);
    // created paused: going straight away, the server forwards the video once it comes
    gateway.setStreamPaused(key, false);
    return key;
}

void Client::forwardMessage(Snowflake fromChannel, Snowflake messageId, Snowflake toChannel)
{
    const Channel *from = store->channel(fromChannel);
    if (!from || !store->channel(toChannel))
        return;
    QList<json::Field> ref { { "type", 1 }, { "channel_id", QString::number(fromChannel) }, { "message_id", QString::number(messageId) } };
    if (from->guildId)
        ref << json::Field { "guild_id", QString::number(from->guildId) };
    const QString nonce = QString::number(snowflakeNow(nonceSeq++));
    rest.post(QStringLiteral("/channels/%1/messages").arg(toChannel),
              json::object({ { "message_reference", json::object(ref) }, { "nonce", nonce }, { "flags", 0 } }).text, [this](const RestReply &r) {
                  if (!r.ok())
                      emit requestFailed(tr("Couldn't forward: %1").arg(r.error));
              });
}

void Client::fetchSoundboard(Snowflake guildId)
{
    const quint64 mine = attempt;
    const auto read = [](const QJsonObject &o) {
        SoundboardSound s;
        s.id = json::id(o.value(str("sound_id")));
        s.guildId = json::id(o.value(str("guild_id")));
        s.name = o.value(str("name")).toString();
        s.emoji = o.value(str("emoji_name")).toString();
        s.volume = o.value(str("volume")).toDouble(1.0);
        return s;
    };
    if (!store->soundboard.contains(0)) {
        store->soundboard.insert(0, {});
        rest.get(QStringLiteral("/soundboard-default-sounds"), [this, mine, read](const RestReply &r) {
            if (attempt != mine || !r.ok())
                return;
            QList<SoundboardSound> list;
            for (const QJsonValue &v : r.json.array())
                list << read(v.toObject());
            store->soundboard.insert(0, list);
            emit soundboardLoaded(0);
        });
    }
    if (guildId && !store->soundboard.contains(guildId)) {
        store->soundboard.insert(guildId, {});
        rest.get(QStringLiteral("/guilds/%1/soundboard-sounds").arg(guildId), [this, mine, read, guildId](const RestReply &r) {
            if (attempt != mine || !r.ok())
                return;
            QList<SoundboardSound> list;
            for (const QJsonValue &v : r.json.object().value(str("items")).toArray())
                list << read(v.toObject());
            store->soundboard.insert(guildId, list);
            emit soundboardLoaded(guildId);
        });
    }
}

void Client::playSoundboard(const SoundboardSound &sound)
{
    if (!voiceChannelId)
        return;
    QList<json::Field> body { { "sound_id", QString::number(sound.id) } };
    if (sound.guildId && sound.guildId != voiceGuildId)
        body << json::Field { "source_guild_id", QString::number(sound.guildId) };
    rest.post(QStringLiteral("/channels/%1/send-soundboard-sound").arg(voiceChannelId), json::object(body).text, [this](const RestReply &r) {
        if (!r.ok())
            emit requestFailed(tr("Couldn't play that: %1").arg(r.error));
    });
}

void Client::fetchCommands(Snowflake channelId)
{
    const Channel *c = store->channel(channelId);
    if (!c)
        return;
    const Snowflake scope = c->guildId ? c->guildId : channelId;
    const QString path = c->guildId ? QStringLiteral("/guilds/%1/application-command-index").arg(c->guildId)
                                    : QStringLiteral("/channels/%1/application-command-index").arg(channelId);
    // asked once: an empty list until it comes, so typing doesn't ask again
    store->commands.insert(scope, {});
    const quint64 mine = attempt;
    rest.get(path, [this, mine, scope](const RestReply &r) {
        if (attempt != mine || !r.ok())
            return;
        const QJsonObject o = r.json.object();
        QHash<Snowflake, QString> apps;
        for (const QJsonValue &v : o.value(str("applications")).toArray())
            apps.insert(json::id(v.toObject().value(str("id"))), v.toObject().value(str("name")).toString());
        QList<AppCommand> list;
        for (const QJsonValue &v : o.value(str("application_commands")).toArray()) {
            const QJsonObject c = v.toObject();
            AppCommand cmd;
            cmd.type = c.value(str("type")).toInt(1);
            cmd.id = json::id(c.value(str("id")));
            cmd.applicationId = json::id(c.value(str("application_id")));
            cmd.name = c.value(str("name")).toString();
            cmd.description = c.value(str("description")).toString();
            cmd.appName = apps.value(cmd.applicationId);
            cmd.raw = c;
            list << cmd;
        }
        store->commands.insert(scope, list);
        emit commandsLoaded(scope);
    });
}

QString Client::runCommand(Snowflake channelId, const QString &text)
{
    const Channel *c = store->channel(channelId);
    if (!c || !text.startsWith(QLatin1Char('/')))
        return tr("Not a command.");
    const Snowflake scope = c->guildId ? c->guildId : channelId;
    QString args = text.mid(1).trimmed();
    const QString name = args.section(QLatin1Char(' '), 0, 0);
    args = args.section(QLatin1Char(' '), 1).trimmed();
    // a copy that stays for as long as cmd points into it
    const QList<AppCommand> known = store->commands.value(scope);
    const AppCommand *cmd = nullptr;
    for (const AppCommand &a : known)
        if (a.type == 1 && a.name.compare(name, Qt::CaseInsensitive) == 0)
            cmd = &a;
    if (!cmd)
        return tr("No command /%1 here.").arg(name);

    // subcommands (and groups of them): the next words pick them
    QJsonArray schema = cmd->raw.value(str("options")).toArray();
    QList<QJsonObject> path;
    for (;;) {
        bool sub = false;
        for (const QJsonValue &v : schema)
            sub = sub || v.toObject().value(str("type")).toInt() <= 2;
        if (!sub)
            break;
        const QString word = args.section(QLatin1Char(' '), 0, 0);
        QJsonObject chosen;
        QStringList names;
        for (const QJsonValue &v : schema) {
            names << v.toObject().value(str("name")).toString();
            if (v.toObject().value(str("name")).toString().compare(word, Qt::CaseInsensitive) == 0)
                chosen = v.toObject();
        }
        if (chosen.isEmpty())
            return tr("/%1 needs one of: %2").arg(cmd->name, names.join(QStringLiteral(", ")));
        path << QJsonObject { { str("type"), chosen.value(str("type")).toInt() }, { str("name"), chosen.value(str("name")).toString() } };
        schema = chosen.value(str("options")).toArray();
        args = args.section(QLatin1Char(' '), 1).trimmed();
    }

    // name:value pairs, a value running to the next name:. one option alone takes it all without the name
    QHash<QString, QString> given;
    static const QRegularExpression key(QStringLiteral("(?:^|\\s)([\\w-]+):"));
    QList<QRegularExpressionMatch> keys;
    for (auto it = key.globalMatch(args); it.hasNext();) {
        const auto mm = it.next();
        bool known = false;
        for (const QJsonValue &v : schema)
            known = known || v.toObject().value(str("name")).toString().compare(mm.captured(1), Qt::CaseInsensitive) == 0;
        if (known)
            keys << mm;
    }
    for (int i = 0; i < keys.size(); ++i) {
        const qsizetype from = keys[i].capturedEnd(0);
        const qsizetype to = i + 1 < keys.size() ? keys[i + 1].capturedStart(0) : args.size();
        given.insert(keys[i].captured(1).toLower(), args.mid(from, to - from).trimmed());
    }
    if (keys.isEmpty() && !args.isEmpty() && !schema.isEmpty())
        given.insert(schema.first().toObject().value(str("name")).toString().toLower(), args);

    QJsonArray options;
    for (const QJsonValue &v : schema) {
        const QJsonObject def = v.toObject();
        const QString optName = def.value(str("name")).toString();
        const int type = def.value(str("type")).toInt();
        const QString value = given.value(optName.toLower());
        if (value.isEmpty()) {
            if (def.value(str("required")).toBool())
                return tr("/%1 needs %2: (%3)").arg(cmd->name, optName, def.value(str("description")).toString());
            continue;
        }
        QJsonValue out;
        static const QRegularExpression mention(QStringLiteral("<(?:@[!&]?|#)(\\d+)>"));
        const auto idOf = [&](const QString &s) {
            const auto mm = mention.match(s);
            return mm.hasMatch() ? mm.captured(1) : (s.toULongLong() ? s : QString());
        };
        switch (type) {
        case 4: { // integer
            bool ok = false;
            const qint64 n = value.toLongLong(&ok);
            if (!ok)
                return tr("%1 should be a whole number.").arg(optName);
            out = n;
            break;
        }
        case 10: { // number
            bool ok = false;
            const double n = value.toDouble(&ok);
            if (!ok)
                return tr("%1 should be a number.").arg(optName);
            out = n;
            break;
        }
        case 5: // boolean
            out = QStringList { "true", "yes", "1", "on" }.contains(value.toLower());
            break;
        case 6: case 7: case 8: case 9: { // user, channel, role, mentionable: an id
            const QString id = idOf(value);
            if (id.isEmpty())
                return tr("%1 should be picked with @ or # (or be an id).").arg(optName);
            out = id;
            break;
        }
        case 11:
            return tr("Teamcord can't attach files to commands yet.");
        default: { // string: one of its choices if it has them
            QString chosen = value;
            for (const QJsonValue &ch : def.value(str("choices")).toArray())
                if (ch.toObject().value(str("name")).toString().compare(value, Qt::CaseInsensitive) == 0)
                    chosen = ch.toObject().value(str("value")).toVariant().toString();
            out = chosen;
        }
        }
        options << QJsonObject { { str("type"), type }, { str("name"), optName }, { str("value"), out } };
    }
    // nested: the leaf options go in the innermost subcommand
    for (auto it = path.rbegin(); it != path.rend(); ++it) {
        QJsonObject sub = *it;
        sub.insert(str("options"), options);
        options = QJsonArray { sub };
    }

    QJsonObject data { { str("version"), cmd->raw.value(str("version")) },
                       { str("id"), QString::number(cmd->id) },
                       { str("name"), cmd->name },
                       { str("type"), 1 },
                       { str("options"), options },
                       { str("application_command"), cmd->raw },
                       { str("attachments"), QJsonArray() } };
    QJsonObject body { { str("type"), 2 },
                       { str("application_id"), QString::number(cmd->applicationId) },
                       { str("channel_id"), QString::number(channelId) },
                       { str("session_id"), gateway.session() },
                       { str("data"), data },
                       { str("nonce"), QString::number(snowflakeNow(nonceSeq++)) },
                       { str("analytics_location"), str("slash_ui") } };
    if (c->guildId)
        body.insert(str("guild_id"), QString::number(c->guildId));
    rest.post(QStringLiteral("/interactions"), QJsonDocument(body).toJson(QJsonDocument::Compact), [this](const RestReply &r) {
        if (!r.ok())
            emit requestFailed(tr("The command didn't go through: %1").arg(r.error));
    });
    return {};
}

void Client::submitModal(const QJsonObject &modal, Snowflake channelId, const QList<std::pair<QString, QString>> &values)
{
    const Channel *c = store->channel(channelId);
    if (!c)
        return;
    // each field back in a row of its own, as the form had them
    QJsonArray rows;
    for (const auto &[id, value] : values)
        rows << QJsonObject { { str("type"), 1 },
                              { str("components"), QJsonArray { QJsonObject { { str("type"), 4 }, { str("custom_id"), id }, { str("value"), value } } } } };
    const QString appId = modal.value(str("application")).toObject().value(str("id")).toString();
    QJsonObject body { { str("type"), 5 },
                       { str("application_id"), appId },
                       { str("channel_id"), QString::number(channelId) },
                       { str("session_id"), gateway.session() },
                       { str("nonce"), QString::number(snowflakeNow(nonceSeq++)) },
                       { str("data"), QJsonObject { { str("id"), modal.value(str("id")) },
                                                    { str("custom_id"), modal.value(str("custom_id")) },
                                                    { str("components"), rows } } } };
    if (c->guildId)
        body.insert(str("guild_id"), QString::number(c->guildId));
    rest.post(QStringLiteral("/interactions"), QJsonDocument(body).toJson(QJsonDocument::Compact), [this](const RestReply &r) {
        if (!r.ok())
            emit requestFailed(tr("The form didn't go through: %1").arg(r.error));
    });
}

void Client::runAppCommand(Snowflake channelId, const AppCommand &cmd, Snowflake targetId)
{
    const Channel *c = store->channel(channelId);
    if (!c)
        return;
    // a user or message command: no options, only what it was used on
    QJsonObject body { { str("type"), 2 },
                       { str("application_id"), QString::number(cmd.applicationId) },
                       { str("channel_id"), QString::number(channelId) },
                       { str("session_id"), gateway.session() },
                       { str("nonce"), QString::number(snowflakeNow(nonceSeq++)) },
                       { str("data"), QJsonObject { { str("version"), cmd.raw.value(str("version")) },
                                                    { str("id"), QString::number(cmd.id) },
                                                    { str("name"), cmd.name },
                                                    { str("type"), cmd.type },
                                                    { str("target_id"), QString::number(targetId) },
                                                    { str("application_command"), cmd.raw },
                                                    { str("options"), QJsonArray() } } } };
    if (c->guildId)
        body.insert(str("guild_id"), QString::number(c->guildId));
    rest.post(QStringLiteral("/interactions"), QJsonDocument(body).toJson(QJsonDocument::Compact), [this](const RestReply &r) {
        if (!r.ok())
            emit requestFailed(tr("The app didn't take that: %1").arg(r.error));
    });
}

void Client::useComponent(Snowflake channelId, Snowflake messageId, int row, int index, const QStringList &values)
{
    const Message *m = store->message(channelId, messageId);
    const Channel *c = store->channel(channelId);
    if (!m || !c || row >= m->components.size() || index >= m->components.at(row).size() || !m->applicationId)
        return;
    const Component &comp = m->components.at(row).at(index);
    // the bot hears about it (type 3, a message component), and answers by editing or posting
    QList<json::Field> data { { "component_type", comp.type }, { "custom_id", comp.customId } };
    if (comp.type != 2) {
        QList<json::Raw> vals;
        for (const QString &v : values)
            vals << json::Raw(v);
        data << json::Field { "type", comp.type } << json::Field { "values", json::array(vals) };
    }
    const QString nonce = QString::number(snowflakeNow(nonceSeq++));
    QList<json::Field> body { { "type", 3 },
                              { "nonce", nonce },
                              { "channel_id", QString::number(channelId) },
                              { "message_flags", m->flags },
                              { "message_id", QString::number(messageId) },
                              { "application_id", QString::number(m->applicationId) },
                              { "session_id", gateway.session() },
                              { "data", json::object(data) } };
    if (c->guildId)
        body << json::Field { "guild_id", QString::number(c->guildId) };
    rest.post(QStringLiteral("/interactions"), json::object(body).text, [this](const RestReply &r) {
        if (!r.ok())
            emit requestFailed(tr("The bot didn't take that: %1").arg(r.error));
    });
}

void Client::votePoll(Snowflake channelId, Snowflake messageId, const QList<int> &answerIds)
{
    // the whole of our vote, every time: an empty list takes it back. the gateway brings the counts
    QList<json::Raw> ids;
    for (int id : answerIds)
        ids << json::Raw(QString::number(id));
    rest.put(QStringLiteral("/channels/%1/polls/%2/answers/@me").arg(channelId).arg(messageId),
             json::object({ { "answer_ids", json::array(ids) } }).text, [this](const RestReply &r) {
                 if (!r.ok())
                     emit requestFailed(tr("Couldn't vote: %1").arg(r.error));
             });
}

void Client::stopWatching(const QString &key)
{
    if (!watching.remove(key))
        return;
    gateway.deleteStream(key);
    emit streamEnded(key, QStringLiteral("user_requested"));
}

void Client::streamMaybeReady(const QString &key)
{
    auto it = watching.find(key);
    if (it == watching.end() || !it->rtcServerId || it->endpoint.isEmpty() || it->token.isEmpty())
        return;
    VoiceServer s = *it;
    s.sessionId = voiceSessionId.isEmpty() ? gateway.session() : voiceSessionId;
    // each update is a new connection
    it->token.clear();
    emit streamServerReady(s);
}

void Client::leaveVoice()
{
    if (!voiceChannelId)
        return;
    // streams are watched from inside the call, they end with it
    for (const QString &key : watching.keys())
        stopWatching(key);
    gateway.updateVoiceState(voiceGuildId, 0, voiceMute, voiceDeaf);
    voiceVideo = false;
    voiceChannelId = 0;
    voiceGuildId = 0;
    voiceSessionId.clear();
    voiceServer = {};
    emit voiceEnded();
}

void Client::setVoiceVideo(bool on)
{
    voiceVideo = on;
    if (voiceChannelId)
        gateway.updateVoiceState(voiceGuildId, voiceChannelId, voiceMute, voiceDeaf, voiceVideo);
}

void Client::setVoiceMuted(bool mute, bool deaf)
{
    // deafened means muted too, as in discord
    voiceMute = mute || deaf;
    voiceDeaf = deaf;
    if (voiceChannelId)
        gateway.updateVoiceState(voiceGuildId, voiceChannelId, voiceMute, voiceDeaf, voiceVideo);
}

void Client::handleOwnVoiceState(const QJsonObject &d)
{
    const Snowflake channelId = json::id(d.value(str("channel_id")));
    // each of our devices has its own session. the voice state is one per account though: a call
    // joined on the phone takes it from here, the phone hanging up says nothing about ours
    const QString sessionId = d.value(str("session_id")).toString();
    const bool ours = voiceSessionId.isEmpty() || sessionId.isEmpty() || sessionId == voiceSessionId || sessionId == gateway.session();
    if (!ours) {
        if (channelId && voiceChannelId) {
            voiceChannelId = 0;
            voiceGuildId = 0;
            voiceSessionId.clear();
            voiceServer = {};
            emit voiceEnded();
            emit voiceTakenOver();
        }
        return;
    }
    if (!channelId) {
        // disconnected by a moderator, the channel deleted, or our own leave coming back
        for (const QString &key : watching.keys()) {
            watching.remove(key);
            emit streamEnded(key, QStringLiteral("stream_ended"));
        }
        if (voiceChannelId) {
            voiceChannelId = 0;
            voiceGuildId = 0;
            voiceSessionId.clear();
            voiceServer = {};
            emit voiceEnded();
        }
        return;
    }
    if (!voiceChannelId)
        return; // another device of ours is in a call, not this one
    // moved to another channel by a moderator
    voiceChannelId = channelId;
    voiceSessionId = sessionId;
    voiceMute = d.value(str("self_mute")).toBool();
    voiceDeaf = d.value(str("self_deaf")).toBool();
    voiceMaybeReady();
}

void Client::voiceMaybeReady()
{
    // both halves: where to connect, and the session that's allowed to
    if (!voiceChannelId || voiceSessionId.isEmpty() || voiceServer.endpoint.isEmpty() || voiceServer.token.isEmpty())
        return;
    VoiceServer s = voiceServer;
    s.channelId = voiceChannelId;
    s.userId = store->selfId;
    s.sessionId = voiceSessionId;
    // each update is a new connection, don't make it twice for the same one
    voiceServer.token.clear();
    emit voiceServerReady(s);
}

void Client::handleVoiceServer(const QJsonObject &d)
{
    if (!voiceChannelId)
        return;
    // a null endpoint means the voice server went away, another update follows when there's a new one
    voiceServer.guildId = json::id(d.value(str("guild_id")));
    voiceServer.endpoint = d.value(str("endpoint")).toString();
    voiceServer.token = d.value(str("token")).toString();
    voiceMaybeReady();
}

bool Client::mentionsUs(const Message &m, Snowflake guildId) const
{
    if (m.mentionsDirect)
        return true;
    // our own highlight words, as whole words
    static QString words;
    static QRegularExpression pattern;
    const QString now = Prefs::instance().value(Prefs::HighlightWords).toString();
    if (now != words) {
        words = now;
        QStringList parts;
        for (const QString &w : now.split(QLatin1Char(','), Qt::SkipEmptyParts))
            if (!w.trimmed().isEmpty())
                parts << QRegularExpression::escape(w.trimmed());
        pattern = parts.isEmpty() ? QRegularExpression()
                                  : QRegularExpression(QStringLiteral("(?<![\\w])(?:%1)(?![\\w])").arg(parts.join(QLatin1Char('|'))),
                                                       QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    }
    if (m.authorId != store->selfId && !pattern.pattern().isEmpty() && pattern.match(m.content).hasMatch())
        return true;
    if (!guildId)
        return m.mentionsEveryone;
    const Guild g = store->guilds.value(guildId);
    if (m.mentionsEveryone && !g.suppressEveryone)
        return true;
    if (m.mentionRoles.isEmpty() || g.suppressRoles)
        return false;
    const auto members = store->members.constFind(guildId);
    if (members == store->members.constEnd())
        return false;
    const auto me = members->constFind(store->selfId);
    if (me == members->constEnd())
        return false;
    for (Snowflake r : m.mentionRoles)
        if (me->roles.contains(r))
            return true;
    return false;
}

bool Client::canManageThreads(Snowflake channelId) const
{
    const Channel *c = store->channel(channelId);
    if (c && c->kind == ChannelKind::Thread)
        c = store->channel(c->parentId);
    if (!c || !c->guildId)
        return false;
    const auto g = store->guilds.constFind(c->guildId);
    return g != store->guilds.constEnd() && (permissions(*g, *c) & PermManageThreads);
}

QString Client::cantJoinVoice(Snowflake channelId) const
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->guildId)
        return {}; // dm calls: anyone in the dm
    const auto g = store->guilds.constFind(c->guildId);
    if (g == store->guilds.constEnd())
        return {};
    const quint64 perms = permissions(*g, *c);
    if (!(perms & PermConnect))
        return tr("You don't have permission to join %1.").arg(c->name);
    // full, unless we may move people (then discord lets us in anyway)
    if (c->userLimit && c->voiceUsers.size() >= c->userLimit && !c->voiceUsers.contains(store->selfId) && !(perms & PermMoveMembers))
        return tr("%1 is full (%2 of %2).").arg(c->name).arg(c->userLimit);
    return {};
}

bool Client::slowmodeExempt(Snowflake channelId) const
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->guildId)
        return true;
    // a thread's slowmode is its own, who skips it goes by the parent
    if (c->kind == ChannelKind::Thread)
        if (const Channel *parent = store->channel(c->parentId))
            c = parent;
    const auto g = store->guilds.constFind(c->guildId);
    return g != store->guilds.constEnd() && (permissions(*g, *c) & (PermManageMessages | PermManageChannels | PermBypassSlowmode));
}

void Client::startSlowmode(Snowflake channelId, const QDateTime &until)
{
    if (until <= QDateTime::currentDateTimeUtc() || store->slowUntil.value(channelId) >= until)
        return;
    store->slowUntil.insert(channelId, until);
    emit slowmodeStarted(channelId);
}

bool Client::canManageMessages(Snowflake channelId) const
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->guildId)
        return false; // in dms only your own
    // threads go by their parent channel
    if (c->kind == ChannelKind::Thread)
        if (const Channel *parent = store->channel(c->parentId))
            c = parent;
    const auto g = store->guilds.constFind(c->guildId);
    return g != store->guilds.constEnd() && (permissions(*g, *c) & PermManageMessages);
}

void Client::dropPending(Snowflake channelId, const QString &nonce)
{
    auto it = store->messages.find(channelId);
    if (it == store->messages.end())
        return;
    for (qsizetype i = 0; i < it->size(); ++i) {
        const Message &m = it->at(i);
        if (m.pending && m.nonce == nonce) {
            const Snowflake localId = m.id;
            it->removeAt(i);
            emit messageRemoved(channelId, localId);
            return;
        }
    }
}

bool Client::tracksMessages(Snowflake channelId) const
{
    return store->historyLoaded.contains(channelId) || loading.contains(channelId);
}

void Client::handleMessageCreate(const QJsonObject &d)
{
    const Snowflake channelId = json::id(d.value(str("channel_id")));
    auto c = store->channels.find(channelId);
    if (c == store->channels.end())
        return;

    const QJsonObject author = d.value(str("author")).toObject();
    storeUser(author);
    for (const QJsonValue &m : d.value(str("mentions")).toArray())
        storeUser(m.toObject());
    if (c->guildId && d.contains(str("member"))) {
        // the member object here leaves out the user, it's the author
        QJsonObject member = d.value(str("member")).toObject();
        member.insert(str("user"), author);
        storeMember(c->guildId, member);
    }

    storeMessageThread(d);
    Message m = json::message(d, store->selfId);
    m.mentionsMe = mentionsUs(m, c->guildId);
    emit messageCreated(m);
    // their message is what they were typing
    stopTyping(channelId, m.authorId);
    c->lastMessageId = qMax(c->lastMessageId, m.id);
    // with marking read on view off, what comes in on screen stays unread until esc
    // and looking at an older stretch, new ones aren't on screen either
    const bool watching = (channelId == active || alsoShown.contains(channelId)) && windowActive && pref(Prefs::MarkReadOnView)
                          && !store->detached.contains(channelId)
                          && !heldUnread.contains(channelId);
    if (m.authorId == store->selfId) {
        // discord counts our own messages as read
        c->lastReadId = c->lastMessageId;
        // sent from here or another device, slowmode runs from when it was posted
        if (c->slowmode && (m.type == 0 || m.type == 19) && !slowmodeExempt(channelId))
            startSlowmode(channelId, m.timestamp.addSecs(c->slowmode));
    } else if (!watching) {
        ++c->unread;
        if (m.mentionsMe && !c->muted)
            ++c->mentions;
    }
    if (c->isDm()) {
        store->dmOrder.removeOne(channelId);
        store->dmOrder.prepend(channelId);
    }
    emit channelStateChanged(channelId);
    if (watching && m.authorId != store->selfId)
        markRead(channelId, false);
    if (m.authorId != store->selfId && !c->muted && store->relationships.value(m.authorId) != Relationship::Blocked) {
        bool notable = c->isDm();
        if (!notable) {
            const Guild &g = store->guilds.value(c->guildId);
            // "nothing" is nothing. a muted server still tells about mentions, like the official client
            const int level = g.notifyLevel();
            notable = level != 2 && (m.mentionsMe || (level == 0 && !g.muted));
        }
        if (notable)
            emit notableMessage(m);
    }

    // looking at an older stretch: a new message doesn't belong at its end, there's a gap
    if (!tracksMessages(channelId) || store->detached.contains(channelId))
        return;
    if (m.authorId == store->selfId && !m.nonce.isEmpty())
        dropPending(channelId, m.nonce);
    QList<Message> &list = store->messages[channelId];
    for (const Message &existing : std::as_const(list))
        if (existing.id == m.id)
            return;
    // our messages still in flight stay at the bottom
    qsizetype at = list.size();
    while (at > 0 && list.at(at - 1).pending)
        --at;
    list.insert(at, m);
    emit messageAdded(channelId, m.id);
}

void Client::handleMessageUpdate(const QJsonObject &d)
{
    const Snowflake channelId = json::id(d.value(str("channel_id")));
    const Snowflake id = json::id(d.value(str("id")));
    Message *m = store->messageMut(channelId, id);
    if (!m)
        return;
    storeUser(d.value(str("author")).toObject());
    storeMessageThread(d);
    if (m->deleted)
        return; // what it said when it went is what the log keeps
    const QString before = m->content;
    json::applyMessageUpdate(*m, d, store->selfId);
    // someone else changed what it says: the log keeps the old text
    if (m->authorId != store->selfId && m->content != before && !before.isEmpty())
        logToFile(*m, false, before);
    if (pref(Prefs::KeepEdits) && m->authorId != store->selfId && m->content != before && !before.isEmpty()) {
        m->previous << std::pair { QDateTime::currentDateTimeUtc(), before };
        store->editLog.insert(m->id, m->previous);
    }
    if (const Channel *ch = store->channel(m->channelId))
        m->mentionsMe = mentionsUs(*m, ch->guildId);
    emit messageChanged(channelId, id);
}

void Client::handleMessageDelete(Snowflake channelId, Snowflake messageId, bool fromDiscord)
{
    auto list = store->messages.find(channelId);
    if (list == store->messages.end())
        return;
    for (qsizetype i = 0; i < list->size(); ++i) {
        Message &m = (*list)[i];
        if (m.id != messageId)
            continue;
        if (fromDiscord && m.authorId != store->selfId && !m.pending && !m.deleted)
            logToFile(m, true, {});
        // someone else took it back: the log keeps it, marked, for this run
        if (fromDiscord && pref(Prefs::KeepDeleted) && m.authorId != store->selfId && !m.pending && !m.deleted) {
            m.deleted = true;
            store->deletedLog[channelId].insert(messageId, m);
            emit messageChanged(channelId, messageId);
            return;
        }
        list->removeAt(i);
        emit messageRemoved(channelId, messageId);
        return;
    }
}

void Client::logToFile(const Message &m, bool deleted, const QString &before)
{
    if (!pref(Prefs::SaveMessageLog))
        return;
    const Channel *c = store->channel(m.channelId);
    messagelog::Entry e;
    e.when = QDateTime::currentDateTimeUtc();
    e.deleted = deleted;
    e.channelId = m.channelId;
    e.messageId = m.id;
    e.authorId = m.authorId;
    e.guildId = c ? c->guildId : 0;
    e.guild = e.guildId ? store->guilds.value(e.guildId).name : QString();
    e.channel = store->channelTitle(m.channelId);
    e.author = store->nameIn(e.guildId, m.authorId);
    e.content = m.content;
    e.before = before;
    for (const Attachment &a : m.attachments)
        e.attachments << a.url;
    messagelog::append(store->selfId, e);
    emit messageLogged(e);
}

void Client::forgetDeleted(Snowflake channelId, Snowflake messageId)
{
    if (auto log = store->deletedLog.find(channelId); log != store->deletedLog.end())
        log->remove(messageId);
    handleMessageDelete(channelId, messageId);
}

void Client::restoreLog(Snowflake channelId)
{
    QList<Message> &list = store->messages[channelId];
    for (Message &m : list)
        if (const auto it = store->editLog.constFind(m.id); it != store->editLog.constEnd())
            m.previous = *it;
    const auto log = store->deletedLog.constFind(channelId);
    if (log == store->deletedLog.constEnd() || log->isEmpty() || list.isEmpty())
        return;
    // the ones that belong in the stretch the list covers, up to the newest if it reaches the present
    const Snowflake first = list.first().id;
    const Snowflake last = store->detached.contains(channelId) ? list.last().id : std::numeric_limits<Snowflake>::max();
    for (auto it = log->constBegin(); it != log->constEnd(); ++it) {
        if (it.key() < first || it.key() > last)
            continue;
        qsizetype at = list.size();
        while (at > 0 && (list.at(at - 1).pending || list.at(at - 1).id > it.key()))
            --at;
        if (at > 0 && list.at(at - 1).id == it.key())
            continue;
        list.insert(at, it.value());
    }
}

void Client::fetchHistory(Snowflake channelId)
{
    if (loading.contains(channelId))
        return;
    loading.insert(channelId);
    const quint64 mine = attempt;
    const quint64 ourSession = session;
    const int pageSize = historyPage();
    const quint64 token = ++historyToken[channelId];
    const QString path = QStringLiteral("/channels/%1/messages?limit=%2").arg(channelId).arg(pageSize);
    rest.get(path, [this, channelId, mine, ourSession, pageSize, token](const RestReply &r) {
        // logged out or into another account since, or a new session started and asked again
        if (attempt != mine || session != ourSession)
            return;
        // a jump replaced the list since this was asked for
        if (historyToken.value(channelId) != token)
            return;
        loading.remove(channelId);
        if (!r.ok())
            return;

        const QJsonArray arr = r.json.array();
        QList<Snowflake> people; // whose server nickname and color we'll want
        QList<Message> page = readPage(arr, people);
        if (arr.size() < pageSize)
            store->historyComplete.insert(channelId);

        // keep anything the gateway delivered while the request was in flight
        auto &list = store->messages[channelId];
        const Snowflake newest = page.isEmpty() ? 0 : page.last().id;
        for (const Message &m : std::as_const(list))
            if (m.id > newest)
                page << m;
        list = page;
        store->historyLoaded.insert(channelId);
        store->detached.remove(channelId);
        restoreLog(channelId);
        emit historyLoaded(channelId);

        if (const Channel *c = store->channel(channelId); c && c->guildId)
            requestMissingMembers(c->guildId, people);
    });
}

QList<Message> Client::readPage(const QJsonArray &arr, QList<Snowflake> &people)
{
    QList<Message> page;
    page.reserve(arr.size());
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        const QJsonObject author = o.value(str("author")).toObject();
        storeUser(author);
        people << json::id(author.value(str("id")));
        for (const QJsonValue &m : o.value(str("mentions")).toArray()) {
            storeUser(m.toObject());
            people << json::id(m.toObject().value(str("id")));
        }
        const QJsonObject replied = o.value(str("referenced_message")).toObject().value(str("author")).toObject();
        storeUser(replied);
        people << json::id(replied.value(str("id")));
        storeMessageThread(o);
        Message m = json::message(o, store->selfId);
        if (const Channel *ch = store->channel(m.channelId))
            m.mentionsMe = mentionsUs(m, ch->guildId);
        page.prepend(m); // the api sends newest first
    }
    return page;
}

void Client::loadOlder(Snowflake channelId)
{
    if (loadingOlder.contains(channelId))
        return; // answered when that one finishes
    const QList<Message> &have = store->messages.value(channelId);
    // not loaded yet, at the start already, or only our own unconfirmed ones to page back from
    if (!store->historyLoaded.contains(channelId) || store->historyComplete.contains(channelId)
        || loading.contains(channelId) || have.isEmpty() || have.first().pending || !have.first().sendError.isEmpty()) {
        emit olderLoaded(channelId);
        return;
    }
    const Snowflake before = have.first().id;

    loadingOlder.insert(channelId);
    const quint64 mine = attempt;
    const quint64 ourSession = session;
    const int pageSize = historyPage();
    const QString path =
        QStringLiteral("/channels/%1/messages?before=%2&limit=%3").arg(channelId).arg(before).arg(pageSize);
    rest.get(path, [this, channelId, before, mine, ourSession, pageSize](const RestReply &r) {
        // a new session cleared the list this page would go in front of, and answered the view
        if (attempt != mine || session != ourSession)
            return;
        loadingOlder.remove(channelId);
        if (!r.ok()) {
            emit requestFailed(tr("Couldn't load older messages: %1").arg(r.error));
            emit olderLoaded(channelId);
            return;
        }

        const QJsonArray arr = r.json.array();
        QList<Snowflake> people;
        QList<Message> page = readPage(arr, people);
        if (arr.size() < pageSize)
            store->historyComplete.insert(channelId);

        // only what's really older than what we have, in case the list moved meanwhile
        QList<Message> &list = store->messages[channelId];
        const Snowflake oldest = list.isEmpty() ? before : qMin(before, list.first().id);
        page.removeIf([oldest](const Message &m) { return m.id >= oldest; });
        list = page + list;
        restoreLog(channelId);
        emit olderLoaded(channelId);

        if (const Channel *c = store->channel(channelId); c && c->guildId)
            requestMissingMembers(c->guildId, people);
    });
}

void Client::setMuted(Snowflake guildId, Snowflake channelId, int seconds)
{
    const bool mute = seconds != 0;
    // what it was, to put back if discord says no
    bool before = false;
    if (channelId) {
        auto c = store->channels.find(channelId);
        if (c == store->channels.end())
            return;
        before = c->muted;
        c->muted = mute;
    } else {
        auto g = store->guilds.find(guildId);
        if (g == store->guilds.end())
            return;
        before = g->muted;
        g->muted = mute;
    }
    const Snowflake key = channelId ? channelId : guildId;
    muteUntil.remove(key);
    emit structureChanged();

    // a timed mute lifts itself here too, discord only tells other sessions when it changes
    if (seconds > 0) {
        const qint64 until = QDateTime::currentMSecsSinceEpoch() + qint64(seconds) * 1000;
        muteUntil.insert(key, until);
        QTimer::singleShot(qint64(seconds) * 1000 + 500, this, [this, key, until, guildId, channelId] {
            if (muteUntil.value(key) != until)
                return; // changed since
            muteUntil.remove(key);
            if (channelId) {
                if (auto c = store->channels.find(channelId); c != store->channels.end())
                    c->muted = false;
            } else if (auto g = store->guilds.find(guildId); g != store->guilds.end()) {
                g->muted = false;
            }
            emit structureChanged();
        });
    }

    const json::Raw config = seconds > 0
        ? json::object({ { "selected_time_window", seconds },
                         { "end_time", QDateTime::currentDateTimeUtc().addSecs(seconds).toString(Qt::ISODateWithMs) } })
        : seconds < 0 ? json::object({ { "selected_time_window", -1 }, { "end_time", nullptr } })
                      : json::Raw(nullptr);
    const json::Raw muteJson = json::object({ { "muted", mute }, { "mute_config", config } });
    const QByteArray channelKey = json::idString(channelId).toUtf8();
    const QByteArray body = channelId
        ? json::object({ { "channel_overrides", json::object({ { channelKey.constData(), muteJson } }) } }).text
        : muteJson.text;
    const QString where = guildId ? QString::number(guildId) : QStringLiteral("@me");
    const quint64 mine = attempt;
    rest.patch(QStringLiteral("/users/@me/guilds/%1/settings").arg(where), body,
               [this, mine, guildId, channelId, before, key](const RestReply &r) {
                   if (attempt != mine || r.ok())
                       return;
                   muteUntil.remove(key);
                   if (channelId) {
                       if (auto c = store->channels.find(channelId); c != store->channels.end())
                           c->muted = before;
                   } else if (auto g = store->guilds.find(guildId); g != store->guilds.end()) {
                       g->muted = before;
                   }
                   emit structureChanged();
                   emit requestFailed(tr("Couldn't change the mute: %1").arg(r.error));
               });
}

void Client::setNotifyLevel(Snowflake guildId, int level)
{
    auto g = store->guilds.find(guildId);
    if (g == store->guilds.end() || level < 0 || level > 2)
        return;
    const int before = g->notify;
    g->notify = level;
    const quint64 mine = attempt;
    rest.patch(QStringLiteral("/users/@me/guilds/%1/settings").arg(guildId), json::object({ { "message_notifications", level } }).text,
               [this, mine, guildId, before](const RestReply &r) {
                   if (attempt != mine || r.ok())
                       return;
                   if (auto g = store->guilds.find(guildId); g != store->guilds.end())
                       g->notify = before;
                   emit requestFailed(tr("Couldn't change notifications: %1").arg(r.error));
               });
}

void Client::setSuppress(Snowflake guildId, bool everyone, bool roles)
{
    auto g = store->guilds.find(guildId);
    if (g == store->guilds.end())
        return;
    const std::pair<bool, bool> before { g->suppressEveryone, g->suppressRoles };
    g->suppressEveryone = everyone;
    g->suppressRoles = roles;
    const quint64 mine = attempt;
    rest.patch(QStringLiteral("/users/@me/guilds/%1/settings").arg(guildId),
               json::object({ { "suppress_everyone", everyone }, { "suppress_roles", roles } }).text,
               [this, mine, guildId, before](const RestReply &r) {
                   if (attempt != mine || r.ok())
                       return;
                   if (auto g = store->guilds.find(guildId); g != store->guilds.end()) {
                       g->suppressEveryone = before.first;
                       g->suppressRoles = before.second;
                   }
                   emit requestFailed(tr("Couldn't change notifications: %1").arg(r.error));
               });
}

void Client::createInvite(Snowflake channelId, int maxAge, std::function<void(const QString &, const QString &)> done)
{
    const quint64 mine = attempt;
    rest.post(QStringLiteral("/channels/%1/invites").arg(channelId),
              json::object({ { "max_age", maxAge }, { "max_uses", 0 }, { "target_type", nullptr }, { "temporary", false }, { "flags", 0 } }).text,
              [this, mine, done](const RestReply &r) {
                  if (attempt != mine)
                      return;
                  const QString code = r.json.object().value(str("code")).toString();
                  done(r.ok() ? code : QString(), r.ok() ? QString() : r.error);
              });
}

void Client::closeDm(Snowflake channelId)
{
    const quint64 mine = attempt;
    rest.del(QStringLiteral("/channels/%1").arg(channelId), [this, mine, channelId](const RestReply &r) {
        if (attempt != mine)
            return;
        if (!r.ok()) {
            emit requestFailed(tr("Couldn't close the conversation: %1").arg(r.error));
            return;
        }
        // CHANNEL_DELETE says the same, whichever comes first
        handleChannelDelete(QJsonObject { { str("id"), json::idString(channelId) } });
    });
}

namespace {

// discord asks for a captcha before some friend requests, which only its own app can show
QString relationshipError(const RestReply &r)
{
    if (r.json.object().contains(QLatin1String("captcha_key")))
        return Client::tr("Discord wants a captcha for this, try it from the Discord app");
    return r.error;
}

} // namespace

void Client::addFriend(Snowflake userId)
{
    const quint64 mine = attempt;
    rest.put(QStringLiteral("/users/@me/relationships/%1").arg(userId), QByteArrayLiteral("{}"), [this, mine](const RestReply &r) {
        if (attempt == mine && !r.ok())
            emit requestFailed(tr("Couldn't send the friend request: %1").arg(relationshipError(r)));
    });
}

void Client::sendFriendRequest(const QString &username, std::function<void(bool, const QString &)> done)
{
    // usernames are lowercase now, an old style name#1234 still has its number
    QString name = username.trimmed();
    if (name.startsWith(QLatin1Char('@')))
        name.remove(0, 1);
    QJsonObject body { { str("username"), name }, { str("discriminator"), QJsonValue::Null } };
    const qsizetype hash = name.lastIndexOf(QLatin1Char('#'));
    if (hash > 0 && name.size() - hash == 5) {
        body[str("username")] = name.left(hash);
        body[str("discriminator")] = name.mid(hash + 1);
    }
    const quint64 mine = attempt;
    rest.post(QStringLiteral("/users/@me/relationships"), QJsonDocument(body).toJson(QJsonDocument::Compact),
              [this, mine, done](const RestReply &r) {
                  if (attempt != mine)
                      return;
                  done(r.ok(), r.ok() ? QString() : relationshipError(r));
              });
}

void Client::removeRelationship(Snowflake userId)
{
    const quint64 mine = attempt;
    rest.del(QStringLiteral("/users/@me/relationships/%1").arg(userId), [this, mine, userId](const RestReply &r) {
        if (attempt != mine)
            return;
        if (!r.ok()) {
            emit requestFailed(tr("Couldn't do that: %1").arg(r.error));
            return;
        }
        // RELATIONSHIP_REMOVE says the same
        if (store->relationships.remove(userId))
            emit relationshipsChanged();
    });
}

void Client::blockUser(Snowflake userId)
{
    const quint64 mine = attempt;
    rest.put(QStringLiteral("/users/@me/relationships/%1").arg(userId), QByteArrayLiteral("{\"type\":2}"), [this, mine](const RestReply &r) {
        if (attempt == mine && !r.ok())
            emit requestFailed(tr("Couldn't block them: %1").arg(r.error));
    });
}

void Client::storeRelationship(const QJsonObject &r)
{
    // the user comes along, or is in READY's users
    storeUser(r.value(str("user")).toObject());
    Snowflake id = json::id(r.value(str("id")));
    if (!id)
        id = json::id(r.value(str("user_id")));
    const int type = r.value(str("type")).toInt();
    if (!id)
        return;
    if (type >= 1 && type <= 4)
        store->relationships.insert(id, Relationship(type));
    else
        store->relationships.remove(id);
}

void Client::leaveGuild(Snowflake guildId)
{
    // GUILD_DELETE takes it away once discord has done it
    const quint64 mine = attempt;
    rest.del(QStringLiteral("/users/@me/guilds/%1").arg(guildId), [this, mine](const RestReply &r) {
        if (attempt == mine && !r.ok())
            emit requestFailed(tr("Couldn't leave the server: %1").arg(r.error));
    });
}

void Client::jumpTo(Snowflake channelId, Snowflake messageId)
{
    if (!store->channel(channelId))
        return;
    if (store->message(channelId, messageId)) {
        emit jumped(channelId, messageId);
        return;
    }
    const int pageSize = historyPage();
    const quint64 mine = attempt;
    const quint64 ourSession = session;
    // the newest page may still be on its way, this answer wins over it
    const quint64 token = ++historyToken[channelId];
    rest.get(QStringLiteral("/channels/%1/messages?around=%2&limit=%3").arg(channelId).arg(messageId).arg(pageSize),
             [this, channelId, messageId, mine, ourSession, pageSize, token](const RestReply &r) {
                 if (attempt != mine || session != ourSession || historyToken.value(channelId) != token)
                     return;
                 if (!r.ok()) {
                     emit requestFailed(tr("Couldn't load that message: %1").arg(r.error));
                     return;
                 }
                 QList<Snowflake> people;
                 const QJsonArray arr = r.json.array();
                 QList<Message> page = readPage(arr, people);
                 auto &list = store->messages[channelId];
                 // around the newest one? then it joins up with the present after all
                 const Channel *c = store->channel(channelId);
                 const bool reachesPresent = c && !page.isEmpty() && page.last().id >= c->lastMessageId;
                 list = page;
                 loading.remove(channelId);
                 store->historyLoaded.insert(channelId);
                 store->historyComplete.remove(channelId);
                 if (arr.size() < pageSize / 2)
                     store->historyComplete.insert(channelId); // not even half a page before it: that's the start
                 if (reachesPresent)
                     store->detached.remove(channelId);
                 else
                     store->detached.insert(channelId);
                 restoreLog(channelId);
                 emit historyLoaded(channelId);
                 emit jumped(channelId, messageId);
                 if (c && c->guildId)
                     requestMissingMembers(c->guildId, people);
             });
}

void Client::fetchPins(Snowflake channelId, std::function<void(const QList<Message> &, const QString &)> done)
{
    const quint64 mine = attempt;
    rest.get(QStringLiteral("/channels/%1/messages/pins?limit=50").arg(channelId), [this, mine, done](const RestReply &r) {
        if (attempt != mine)
            return;
        if (!r.ok()) {
            done({}, r.error);
            return;
        }
        // { items: [{ message, pinned_at }] }, or a plain array from the older endpoint's shape
        QJsonArray raw;
        if (r.json.isArray()) {
            raw = r.json.array();
        } else {
            for (const QJsonValue &v : r.json.object().value(str("items")).toArray())
                raw.append(v.toObject().value(str("message")));
        }
        QList<Snowflake> people;
        QList<Message> pins = readPage(raw, people); // oldest first now
        std::reverse(pins.begin(), pins.end());
        done(pins, {});
    });
}

void Client::searchMessages(Snowflake channelId, const QString &query, int offset, std::function<void(const SearchResult &)> done)
{
    const Channel *c = store->channel(channelId);
    if (!c) {
        done(SearchResult { {}, 0, tr("Nothing to search in.") });
        return;
    }
    // a thread searches its server like any channel
    const Snowflake guildId = c->guildId;
    QUrlQuery q;
    QStringList words;
    // someone we know by username, display name or nick
    const auto person = [this, guildId](QString name) -> Snowflake {
        name.remove(QLatin1Char('@'));
        for (auto it = store->users.cbegin(); it != store->users.cend(); ++it)
            if (it->name.compare(name, Qt::CaseInsensitive) == 0 || it->displayName.compare(name, Qt::CaseInsensitive) == 0
                || (guildId && store->nameIn(guildId, it.key()).compare(name, Qt::CaseInsensitive) == 0))
                return it.key();
        return 0;
    };
    // the first id of a day (local time), discord's ids being times
    const auto dayId = [](const QDate &day) {
        const qint64 ms = QDateTime(day, QTime(0, 0)).toMSecsSinceEpoch() - 1420070400000LL;
        return QString::number(quint64(qMax<qint64>(0, ms)) << 22);
    };
    bool oldestFirst = false;
    for (const QString &word : query.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
        const QString lower = word.toLower();
        const auto date = [&](int skip) { return QDate::fromString(word.mid(skip), Qt::ISODate); };
        if (lower.startsWith(QLatin1String("mentions:")) && word.size() > 9) {
            if (const Snowflake who = person(word.mid(9)))
                q.addQueryItem(QStringLiteral("mentions"), json::idString(who));
            else
                words << word;
        } else if (lower.startsWith(QLatin1String("before:")) && date(7).isValid()) {
            q.addQueryItem(QStringLiteral("max_id"), dayId(date(7)));
        } else if (lower.startsWith(QLatin1String("after:")) && date(6).isValid()) {
            q.addQueryItem(QStringLiteral("min_id"), dayId(date(6).addDays(1)));
        } else if (lower.startsWith(QLatin1String("during:")) && date(7).isValid()) {
            q.addQueryItem(QStringLiteral("min_id"), dayId(date(7)));
            q.addQueryItem(QStringLiteral("max_id"), dayId(date(7).addDays(1)));
        } else if (lower == QLatin1String("pinned:true") || lower == QLatin1String("is:pinned")) {
            q.addQueryItem(QStringLiteral("pinned"), QStringLiteral("true"));
        } else if (lower == QLatin1String("sort:oldest")) {
            oldestFirst = true;
        } else if (lower.startsWith(QLatin1String("has:")) && word.size() > 4) {
            q.addQueryItem(QStringLiteral("has"), lower.mid(4));
        } else if (lower.startsWith(QLatin1String("in:")) && guildId) {
            // a channel of this server by name, with or without the #
            QString name = word.mid(3);
            if (name.startsWith(QLatin1Char('#')))
                name = name.mid(1);
            Snowflake found = 0;
            for (Snowflake id : store->guilds.value(guildId).channels)
                if (const Channel *ch = store->channel(id); ch && ch->name.compare(name, Qt::CaseInsensitive) == 0)
                    found = id;
            if (found)
                q.addQueryItem(QStringLiteral("channel_id"), json::idString(found));
            else
                words << word;
        } else if (lower.startsWith(QLatin1String("from:"))) {
            if (const Snowflake found = person(word.mid(5)))
                q.addQueryItem(QStringLiteral("author_id"), json::idString(found));
            else
                words << word;
        } else {
            words << word;
        }
    }
    if (!words.isEmpty())
        q.addQueryItem(QStringLiteral("content"), words.join(QLatin1Char(' ')));
    q.addQueryItem(QStringLiteral("sort_by"), QStringLiteral("timestamp"));
    q.addQueryItem(QStringLiteral("sort_order"), oldestFirst ? QStringLiteral("asc") : QStringLiteral("desc"));
    if (offset > 0)
        q.addQueryItem(QStringLiteral("offset"), QString::number(offset));
    const QString base = guildId ? QStringLiteral("/guilds/%1/messages/search").arg(guildId)
                                 : QStringLiteral("/channels/%1/messages/search").arg(channelId);
    runSearch(base + QLatin1Char('?') + q.toString(QUrl::FullyEncoded), std::move(done), 0);
}

void Client::runSearch(const QString &path, std::function<void(const SearchResult &)> done, int tries)
{
    const quint64 mine = attempt;
    rest.get(path, [=, this](const RestReply &r) {
        if (attempt != mine)
            return;
        SearchResult result;
        // 202: still indexing, and it says when to ask again
        if (r.status == 202) {
            if (tries < 3) {
                const double wait = qBound(1.0, r.json.object().value(str("retry_after")).toDouble(1.0), 10.0);
                QTimer::singleShot(int(wait * 1000), this, [=, this] { runSearch(path, done, tries + 1); });
                return;
            }
            result.error = tr("Discord is still indexing, try again in a bit.");
            done(result);
            return;
        }
        if (!r.ok()) {
            result.error = r.error;
            done(result);
            return;
        }
        const QJsonObject o = r.json.object();
        // each hit comes as a list of one, the message
        QJsonArray hits;
        for (const QJsonValue &v : o.value(str("messages")).toArray()) {
            const QJsonValue first = v.isArray() ? v.toArray().first() : v;
            hits.append(first);
        }
        QList<Snowflake> people;
        result.messages = readPage(hits, people);
        std::reverse(result.messages.begin(), result.messages.end());
        result.messages.removeIf([this](const Message &m) { return !store->channel(m.channelId); });
        result.total = o.value(str("total_results")).toInt();
        done(result);
    });
}

void Client::fetchProfile(Snowflake userId, Snowflake guildId, std::function<void(const Profile &)> done)
{
    QString path = QStringLiteral("/users/%1/profile?with_mutual_guilds=true&with_mutual_friends=true").arg(userId);
    if (guildId)
        path += QStringLiteral("&guild_id=%1").arg(guildId);
    const quint64 mine = attempt;
    rest.get(path, [this, mine, done](const RestReply &r) {
        if (attempt != mine || !r.ok())
            return;
        const QJsonObject o = r.json.object();
        QString bio = o.value(str("guild_member_profile")).toObject().value(str("bio")).toString();
        if (bio.isEmpty())
            bio = o.value(str("user_profile")).toObject().value(str("bio")).toString();
        if (bio.isEmpty())
            bio = o.value(str("user")).toObject().value(str("bio")).toString();
        Profile p;
        p.bio = bio.trimmed();
        p.pronouns = o.value(str("guild_member_profile")).toObject().value(str("pronouns")).toString();
        if (p.pronouns.isEmpty())
            p.pronouns = o.value(str("user_profile")).toObject().value(str("pronouns")).toString();
        for (const QJsonValue &v : o.value(str("mutual_guilds")).toArray())
            p.mutualGuilds << json::id(v.toObject().value(str("id")));
        for (const QJsonValue &v : o.value(str("mutual_friends")).toArray()) {
            storeUser(v.toObject());
            p.mutualFriends << json::id(v.toObject().value(str("id")));
        }
        done(p);
    });
}

void Client::updateProfile(const QString &globalName, const QString &pronouns, const QString &bio, const QByteArray &avatarPng,
                           std::function<void(const QString &error)> done)
{
    // the name and picture are the account's, the rest is its profile
    QList<json::Field> account { { "global_name", globalName.trimmed().isEmpty() ? json::Raw(nullptr) : json::Raw(globalName.trimmed()) } };
    if (!avatarPng.isEmpty())
        account << json::Field { "avatar", QStringLiteral("data:image/png;base64,") + QString::fromLatin1(avatarPng.toBase64()) };
    const quint64 mine = attempt;
    rest.patch(QStringLiteral("/users/@me"), json::object(account).text, [this, mine, pronouns, bio, done](const RestReply &r) {
        if (attempt != mine)
            return;
        if (!r.ok()) {
            done(r.error);
            return;
        }
        storeUser(r.json.object());
        emit presenceChanged(store->selfId);
        rest.patch(QStringLiteral("/users/@me/profile"), json::object({ { "pronouns", pronouns }, { "bio", bio } }).text,
                   [this, mine, done](const RestReply &r2) {
                       if (attempt == mine)
                           done(r2.ok() ? QString() : r2.error);
                   });
    });
}

void Client::openDm(Snowflake userId, std::function<void(Snowflake)> done)
{
    for (const Channel &c : std::as_const(store->channels))
        if (c.kind == ChannelKind::Dm && c.recipients == QList<Snowflake> { userId }) {
            done(c.id);
            return;
        }
    const quint64 mine = attempt;
    rest.post(QStringLiteral("/users/@me/channels"), json::object({ { "recipients", json::array({ json::idString(userId) }) } }).text,
              [this, mine, done](const RestReply &r) {
                  if (attempt != mine)
                      return;
                  const QJsonObject o = r.json.object();
                  const Channel c = json::channel(o, 0);
                  if (!r.ok() || !c.id) {
                      emit requestFailed(tr("Couldn't open the conversation: %1").arg(r.ok() ? tr("nothing came back") : r.error));
                      done(0);
                      return;
                  }
                  // CHANNEL_CREATE brings it too, whichever comes first puts it in
                  if (!store->channels.contains(c.id)) {
                      Channel fresh = c;
                      fresh.lastReadId = fresh.lastMessageId;
                      for (const QJsonValue &u : o.value(str("recipients")).toArray())
                          storeUser(u.toObject());
                      store->channels.insert(c.id, fresh);
                      store->dmOrder.removeAll(c.id);
                      store->dmOrder.prepend(c.id);
                      emit structureChanged();
                  }
                  done(c.id);
              });
}

void Client::fetchMentions(std::function<void(const QList<Message> &, const QString &)> done)
{
    const quint64 mine = attempt;
    rest.get(QStringLiteral("/users/@me/mentions?limit=25&roles=true&everyone=true"), [this, mine, done](const RestReply &r) {
        if (attempt != mine)
            return;
        if (!r.ok()) {
            done({}, r.error);
            return;
        }
        QList<Snowflake> people;
        QList<Message> found = readPage(r.json.array(), people);
        std::reverse(found.begin(), found.end()); // newest first
        // only ones we can open
        found.removeIf([this](const Message &m) { return !store->channel(m.channelId); });
        done(found, {});
    });
}

void Client::jumpToPresent(Snowflake channelId)
{
    store->detached.remove(channelId);
    store->historyLoaded.remove(channelId);
    store->historyComplete.remove(channelId);
    fetchHistory(channelId);
}

void Client::setStatus(const QString &status)
{
    if (status == myStatus)
        return;
    myStatus = status;
    sendPresence();
    emit statusChanged(status);

    writeStatusSettings();
}

QByteArray Client::statusSettings() const
{
    // StatusSettings { 1 status: StringValue, 2 custom_status: CustomStatus }, both every time so
    // changing one keeps the other
    QByteArray inner = pb::lengthDelimited(1, pb::lengthDelimited(1, myStatus.toUtf8()));
    if (!myCustom.isEmpty()) {
        // CustomStatus { 1 text, 3 emoji_name, 4 expires_at_ms (fixed64) }
        QByteArray cs;
        if (!myCustom.text.isEmpty())
            cs += pb::lengthDelimited(1, myCustom.text.toUtf8());
        if (!myCustom.emoji.isEmpty())
            cs += pb::lengthDelimited(3, myCustom.emoji.toUtf8());
        if (myCustom.expiresMs > 0)
            cs += pb::fixed64(4, quint64(myCustom.expiresMs));
        inner += pb::lengthDelimited(2, cs);
    }
    return pb::lengthDelimited(SettingsStatus, inner);
}

void Client::setCustomStatus(const CustomStatus &custom)
{
    myCustom = custom;
    applyCustomStatus();
    sendPresence();
    writeStatusSettings();
}

void Client::applyCustomStatus()
{
    // a timed one clears itself
    if (myCustom.expiresMs > 0) {
        const qint64 left = myCustom.expiresMs - QDateTime::currentMSecsSinceEpoch();
        if (left <= 0)
            myCustom = {};
        else
            customExpiry.start(int(qMin<qint64>(left, std::numeric_limits<int>::max())));
    } else {
        customExpiry.stop();
    }
    gateway.setCustomStatus(myCustom.text, myCustom.emoji);
    if (store->selfId)
        store->users[store->selfId].activity = myCustom.emoji.isEmpty() ? myCustom.text : (myCustom.emoji + QLatin1Char(' ') + myCustom.text).trimmed();
    emit customStatusChanged();
}

void Client::writeStatusSettings()
{
    const QByteArray proto = statusSettings();
    const quint64 mine = attempt;
    rest.patch(QStringLiteral("/users/@me/settings-proto/%1").arg(SettingsTypePreloaded),
               json::object({ { "settings", QString::fromLatin1(proto.toBase64()) } }).text, [this, mine](const RestReply &r) {
                   if (attempt == mine && !r.ok())
                       emit requestFailed(tr("Couldn't change your status: %1").arg(r.error));
               });
}

void Client::setIdle(bool now)
{
    if (now == idle)
        return;
    idle = now;
    // only online turns into idle, do not disturb and invisible stay what they are
    if (myStatus == QLatin1String("online"))
        sendPresence();
}

void Client::sendPresence()
{
    if (!store->selfId)
        return;
    const bool away = idle && myStatus == QLatin1String("online");
    const QString shown = away ? QStringLiteral("idle") : myStatus;
    gateway.updatePresence(shown, away, away ? QDateTime::currentMSecsSinceEpoch() : 0);
    User &self = store->users[store->selfId];
    self.presence = shown == QLatin1String("invisible") ? Presence::Offline : json::presence(shown);
    emit presenceChanged(store->selfId);
}

void Client::applyProxy()
{
    const int mode = prefInt(Prefs::ProxyMode);
    const QString host = Prefs::instance().text(Prefs::ProxyHost).trimmed();
    const quint16 port = quint16(qBound(1, prefInt(Prefs::ProxyPort), 65535));
    QNetworkProxy proxy(QNetworkProxy::NoProxy);
    if (mode == 1) {
        // what windows (or the desktop on linux) is set to, for discord's address
        const QList<QNetworkProxy> found =
            QNetworkProxyFactory::systemProxyForQuery(QNetworkProxyQuery(QUrl(QStringLiteral("https://discord.com"))));
        if (!found.isEmpty())
            proxy = found.first();
    } else if ((mode == 2 || mode == 3) && !host.isEmpty()) {
        proxy = QNetworkProxy(mode == 2 ? QNetworkProxy::HttpProxy : QNetworkProxy::Socks5Proxy, host, port);
    }

    QByteArray url;
    if (proxy.type() == QNetworkProxy::HttpProxy)
        url = "http://" + proxy.hostName().toUtf8() + ':' + QByteArray::number(proxy.port());
    else if (proxy.type() == QNetworkProxy::Socks5Proxy)
        url = "socks5h://" + proxy.hostName().toUtf8() + ':' + QByteArray::number(proxy.port()); // dns through it too
    else
        proxy = QNetworkProxy(QNetworkProxy::NoProxy);
    http->setProxy(url);
    gateway.setProxy(proxy);
}

void Client::subscribeMembers(Snowflake channelId)
{
    const Channel *c = store->channel(channelId);
    // a thread's people are its channel's
    if (c && c->kind == ChannelKind::Thread && c->parentId) {
        channelId = c->parentId;
        c = store->channel(channelId);
    }
    if (!c || !c->guildId || subscribedChannel.value(c->guildId) == channelId)
        return;
    subscribedChannel.insert(c->guildId, channelId);
    subscribedRows.insert(c->guildId, { { 0, 99 } });
    gateway.subscribeChannel(c->guildId, channelId);
}

void Client::requestMemberRows(Snowflake channelId, int first, int last)
{
    const Channel *c = store->channel(channelId);
    if (c && c->kind == ChannelKind::Thread && c->parentId) {
        channelId = c->parentId;
        c = store->channel(channelId);
    }
    if (!c || !c->guildId || subscribedChannel.value(c->guildId) != channelId || first < 0 || last < first)
        return;
    // like the web client: the top hundred always, plus the hundreds on screen, three at most
    QList<std::pair<int, int>> ranges { { 0, 99 } };
    for (int chunk = first / 100; chunk <= last / 100 && ranges.size() < 3; ++chunk)
        if (chunk > 0)
            ranges.append({ chunk * 100, chunk * 100 + 99 });
    if (ranges == subscribedRows.value(c->guildId))
        return;
    subscribedRows.insert(c->guildId, ranges);
    gateway.subscribeChannel(c->guildId, channelId, ranges);
}

void Client::storePresence(Snowflake userId, const QJsonObject &p)
{
    if (!userId || p.isEmpty())
        return;
    User &u = store->users[userId];
    u.id = userId;
    u.presence = json::presence(p.value(str("status")).toString());
    u.activity = json::activityText(p.value(str("activities")).toArray());
}

void Client::handleMemberListUpdate(const QJsonObject &d)
{
    const Snowflake guildId = json::id(d.value(str("guild_id")));
    if (!store->guilds.contains(guildId))
        return;
    const QString listId = d.value(str("id")).toString();
    const QJsonArray ops = d.value(str("ops")).toArray();

    // one list per guild: the one for the channel we follow. a SYNC for another list
    // means the new channel sees a different set of people, anything else for it is stale
    bool syncs = false;
    for (const QJsonValue &v : ops)
        syncs |= v.toObject().value(str("op")).toString() == QLatin1String("SYNC");
    if (listId != memberListIds.value(guildId)) {
        if (!syncs)
            return;
        memberListIds.insert(guildId, listId);
        store->memberLists[guildId].clear();
    }

    QList<MemberListRow> &rows = store->memberLists[guildId];
    auto readItem = [this, guildId](const QJsonObject &item) {
        MemberListRow row;
        if (item.contains(str("group"))) {
            const QJsonObject g = item.value(str("group")).toObject();
            row.group = true;
            row.groupId = g.value(str("id")).toString();
            row.count = g.value(str("count")).toInt();
        } else {
            const QJsonObject m = item.value(str("member")).toObject();
            storeMember(guildId, m);
            row.userId = json::id(m.value(str("user")).toObject().value(str("id")));
            storePresence(row.userId, m.value(str("presence")).toObject());
        }
        return row;
    };

    for (const QJsonValue &v : ops) {
        const QJsonObject op = v.toObject();
        const QString kind = op.value(str("op")).toString();
        if (kind == QLatin1String("SYNC")) {
            const QJsonArray range = op.value(str("range")).toArray();
            const int from = range.at(0).toInt(), to = range.at(1).toInt();
            const QJsonArray items = op.value(str("items")).toArray();
            if (from < 0 || to < from)
                continue;
            if (rows.size() < from)
                rows.resize(from); // rows we weren't sent stay blank
            for (int i = 0; i < items.size(); ++i) {
                const MemberListRow row = readItem(items.at(i).toObject());
                if (from + i < rows.size())
                    rows[from + i] = row;
                else
                    rows << row;
            }
            // fewer items than the range asked for: that's where the list ends
            if (items.size() < to - from + 1 && rows.size() > from + items.size())
                rows.resize(from + items.size());
        } else if (kind == QLatin1String("INSERT")) {
            const int at = op.value(str("index")).toInt();
            if (at >= 0 && at <= rows.size())
                rows.insert(at, readItem(op.value(str("item")).toObject()));
        } else if (kind == QLatin1String("UPDATE")) {
            const int at = op.value(str("index")).toInt();
            if (at >= 0 && at < rows.size())
                rows[at] = readItem(op.value(str("item")).toObject());
        } else if (kind == QLatin1String("DELETE")) {
            const int at = op.value(str("index")).toInt();
            if (at >= 0 && at < rows.size())
                rows.removeAt(at);
        } else if (kind == QLatin1String("INVALIDATE")) {
            const QJsonArray range = op.value(str("range")).toArray();
            for (int i = qMax(0, range.at(0).toInt()); i <= range.at(1).toInt() && i < rows.size(); ++i)
                rows[i] = MemberListRow {};
        }
    }

    // headers carry the full counts, also for groups whose rows we don't have. every group
    // with people in it is a header plus its people, which is how long the whole list is
    QHash<QString, int> counts;
    int total = 0;
    const QJsonArray groups = d.value(str("groups")).toArray();
    for (const QJsonValue &v : groups) {
        const QJsonObject g = v.toObject();
        const int count = g.value(str("count")).toInt();
        counts.insert(g.value(str("id")).toString(), count);
        if (count > 0)
            total += count + 1;
    }
    if (!groups.isEmpty())
        rows.resize(total);
    for (MemberListRow &row : rows)
        if (row.group && counts.contains(row.groupId))
            row.count = counts.value(row.groupId);

    emit memberListChanged(guildId);
}

void Client::handleReadySupplemental(const QJsonObject &d)
{
    const QJsonObject presences = d.value(str("merged_presences")).toObject();
    for (const QJsonValue &v : presences.value(str("friends")).toArray()) {
        const QJsonObject p = v.toObject();
        storePresence(json::id(p.value(str("user_id"))), p);
    }

    // guilds, merged_members and merged_presences.guilds line up by index
    const QJsonArray guilds = d.value(str("guilds")).toArray();
    const QJsonArray members = d.value(str("merged_members")).toArray();
    const QJsonArray guildPresences = presences.value(str("guilds")).toArray();
    for (int i = 0; i < guilds.size(); ++i) {
        const QJsonObject g = guilds.at(i).toObject();
        const Snowflake guildId = json::id(g.value(str("id")));
        if (!store->guilds.contains(guildId))
            continue;
        for (const QJsonValue &m : members.at(i).toArray())
            storeMember(guildId, m.toObject());
        for (const QJsonValue &p : guildPresences.at(i).toArray())
            storePresence(json::id(p.toObject().value(str("user_id"))), p.toObject());
        for (const QJsonValue &vs : g.value(str("voice_states")).toArray())
            handleVoiceState(guildId, vs.toObject(), false);
    }
    // our own dot is what we chose, not what the list says
    store->users[store->selfId].presence = myStatus == QLatin1String("invisible") ? Presence::Offline
                                           : idle && myStatus == QLatin1String("online") ? Presence::Idle
                                                                                        : json::presence(myStatus);

    // voice users sit in the tree, and the dm dots too: one rebuild for all of it
    emit structureChanged();
    emit presenceChanged(0);
}

VoiceState Client::readVoiceState(const QJsonObject &vs)
{
    VoiceState s;
    s.selfMute = vs.value(str("self_mute")).toBool();
    s.selfDeaf = vs.value(str("self_deaf")).toBool();
    s.mute = vs.value(str("mute")).toBool();
    s.deaf = vs.value(str("deaf")).toBool();
    s.streaming = vs.value(str("self_stream")).toBool();
    s.video = vs.value(str("self_video")).toBool();
    s.suppress = vs.value(str("suppress")).toBool();
    s.handRaised = !vs.value(str("request_to_speak_timestamp")).toString().isEmpty();
    return s;
}

void Client::handleVoiceState(Snowflake guildId, const QJsonObject &vs, bool announce)
{
    const Snowflake userId = json::id(vs.value(str("user_id")));
    // gone from the channel: null, missing or (for a dm call) not a server channel of ours
    const Snowflake channelId = json::id(vs.value(str("channel_id")));
    auto g = store->guilds.constFind(guildId);
    if (!userId || g == store->guilds.constEnd())
        return;
    storeMember(guildId, vs.value(str("member")).toObject());

    // a user is in at most one voice channel
    QList<Snowflake> changed;
    for (Snowflake cid : g->channels) {
        auto c = store->channels.find(cid);
        if (c != store->channels.end() && cid != channelId && c->voiceUsers.removeAll(userId))
            changed << cid;
    }
    bool inChannel = false;
    if (channelId) {
        auto c = store->channels.find(channelId);
        if (c != store->channels.end() && c->guildId == guildId) {
            inChannel = true;
            if (!c->voiceUsers.contains(userId)) {
                c->voiceUsers << userId;
                changed << channelId;
            }
        }
    }

    // muting or going live changes their row, not who's there
    if (inChannel) {
        const VoiceState s = readVoiceState(vs);
        auto old = store->voiceStates.constFind(userId);
        if ((old == store->voiceStates.constEnd() || *old != s) && !changed.contains(channelId))
            changed << channelId;
        store->voiceStates.insert(userId, s);
    } else {
        store->voiceStates.remove(userId);
    }
    if (announce)
        for (Snowflake cid : std::as_const(changed))
            emit voiceChanged(cid);
}

void Client::handlePresenceUpdate(const QJsonObject &d)
{
    const Snowflake userId = json::id(d.value(str("user")).toObject().value(str("id")));
    if (!userId || userId == store->selfId)
        return;
    storePresence(userId, d);
    emit presenceChanged(userId);
}

void Client::requestMissingMembers(Snowflake guildId, const QList<Snowflake> &userIds)
{
    QList<Snowflake> want;
    QSet<Snowflake> &asked = requestedMembers[guildId];
    const auto known = store->members.constFind(guildId);
    for (Snowflake id : userIds) {
        if (!id || asked.contains(id) || (known != store->members.constEnd() && known->contains(id)))
            continue;
        want << id;
        asked.insert(id);
    }
    if (!want.isEmpty())
        gateway.requestMembers(guildId, want);
}

void Client::handleMembersChunk(const QJsonObject &d)
{
    // ids in not_found have left the server, they stay asked so we don't ask again
    const Snowflake guildId = json::id(d.value(str("guild_id")));
    if (!store->guilds.contains(guildId))
        return;
    for (const QJsonValue &m : d.value(str("members")).toArray())
        storeMember(guildId, m.toObject());
    emit membersChanged(guildId);
}

void Client::onDispatch(const QString &type, const QJsonObject &d)
{
    if (type == QLatin1String("READY")) {
        handleReady(d);
    } else if (type == QLatin1String("READY_SUPPLEMENTAL")) {
        handleReadySupplemental(d);
    } else if (type == QLatin1String("GUILD_CREATE")) {
        handleGuildCreate(d);
    } else if (type.startsWith(QLatin1String("THREAD_"))) {
        handleThreadEvent(type, d);
    } else if (type == QLatin1String("GUILD_EMOJIS_UPDATE")) {
        auto g = store->guilds.find(json::id(d.value(str("guild_id"))));
        if (g != store->guilds.end())
            readGuildEmojis(*g, d.value(str("emojis")).toArray());
    } else if (type == QLatin1String("GUILD_UPDATE")) {
        handleGuildUpdate(d);
    } else if (type == QLatin1String("GUILD_DELETE")) {
        // unavailable means an outage, the server comes back with a GUILD_CREATE
        if (!d.value(str("unavailable")).toBool())
            removeGuild(json::id(d.value(str("id"))));
    } else if (type == QLatin1String("CHANNEL_CREATE")) {
        handleChannelCreate(d);
    } else if (type == QLatin1String("CHANNEL_UPDATE")) {
        handleChannelUpdate(d);
    } else if (type == QLatin1String("CHANNEL_DELETE")) {
        handleChannelDelete(d);
    } else if (type == QLatin1String("GUILD_ROLE_CREATE") || type == QLatin1String("GUILD_ROLE_UPDATE")) {
        handleRole(d, false);
    } else if (type == QLatin1String("GUILD_ROLE_DELETE")) {
        handleRole(d, true);
    } else if (type == QLatin1String("GUILD_MEMBER_UPDATE")) {
        handleMemberUpdate(d);
    } else if (type == QLatin1String("USER_GUILD_SETTINGS_UPDATE")) {
        applyGuildSettings(d);
        emit structureChanged();
    } else if (type == QLatin1String("VOICE_STATE_UPDATE")) {
        if (json::id(d.value(str("user_id"))) == store->selfId)
            handleOwnVoiceState(d);
        // a dm call's people come with no server
        if (!d.contains(str("guild_id")) || d.value(str("guild_id")).isNull()) {
            const Snowflake user = json::id(d.value(str("user_id")));
            const Snowflake channel = json::id(d.value(str("channel_id")));
            for (auto it = store->callMembers.begin(); it != store->callMembers.end(); ++it)
                if (it.key() != channel)
                    it->removeAll(user);
            if (channel && !store->callMembers[channel].contains(user))
                store->callMembers[channel] << user;
            // muted and deafened, for the call strip
            if (channel)
                store->voiceStates.insert(user, readVoiceState(d));
            else
                store->voiceStates.remove(user);
            emit callChanged(channel ? channel : voiceChannelId, false);
        }
        handleVoiceState(json::id(d.value(str("guild_id"))), d, true);
    } else if (type == QLatin1String("STREAM_CREATE") || type == QLatin1String("STREAM_UPDATE")) {
        const QString key = d.value(str("stream_key")).toString();
        auto it = watching.find(key);
        if (it != watching.end()) {
            if (d.contains(str("rtc_server_id"))) {
                it->rtcServerId = json::id(d.value(str("rtc_server_id")));
                it->channelId = json::id(d.value(str("rtc_channel_id")));
            }
            const bool paused = d.value(str("paused")).toBool();
            // ours, still paused (the unpause can arrive before the stream exists): again
            if (paused && it->streamOwner == store->selfId)
                gateway.setStreamPaused(key, false);
            emit streamPaused(key, paused);
            QList<Snowflake> viewers;
            for (const QJsonValue &v : d.value(str("viewer_ids")).toArray())
                viewers << json::id(v);
            emit streamViewers(key, viewers);
            streamMaybeReady(key);
        }
    } else if (type == QLatin1String("STREAM_SERVER_UPDATE")) {
        const QString key = d.value(str("stream_key")).toString();
        auto it = watching.find(key);
        if (it != watching.end()) {
            // null: the server went, another update brings the next
            it->endpoint = d.value(str("endpoint")).toString();
            it->token = d.value(str("token")).toString();
            streamMaybeReady(key);
        }
    } else if (type == QLatin1String("STREAM_DELETE")) {
        const QString key = d.value(str("stream_key")).toString();
        if (watching.remove(key))
            emit streamEnded(key, d.value(str("reason")).toString());
    } else if (type.startsWith(QLatin1String("GUILD_SCHEDULED_EVENT_"))) {
        handleEvent(type, d);
    } else if (type == QLatin1String("STAGE_INSTANCE_CREATE") || type == QLatin1String("STAGE_INSTANCE_UPDATE")) {
        applyStageInstance(d, false);
    } else if (type == QLatin1String("STAGE_INSTANCE_DELETE")) {
        applyStageInstance(d, true);
    } else if (type == QLatin1String("VOICE_SERVER_UPDATE")) {
        handleVoiceServer(d);
    } else if (type == QLatin1String("CALL_CREATE") || type == QLatin1String("CALL_UPDATE") || type == QLatin1String("CALL_DELETE")) {
        handleCall(type, d);
    } else if (type == QLatin1String("MESSAGE_CREATE")) {
        handleMessageCreate(d);
    } else if (type == QLatin1String("MESSAGE_UPDATE")) {
        handleMessageUpdate(d);
    } else if (type == QLatin1String("VOICE_CHANNEL_EFFECT_SEND")) {
        // someone in our call played a sound: every client plays it itself
        const Snowflake channel = json::id(d.value(str("channel_id")));
        const Snowflake sound = json::id(d.value(str("sound_id")));
        if (sound && channel == voiceChannelId)
            emit soundboardPlayed(json::id(d.value(str("user_id"))), sound, d.value(str("sound_volume")).toDouble(1.0));
    } else if (type == QLatin1String("INTERACTION_MODAL_CREATE")) {
        // a bot answered with a form to fill in
        emit modalWanted(d);
    } else if (type == QLatin1String("INTERACTION_FAILURE")) {
        emit requestFailed(tr("The bot didn't respond."));
    } else if (type == QLatin1String("MESSAGE_POLL_VOTE_ADD") || type == QLatin1String("MESSAGE_POLL_VOTE_REMOVE")) {
        const Snowflake channelId = json::id(d.value(str("channel_id")));
        const Snowflake messageId = json::id(d.value(str("message_id")));
        Message *m = store->messageMut(channelId, messageId);
        if (m && m->poll) {
            const bool add = type.endsWith(QLatin1String("ADD"));
            const bool mine = json::id(d.value(str("user_id"))) == store->selfId;
            for (Poll::Answer &a : m->poll->answers)
                if (a.id == d.value(str("answer_id")).toInt()) {
                    a.count = qMax(0, a.count + (add ? 1 : -1));
                    if (mine)
                        a.me = add;
                }
            emit messageChanged(channelId, messageId);
        }
    } else if (type.startsWith(QLatin1String("MESSAGE_REACTION_"))) {
        handleReaction(type, d);
    } else if (type == QLatin1String("MESSAGE_DELETE")) {
        handleMessageDelete(json::id(d.value(str("channel_id"))), json::id(d.value(str("id"))), true);
    } else if (type == QLatin1String("MESSAGE_DELETE_BULK")) {
        const Snowflake channelId = json::id(d.value(str("channel_id")));
        for (const QJsonValue &v : d.value(str("ids")).toArray())
            handleMessageDelete(channelId, json::id(v), true);
    } else if (type == QLatin1String("TYPING_START")) {
        handleTypingStart(d);
    } else if (type == QLatin1String("MESSAGE_ACK")) {
        handleAck(d);
    } else if (type == QLatin1String("GUILD_MEMBERS_CHUNK")) {
        handleMembersChunk(d);
    } else if (type == QLatin1String("GUILD_MEMBER_LIST_UPDATE")) {
        handleMemberListUpdate(d);
    } else if (type == QLatin1String("PRESENCE_UPDATE")) {
        handlePresenceUpdate(d);
    } else if (type == QLatin1String("RELATIONSHIP_ADD") || type == QLatin1String("RELATIONSHIP_UPDATE")) {
        // an update may only carry the nickname, keep the type we know then
        QJsonObject r = d;
        if (!r.contains(str("type")))
            r[str("type")] = int(store->relationships.value(json::id(d.value(str("id")))));
        storeRelationship(r);
        emit relationshipsChanged();
    } else if (type == QLatin1String("RELATIONSHIP_REMOVE")) {
        if (store->relationships.remove(json::id(d.value(str("id")))))
            emit relationshipsChanged();
    } else if (type == QLatin1String("USER_SETTINGS_PROTO_UPDATE")) {
        const QJsonObject s = d.value(str("settings")).toObject();
        if (s.value(str("type")).toInt() == SettingsTypePreloaded) {
            applySettingsProto(s.value(str("proto")).toString(), d.value(str("partial")).toBool());
            emit structureChanged();
        }
    }
}

void Client::storeUser(const QJsonObject &u)
{
    if (u.isEmpty())
        return;
    const User parsed = json::user(u);
    if (!parsed.id)
        return;
    auto it = store->users.find(parsed.id);
    if (it == store->users.end()) {
        store->users.insert(parsed.id, parsed);
        return;
    }
    // partial objects only carry what changed, and presence comes from elsewhere
    if (!parsed.name.isEmpty())
        it->name = parsed.name;
    if (u.contains(str("global_name")))
        it->displayName = parsed.displayName;
    if (u.contains(str("avatar")))
        it->avatar = parsed.avatar;
    it->bot = parsed.bot;
}

void Client::storeMember(Snowflake guildId, const QJsonObject &m)
{
    if (!guildId || m.isEmpty())
        return;
    storeUser(m.value(str("user")).toObject());
    const Member mem = json::member(m);
    if (mem.userId)
        store->members[guildId].insert(mem.userId, mem);
}

void Client::handleReady(const QJsonObject &d)
{
    store->clear();
    // a new session (the old one couldn't be resumed): discord dropped our call with it, back in
    if (voiceChannelId) {
        voiceSessionId.clear();
        voiceServer = {};
        gateway.updateVoiceState(voiceGuildId, voiceChannelId, voiceMute, voiceDeaf, voiceVideo);
    }
    // pages still in flight belong to the store that was just cleared
    ++session;
    loading.clear();
    historyToken.clear();
    const QSet<Snowflake> olderPending = std::exchange(loadingOlder, {});
    const QJsonObject self = d.value(str("user")).toObject();
    storeUser(self);
    store->selfId = json::id(self.value(str("id")));
    if (store->logOwner != store->selfId) {
        store->deletedLog.clear();
        store->editLog.clear();
        store->logOwner = store->selfId;
    }
    store->selfPremium = self.value(str("premium_type")).toInt() > 0;
    store->users[store->selfId].presence = Presence::Online;

    // everyone READY mentions, listed once and referred to by id elsewhere
    for (const QJsonValue &v : d.value(str("users")).toArray())
        storeUser(v.toObject());
    for (const QJsonValue &v : d.value(str("relationships")).toArray())
        storeRelationship(v.toObject());

    // merged_members[i] is our own member object in guilds[i]
    const QJsonArray guilds = d.value(str("guilds")).toArray();
    const QJsonArray merged = d.value(str("merged_members")).toArray();
    for (int i = 0; i < guilds.size(); ++i)
        addGuild(guilds.at(i).toObject(), merged.at(i).toArray());

    for (const QJsonValue &v : d.value(str("private_channels")).toArray()) {
        const QJsonObject o = v.toObject();
        for (const QJsonValue &r : o.value(str("recipients")).toArray())
            storeUser(r.toObject());
        const Channel c = json::channel(o, 0);
        store->channels.insert(c.id, c);
        store->dmOrder << c.id;
    }
    // most recent conversation first, a new dm with no messages counts from its creation
    std::sort(store->dmOrder.begin(), store->dmOrder.end(), [this](Snowflake a, Snowflake b) {
        const Channel &ca = store->channels[a];
        const Channel &cb = store->channels[b];
        return qMax(ca.lastMessageId, ca.id) > qMax(cb.lastMessageId, cb.id);
    });

    // where we stopped reading, and mentions we haven't seen
    for (const QJsonValue &v : d.value(str("read_state")).toObject().value(str("entries")).toArray()) {
        const QJsonObject e = v.toObject();
        if (e.value(str("read_state_type")).toInt(ReadStateChannel) != ReadStateChannel)
            continue;
        auto c = store->channels.find(json::id(e.value(str("id"))));
        if (c == store->channels.end())
            continue;
        c->lastReadId = json::id(e.value(str("last_message_id")));
        c->mentions = e.value(str("mention_count")).toInt();
    }
    // a dm with no read state was never opened, don't light up years of history
    for (Snowflake id : std::as_const(store->dmOrder)) {
        Channel &c = store->channels[id];
        if (!c.lastReadId && !c.mentions)
            c.lastReadId = c.lastMessageId;
    }

    for (const QJsonValue &v : d.value(str("user_guild_settings")).toObject().value(str("entries")).toArray())
        applyGuildSettings(v.toObject());

    for (Snowflake gid : std::as_const(store->guildOrder))
        layoutGuild(gid);

    applySettingsProto(d.value(str("user_settings_proto")).toString(), false);

    // a new session follows nothing yet
    subscribedChannel.clear();
    subscribedRows.clear();
    memberListIds.clear();
    if (active)
        subscribeMembers(active);
    // a new session after one that couldn't resume: the messages we had went with the old
    // store, and more may have come in meanwhile. the channel on screen loads again, others
    // do when they're opened
    if (active && store->channels.contains(active))
        fetchHistory(active);
    // a new session starts out with the chosen status, idle has to be said again
    if (idle && myStatus == QLatin1String("online"))
        sendPresence();
    emit ready();
    // their load more buttons stop waiting
    for (Snowflake id : olderPending)
        emit olderLoaded(id);
}

void Client::applySettingsProto(const QString &base64, bool partial)
{
    const QByteArray data = QByteArray::fromBase64(base64.toLatin1());
    std::optional<QList<GuildFolder>> folders;
    std::optional<QString> status;
    std::optional<CustomStatus> customRead;
    pb::Reader r(data);
    while (r.next()) {
        if (r.field() == SettingsGuildFolders) {
            folders = parseFolders(r.bytes());
        } else if (r.field() == SettingsStatus) {
            // StatusSettings: 1 status (a StringValue), 2 the custom status, 4 when a timed status runs out
            QString s;
            quint64 expires = 0;
            CustomStatus custom;
            pb::Reader st(r.bytes());
            while (st.next()) {
                if (st.field() == 1) {
                    pb::Reader value(st.bytes());
                    while (value.next())
                        if (value.field() == 1)
                            s = value.string();
                } else if (st.field() == 2) {
                    pb::Reader cs(st.bytes());
                    while (cs.next()) {
                        if (cs.field() == 1)
                            custom.text = cs.string();
                        else if (cs.field() == 3)
                            custom.emoji = cs.string();
                        else if (cs.field() == 4)
                            custom.expiresMs = qint64(cs.fixed64());
                    }
                } else if (st.field() == 4) {
                    expires = st.fixed64();
                }
            }
            customRead = custom;
            if (expires && quint64(QDateTime::currentMSecsSinceEpoch()) > expires)
                s.clear();
            status = s.isEmpty() ? QStringLiteral("online") : s;
        }
    }
    if (r.failed())
        return; // can't trust any of it, keep what we have
    if (customRead) {
        myCustom = *customRead;
        applyCustomStatus();
    }

    // a full copy without a status means the default
    if (status || !partial) {
        const QString chosen = status.value_or(QStringLiteral("online"));
        if (chosen != myStatus) {
            myStatus = chosen;
            emit statusChanged(chosen);
        }
        if (store->selfId)
            store->users[store->selfId].presence =
                chosen == QLatin1String("invisible") ? Presence::Offline : json::presence(chosen);
    }

    if (folders)
        store->guildFolders = *folders;
    else if (!partial)
        store->guildFolders.clear(); // a full copy without folders means none
    orderGuilds();
}

void Client::orderGuilds()
{
    QList<Snowflake> placed;
    for (const GuildFolder &f : std::as_const(store->guildFolders))
        for (Snowflake id : f.guildIds)
            if (store->guilds.contains(id) && !placed.contains(id))
                placed << id;
    // servers the settings don't list yet (just joined) go on top, as discord shows them
    QList<Snowflake> order;
    for (Snowflake id : std::as_const(store->guildOrder))
        if (!placed.contains(id))
            order << id;
    store->guildOrder = order + placed;
}

void Client::addGuild(const QJsonObject &g, const QJsonArray &selfMember)
{
    if (g.value(str("unavailable")).toBool())
        return;

    // READY keeps a guild's own fields under "properties", GUILD_CREATE has them at the top
    const QJsonObject props = g.contains(str("properties")) ? g.value(str("properties")).toObject() : g;
    Guild guild;
    guild.id = json::id(g.value(str("id")));
    guild.name = props.value(str("name")).toString();
    guild.icon = props.value(str("icon")).toString();
    guild.ownerId = json::id(props.value(str("owner_id")));
    guild.memberCount = g.value(str("member_count")).toInt();
    guild.defaultNotify = props.value(str("default_message_notifications")).toInt(1) == 0 ? 0 : 1;
    for (const QJsonValue &r : g.value(str("roles")).toArray())
        guild.roles << json::role(r.toObject());
    readGuildEmojis(guild, g.value(str("emojis")).toArray());
    store->guilds.insert(guild.id, guild);
    if (!store->guildOrder.contains(guild.id))
        store->guildOrder << guild.id;

    for (const QJsonValue &v : g.value(str("channels")).toArray()) {
        const Channel c = json::channel(v.toObject(), guild.id);
        store->channels.insert(c.id, c);
    }
    for (const QJsonValue &m : selfMember)
        storeMember(guild.id, m.toObject());
    for (const QJsonValue &m : g.value(str("members")).toArray())
        storeMember(guild.id, m.toObject());
    // the active threads we're in
    for (const QJsonValue &t : g.value(str("threads")).toArray())
        storeThread(guild.id, t.toObject());
    // a live stage's topic stands in for the channel's
    for (const QJsonValue &s : g.value(str("stage_instances")).toArray())
        applyStageInstance(s.toObject(), false);
    QList<ScheduledEvent> events;
    for (const QJsonValue &e : g.value(str("guild_scheduled_events")).toArray())
        events << json::scheduledEvent(e.toObject());
    store->events.insert(guild.id, events);
    sortEvents(guild.id);
}

void Client::sortEvents(Snowflake guildId)
{
    auto it = store->events.find(guildId);
    if (it == store->events.end())
        return;
    // what's on now, then the soonest. over and cancelled ones go
    it->removeIf([](const ScheduledEvent &e) { return e.status >= 3; });
    std::sort(it->begin(), it->end(), [](const ScheduledEvent &a, const ScheduledEvent &b) {
        return a.status != b.status ? a.status > b.status : a.start < b.start;
    });
}

void Client::handleEvent(const QString &type, const QJsonObject &d)
{
    if (type.endsWith(QLatin1String("USER_ADD")) || type.endsWith(QLatin1String("USER_REMOVE"))) {
        const bool add = type.endsWith(QLatin1String("ADD"));
        auto it = store->events.find(json::id(d.value(str("guild_id"))));
        if (it == store->events.end())
            return;
        for (ScheduledEvent &e : *it)
            if (e.id == json::id(d.value(str("guild_scheduled_event_id")))) {
                e.userCount = qMax(0, e.userCount + (add ? 1 : -1));
                if (json::id(d.value(str("user_id"))) == store->selfId)
                    e.interested = add;
            }
        emit eventsChanged(it.key());
        return;
    }
    ScheduledEvent e = json::scheduledEvent(d);
    QList<ScheduledEvent> &list = store->events[e.guildId];
    for (qsizetype i = 0; i < list.size(); ++i)
        if (list.at(i).id == e.id) {
            // what we know that the update doesn't say
            e.interested = list.at(i).interested;
            if (!d.contains(str("user_count")))
                e.userCount = list.at(i).userCount;
            list.removeAt(i);
            break;
        }
    if (!type.endsWith(QLatin1String("DELETE")))
        list << e;
    sortEvents(e.guildId);
    emit eventsChanged(e.guildId);
}

void Client::fetchEvents(Snowflake guildId)
{
    // with how many are interested, and whether we are (the gateway's copy says neither)
    const quint64 mine = attempt;
    rest.get(QStringLiteral("/guilds/%1/scheduled-events?with_user_count=true").arg(guildId), [this, mine, guildId](const RestReply &r) {
        if (attempt != mine || !r.ok())
            return;
        QList<ScheduledEvent> events;
        for (const QJsonValue &v : r.json.array())
            events << json::scheduledEvent(v.toObject());
        // ours: which ones we said we'd go to
        const QList<ScheduledEvent> before = store->events.value(guildId);
        for (ScheduledEvent &e : events)
            for (const ScheduledEvent &b : before)
                if (b.id == e.id)
                    e.interested = b.interested;
        store->events.insert(guildId, events);
        sortEvents(guildId);
        emit eventsChanged(guildId);
        rest.get(QStringLiteral("/users/@me/scheduled-events?guild_ids=%1").arg(guildId), [this, mine, guildId](const RestReply &r2) {
            if (attempt != mine || !r2.ok())
                return;
            QSet<Snowflake> going;
            for (const QJsonValue &v : r2.json.array())
                going << json::id(v.toObject().value(str("guild_scheduled_event_id")));
            for (ScheduledEvent &e : store->events[guildId])
                e.interested = going.contains(e.id);
            emit eventsChanged(guildId);
        });
    });
}

void Client::setInterested(Snowflake guildId, Snowflake eventId, bool interested)
{
    const QString path = QStringLiteral("/guilds/%1/scheduled-events/%2/users/@me").arg(guildId).arg(eventId);
    const auto done = [this](const RestReply &r) {
        if (!r.ok())
            emit requestFailed(tr("Couldn't change that: %1").arg(r.error));
    };
    if (interested)
        rest.put(path, {}, done);
    else
        rest.del(path, done);
}

void Client::applyStageInstance(const QJsonObject &s, bool gone)
{
    auto c = store->channels.find(json::id(s.value(str("channel_id"))));
    if (c == store->channels.end())
        return;
    c->topic = gone ? QString() : s.value(str("topic")).toString();
    emit structureChanged();
}

void Client::setStageSpeaker(Snowflake channelId, Snowflake userId, bool speak)
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->guildId)
        return;
    QList<json::Field> body { { "channel_id", QString::number(channelId) } };
    if (userId == store->selfId && speak)
        // ours: a raised hand, a moderator lets us up
        body << json::Field { "request_to_speak_timestamp", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) };
    else
        body << json::Field { "suppress", !speak };
    // ours, back down: the hand goes down too
    if (userId == store->selfId && !speak)
        body << json::Field { "request_to_speak_timestamp", nullptr };
    const QString who = userId == store->selfId ? QStringLiteral("@me") : QString::number(userId);
    rest.patch(QStringLiteral("/guilds/%1/voice-states/%2").arg(c->guildId).arg(who), json::object(body).text, [this](const RestReply &r) {
        if (!r.ok())
            emit requestFailed(tr("Couldn't change who speaks: %1").arg(r.error));
    });
}

bool Client::hasPermission(Snowflake channelId, quint64 bit) const
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->guildId)
        return false;
    const auto g = store->guilds.constFind(c->guildId);
    return g != store->guilds.constEnd() && (permissions(*g, *c) & bit);
}

void Client::moderateVoice(Snowflake guildId, Snowflake userId, const QString &field, const QJsonValue &value)
{
    // server mute, server deafen, or where they are (null: out of voice)
    rest.patch(QStringLiteral("/guilds/%1/members/%2").arg(guildId).arg(userId),
               QJsonDocument(QJsonObject { { field, value } }).toJson(QJsonDocument::Compact), [this](const RestReply &r) {
                   if (!r.ok())
                       emit requestFailed(tr("Couldn't do that: %1").arg(r.error));
               });
}

bool Client::canModerateStage(Snowflake channelId) const
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->guildId)
        return false;
    const auto g = store->guilds.constFind(c->guildId);
    // mute members is what stage moderators have
    return g != store->guilds.constEnd() && (permissions(*g, *c) & (1ull << 22));
}

void Client::storeThread(Snowflake guildId, const QJsonObject &t, std::optional<bool> joined)
{
    Channel c = json::channel(t, guildId);
    if (!c.id || c.kind != ChannelKind::Thread)
        return;
    if (const Channel *old = store->channel(c.id)) {
        keepLocalState(c, *old);
        // updates leave the member out, that doesn't mean we left
        if (!t.contains(str("member")))
            c.joined = old->joined;
    } else {
        // new to us: nothing in it is unread yet
        c.lastReadId = c.lastMessageId;
    }
    if (joined)
        c.joined = *joined;
    store->channels.insert(c.id, c);
}

void Client::storeMessageThread(const QJsonObject &message)
{
    const QJsonObject t = message.value(str("thread")).toObject();
    if (t.isEmpty())
        return;
    Snowflake guildId = json::id(t.value(str("guild_id")));
    if (!guildId)
        if (const Channel *c = store->channel(json::id(message.value(str("channel_id")))))
            guildId = c->guildId;
    if (store->guilds.contains(guildId))
        storeThread(guildId, t);
}

void Client::searchThreads(Snowflake channelId, bool archived, int offset, Snowflake tagId, std::function<void(const ThreadPage &)> done)
{
    runThreadSearch(channelId, archived, offset, tagId, std::move(done), 0);
}

void Client::runThreadSearch(Snowflake channelId, bool archived, int offset, Snowflake tagId, std::function<void(const ThreadPage &)> done,
                             int tries)
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->guildId) {
        done(ThreadPage { {}, false, tr("Not a server channel.") });
        return;
    }
    const Snowflake guildId = c->guildId;
    QString path = QStringLiteral("/channels/%1/threads/search?archived=%2&sort_by=last_message_time&sort_order=desc&limit=25")
                       .arg(channelId)
                       .arg(archived ? QStringLiteral("true") : QStringLiteral("false"));
    if (offset > 0)
        path += QStringLiteral("&offset=%1").arg(offset);
    if (tagId)
        path += QStringLiteral("&tag=%1&tag_setting=match_some").arg(tagId);
    const quint64 mine = attempt;
    rest.get(path, [=, this](const RestReply &r) {
        if (attempt != mine)
            return;
        ThreadPage page;
        // 202: discord is still building its index for the channel, and says when to ask again
        if (r.status == 202) {
            if (tries < 3) {
                const double wait = qBound(1.0, r.json.object().value(str("retry_after")).toDouble(1.0), 10.0);
                QTimer::singleShot(int(wait * 1000), this,
                                   [=, this] { runThreadSearch(channelId, archived, offset, tagId, done, tries + 1); });
                return;
            }
            page.error = tr("Discord is still indexing this channel's threads, try again in a bit.");
            done(page);
            return;
        }
        if (!r.ok()) {
            page.error = r.error;
            done(page);
            return;
        }
        const QJsonObject o = r.json.object();
        QSet<Snowflake> ours;
        for (const QJsonValue &m : o.value(str("members")).toArray())
            ours.insert(json::id(m.toObject().value(str("id"))));
        for (const QJsonValue &v : o.value(str("threads")).toArray()) {
            const QJsonObject t = v.toObject();
            const Snowflake id = json::id(t.value(str("id")));
            storeThread(guildId, t, ours.contains(id) ? std::optional<bool>(true) : std::nullopt);
            page.threads << id;
        }
        page.hasMore = o.value(str("has_more")).toBool();
        layoutGuild(guildId);
        done(page);
    });
}

void Client::createThread(Snowflake channelId, Snowflake fromMessage, const QString &name, const QString &content,
                          const QList<Snowflake> &tags, std::function<void(Snowflake)> done)
{
    const Channel *c = store->channel(channelId);
    if (!c || !c->guildId || name.trimmed().isEmpty()) {
        done(0);
        return;
    }
    const Snowflake guildId = c->guildId;
    constexpr int ThreeDays = 4320; // minutes before it archives when quiet, discord's default
    QString path;
    QByteArray body;
    if (fromMessage) {
        path = QStringLiteral("/channels/%1/messages/%2/threads").arg(channelId).arg(fromMessage);
        body = json::object({ { "name", name.trimmed() }, { "auto_archive_duration", ThreeDays } }).text;
    } else if (c->kind == ChannelKind::Forum) {
        path = QStringLiteral("/channels/%1/threads").arg(channelId);
        QList<json::Raw> applied;
        for (Snowflake t : tags)
            applied << json::Raw(json::idString(t));
        body = json::object({ { "name", name.trimmed() },
                              { "auto_archive_duration", ThreeDays },
                              { "applied_tags", json::array(applied) },
                              { "message", json::object({ { "content", content } }) } })
                   .text;
    } else {
        path = QStringLiteral("/channels/%1/threads").arg(channelId);
        body = json::object({ { "name", name.trimmed() }, { "type", 11 }, { "auto_archive_duration", ThreeDays } }).text; // public thread
    }
    const quint64 mine = attempt;
    rest.post(path, body, [this, mine, guildId, done](const RestReply &r) {
        if (attempt != mine)
            return;
        const QJsonObject t = r.json.object();
        const Snowflake id = json::id(t.value(str("id")));
        if (!r.ok() || !id) {
            emit requestFailed(tr("Couldn't create the thread: %1").arg(r.ok() ? tr("no thread came back") : r.error));
            done(0);
            return;
        }
        // we started it, so we're in it
        storeThread(guildId, t, true);
        layoutGuild(guildId);
        emit structureChanged();
        done(id);
    });
}

void Client::setThreadJoined(Snowflake threadId, bool join)
{
    auto c = store->channels.find(threadId);
    if (c == store->channels.end() || c->kind != ChannelKind::Thread || c->joined == join)
        return;
    // shown at once, the THREAD_MEMBER(S)_UPDATE that follows changes nothing then
    c->joined = join;
    const Snowflake guildId = c->guildId;
    layoutGuild(guildId);
    emit structureChanged();

    const quint64 mine = attempt;
    auto done = [this, mine, threadId, join, guildId](const RestReply &r) {
        if (attempt != mine || r.ok())
            return;
        if (auto c = store->channels.find(threadId); c != store->channels.end() && c->joined == join) {
            c->joined = !join;
            layoutGuild(guildId);
            emit structureChanged();
        }
        emit requestFailed(join ? tr("Couldn't join the thread: %1").arg(r.error) : tr("Couldn't leave the thread: %1").arg(r.error));
    };
    const QString path = QStringLiteral("/channels/%1/thread-members/@me").arg(threadId);
    if (join)
        rest.put(path, {}, done);
    else
        rest.del(path, done);
}

void Client::fetchThread(Snowflake threadId, std::function<void(bool ok)> done)
{
    const quint64 mine = attempt;
    rest.get(QStringLiteral("/channels/%1").arg(threadId), [=, this](const RestReply &r) {
        if (attempt != mine)
            return;
        const QJsonObject t = r.json.object();
        const Snowflake guildId = json::id(t.value(str("guild_id")));
        if (!r.ok() || !store->guilds.contains(guildId) || json::channelKind(t.value(str("type")).toInt()) != ChannelKind::Thread) {
            emit requestFailed(tr("Couldn't open the thread: %1").arg(r.ok() ? tr("not a thread") : r.error));
            done(false);
            return;
        }
        storeThread(guildId, t);
        layoutGuild(guildId);
        done(true);
    });
}

void Client::handleThreadEvent(const QString &type, const QJsonObject &d)
{
    const Snowflake guildId = json::id(d.value(str("guild_id")));
    if (!store->guilds.contains(guildId))
        return;
    const Snowflake id = json::id(d.value(str("id")));
    if (type == QLatin1String("THREAD_CREATE")) {
        // ours when we started it, or discord says we were added
        const bool mine = json::id(d.value(str("owner_id"))) == store->selfId;
        storeThread(guildId, d, mine || d.contains(str("member")) ? std::optional<bool>(true) : std::nullopt);
    } else if (type == QLatin1String("THREAD_UPDATE")) {
        if (!store->channels.contains(id))
            return; // one we don't follow
        storeThread(guildId, d);
    } else if (type == QLatin1String("THREAD_DELETE")) {
        if (!store->channels.remove(id))
            return;
        store->messages.remove(id);
        store->historyLoaded.remove(id);
        store->historyComplete.remove(id);
    } else if (type == QLatin1String("THREAD_LIST_SYNC")) {
        // after gaining access to channels: their active threads, and our memberships in them
        QSet<Snowflake> ours;
        for (const QJsonValue &m : d.value(str("members")).toArray())
            ours.insert(json::id(m.toObject().value(str("id"))));
        for (const QJsonValue &v : d.value(str("threads")).toArray()) {
            const QJsonObject t = v.toObject();
            const Snowflake tid = json::id(t.value(str("id")));
            storeThread(guildId, t, ours.contains(tid) ? std::optional<bool>(true) : std::nullopt);
        }
    } else if (type == QLatin1String("THREAD_MEMBER_UPDATE")) {
        // our own membership, sent when we join
        auto c = store->channels.find(id);
        if (c == store->channels.end() || c->joined)
            return;
        c->joined = true;
    } else if (type == QLatin1String("THREAD_MEMBERS_UPDATE")) {
        auto c = store->channels.find(id);
        if (c == store->channels.end())
            return;
        bool changed = false;
        for (const QJsonValue &v : d.value(str("added_members")).toArray())
            if (json::id(v.toObject().value(str("user_id"))) == store->selfId && !c->joined)
                c->joined = changed = true;
        for (const QJsonValue &v : d.value(str("removed_member_ids")).toArray())
            if (json::id(v) == store->selfId && c->joined) {
                c->joined = false;
                changed = true;
            }
        if (!changed)
            return;
    }
    layoutGuild(guildId);
    emit structureChanged();
}

void Client::readGuildEmojis(Guild &guild, const QJsonArray &emojis)
{
    guild.emojis.clear();
    for (const QJsonValue &v : emojis) {
        const QJsonObject o = v.toObject();
        GuildEmoji e;
        e.id = json::id(o.value(str("id")));
        e.name = o.value(str("name")).toString();
        e.animated = o.value(str("animated")).toBool();
        e.available = o.value(str("available")).toBool(true);
        if (e.id && !e.name.isEmpty())
            guild.emojis << e;
    }
}

void Client::applyGuildSettings(const QJsonObject &e)
{
    const Snowflake gid = json::id(e.value(str("guild_id")));
    auto g = store->guilds.find(gid);
    if (gid && g != store->guilds.end()) {
        g->muted = muteActive(e);
        const QJsonValue level = e.value(str("message_notifications"));
        g->notify = level.isDouble() ? level.toInt() : 3;
        g->suppressEveryone = e.value(str("suppress_everyone")).toBool();
        g->suppressRoles = e.value(str("suppress_roles")).toBool();
    }
    // the entry lists every override, one that's gone means unmuted (null guild_id is the dms)
    for (Channel &c : store->channels)
        if (c.guildId == gid)
            c.muted = false;
    for (const QJsonValue &v : e.value(str("channel_overrides")).toArray()) {
        const QJsonObject o = v.toObject();
        auto c = store->channels.find(json::id(o.value(str("channel_id"))));
        if (c != store->channels.end())
            c->muted = muteActive(o);
    }
}

quint64 Client::permissions(const Guild &g, const Channel &c) const
{
    if (g.ownerId == store->selfId)
        return AllPermissions;
    const auto members = store->members.constFind(g.id);
    if (members == store->members.constEnd() || !members->contains(store->selfId))
        return AllPermissions; // don't know our roles, show everything rather than nothing
    const Member &me = (*members)[store->selfId];

    // @everyone (the role with the guild's id) plus every role we have
    quint64 perms = 0;
    for (const Role &r : g.roles)
        if (r.id == g.id || me.roles.contains(r.id))
            perms |= r.permissions;
    if (perms & PermAdministrator)
        return AllPermissions;

    // channel overwrites: @everyone's, then our roles' combined, then our own
    for (const Overwrite &o : c.overwrites)
        if (o.type == 0 && o.id == g.id)
            perms = (perms & ~o.deny) | o.allow;
    quint64 allow = 0, deny = 0;
    for (const Overwrite &o : c.overwrites)
        if (o.type == 0 && o.id != g.id && me.roles.contains(o.id)) {
            allow |= o.allow;
            deny |= o.deny;
        }
    perms = (perms & ~deny) | allow;
    for (const Overwrite &o : c.overwrites)
        if (o.type == 1 && o.id == store->selfId)
            perms = (perms & ~o.deny) | o.allow;
    return perms;
}

void Client::keepLocalState(Channel &fresh, const Channel &old)
{
    fresh.lastReadId = old.lastReadId;
    fresh.unread = old.unread;
    fresh.mentions = old.mentions;
    fresh.muted = old.muted;
    fresh.voiceUsers = old.voiceUsers;
    if (!fresh.lastMessageId)
        fresh.lastMessageId = old.lastMessageId;
}

void Client::handleGuildCreate(const QJsonObject &d)
{
    // joined, or back after an outage: either way the whole guild, channels and all
    const Snowflake guildId = json::id(d.value(str("id")));
    if (!guildId || d.value(str("unavailable")).toBool())
        return;
    QHash<Snowflake, Channel> old;
    for (auto it = store->channels.begin(); it != store->channels.end();) {
        if (it->guildId == guildId && it->kind != ChannelKind::Thread) {
            old.insert(it.key(), it.value());
            it = store->channels.erase(it);
        } else {
            ++it;
        }
    }
    const bool known = store->guilds.contains(guildId);
    const bool muted = store->guilds.value(guildId).muted;

    addGuild(d, {});
    if (!store->guilds.contains(guildId))
        return;
    store->guilds[guildId].muted = muted;
    for (Channel &c : store->channels) {
        if (c.guildId != guildId)
            continue;
        if (old.contains(c.id))
            keepLocalState(c, old.value(c.id));
        else
            c.lastReadId = c.lastMessageId; // no read state for a server we just joined, start out read
    }
    for (const QJsonValue &vs : d.value(str("voice_states")).toArray())
        handleVoiceState(guildId, vs.toObject(), false);
    layoutGuild(guildId);
    if (!known)
        orderGuilds();
    emit structureChanged();
}

void Client::handleGuildUpdate(const QJsonObject &d)
{
    auto g = store->guilds.find(json::id(d.value(str("id"))));
    if (g == store->guilds.end())
        return;
    if (d.contains(str("name")))
        g->name = d.value(str("name")).toString();
    if (d.contains(str("icon")))
        g->icon = d.value(str("icon")).toString();
    if (d.contains(str("owner_id")))
        g->ownerId = json::id(d.value(str("owner_id")));
    if (d.contains(str("roles"))) {
        g->roles.clear();
        for (const QJsonValue &r : d.value(str("roles")).toArray())
            g->roles << json::role(r.toObject());
    }
    // the owner and roles decide what we can see
    layoutGuild(g.key());
    emit structureChanged();
}

void Client::removeGuild(Snowflake guildId)
{
    if (!store->guilds.remove(guildId))
        return;
    store->guildOrder.removeAll(guildId);
    for (auto it = store->channels.begin(); it != store->channels.end();) {
        if (it->guildId == guildId) {
            store->messages.remove(it.key());
            store->historyLoaded.remove(it.key());
            store->historyComplete.remove(it.key());
            it = store->channels.erase(it);
        } else {
            ++it;
        }
    }
    store->members.remove(guildId);
    store->memberLists.remove(guildId);
    subscribedChannel.remove(guildId);
    subscribedRows.remove(guildId);
    memberListIds.remove(guildId);
    requestedMembers.remove(guildId);
    emit structureChanged();
}

void Client::handleChannelCreate(const QJsonObject &d)
{
    const Snowflake guildId = json::id(d.value(str("guild_id")));
    if (guildId && !store->guilds.contains(guildId))
        return;
    Channel c = json::channel(d, guildId);
    if (!c.id || c.kind == ChannelKind::Thread)
        return;
    if (const Channel *old = store->channel(c.id))
        keepLocalState(c, *old); // a dm we closed and someone wrote in again
    else
        c.lastReadId = c.lastMessageId;
    for (const QJsonValue &r : d.value(str("recipients")).toArray())
        storeUser(r.toObject());
    store->channels.insert(c.id, c);
    if (guildId) {
        layoutGuild(guildId);
    } else {
        store->dmOrder.removeAll(c.id);
        store->dmOrder.prepend(c.id);
    }
    emit structureChanged();
}

void Client::handleChannelUpdate(const QJsonObject &d)
{
    const Snowflake id = json::id(d.value(str("id")));
    auto it = store->channels.find(id);
    if (it == store->channels.end() || it->kind == ChannelKind::Thread)
        return;
    Channel c = json::channel(d, it->guildId);
    keepLocalState(c, it.value());
    for (const QJsonValue &r : d.value(str("recipients")).toArray())
        storeUser(r.toObject());
    *it = c;
    if (c.guildId)
        layoutGuild(c.guildId); // moved, renamed, or its overwrites changed
    emit structureChanged();
}

void Client::handleChannelDelete(const QJsonObject &d)
{
    const Snowflake id = json::id(d.value(str("id")));
    const Channel *c = store->channel(id);
    if (!c)
        return;
    const Snowflake guildId = c->guildId;
    store->channels.remove(id);
    store->messages.remove(id);
    store->historyLoaded.remove(id);
    store->historyComplete.remove(id);
    store->dmOrder.removeAll(id);
    if (guildId)
        layoutGuild(guildId);
    emit structureChanged();
}

void Client::handleRole(const QJsonObject &d, bool removed)
{
    const Snowflake guildId = json::id(d.value(str("guild_id")));
    auto g = store->guilds.find(guildId);
    if (g == store->guilds.end())
        return;
    const Snowflake roleId = removed ? json::id(d.value(str("role_id")))
                                     : json::id(d.value(str("role")).toObject().value(str("id")));
    g->roles.removeIf([roleId](const Role &r) { return r.id == roleId; });
    if (!removed)
        g->roles << json::role(d.value(str("role")).toObject());
    // permissions, colors and the hoisted groups may all have moved
    layoutGuild(guildId);
    emit structureChanged();
    emit membersChanged(guildId);
}

void Client::handleMemberUpdate(const QJsonObject &d)
{
    const Snowflake guildId = json::id(d.value(str("guild_id")));
    if (!store->guilds.contains(guildId))
        return;
    storeMember(guildId, d);
    // our own roles decide which channels we see
    if (json::id(d.value(str("user")).toObject().value(str("id"))) == store->selfId) {
        layoutGuild(guildId);
        emit structureChanged();
    }
    emit membersChanged(guildId);
}

void Client::layoutGuild(Snowflake guildId)
{
    auto git = store->guilds.find(guildId);
    if (git == store->guilds.end())
        return;
    Guild &g = git.value();

    QList<Channel *> top, cats;
    QHash<Snowflake, QList<Channel *>> children;
    for (auto it = store->channels.begin(); it != store->channels.end(); ++it) {
        Channel &c = it.value();
        if (c.guildId != guildId || c.kind == ChannelKind::Thread)
            continue;
        c.hidden = c.kind != ChannelKind::Category && !(permissions(g, c) & PermViewChannel);
        if (c.kind == ChannelKind::Category)
            cats << &c;
        else if (!c.hidden && c.parentId && store->channels.contains(c.parentId))
            children[c.parentId] << &c;
        else if (!c.hidden)
            top << &c;
    }

    // text-like before voice, then by position
    const auto order = [](const Channel *a, const Channel *b) {
        if (isVoiceLike(a->kind) != isVoiceLike(b->kind))
            return !isVoiceLike(a->kind);
        if (a->position != b->position)
            return a->position < b->position;
        return a->id < b->id;
    };
    std::sort(top.begin(), top.end(), order);
    std::sort(cats.begin(), cats.end(), [](const Channel *a, const Channel *b) {
        return a->position != b->position ? a->position < b->position : a->id < b->id;
    });

    // a thread is as visible as the channel it's in
    for (auto it = store->channels.begin(); it != store->channels.end(); ++it) {
        if (it->guildId != guildId || it->kind != ChannelKind::Thread)
            continue;
        const Channel *parent = store->channel(it->parentId);
        it->hidden = !parent || parent->hidden;
    }

    g.channels.clear();
    for (const Channel *c : std::as_const(top))
        g.channels << c->id;
    for (Channel *cat : std::as_const(cats)) {
        auto &kids = children[cat->id];
        // a category with nothing visible in it disappears, like in the official client
        cat->hidden = kids.isEmpty();
        if (cat->hidden)
            continue;
        std::sort(kids.begin(), kids.end(), order);
        g.channels << cat->id;
        for (const Channel *c : std::as_const(kids))
            g.channels << c->id;
    }
}

} // namespace tc
