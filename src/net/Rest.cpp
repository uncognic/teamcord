#include "net/Rest.h"

#include "net/Identity.h"

#include <QJsonObject>
#include <QNetworkReply>
#include <QTimer>

namespace tc {

namespace {

const char *ApiBase = "https://discord.com/api/v9";
constexpr int MaxAttempts = 3;

} // namespace

Rest::Rest(QObject *parent)
    : QObject(parent)
{
}

void Rest::get(const QString &path, Callback cb)
{
    send("GET", path, {}, std::move(cb), 1);
}

void Rest::post(const QString &path, const QByteArray &json, Callback cb)
{
    send("POST", path, json, std::move(cb), 1);
}

void Rest::patch(const QString &path, const QByteArray &json, Callback cb)
{
    send("PATCH", path, json, std::move(cb), 1);
}

void Rest::del(const QString &path, Callback cb)
{
    send("DELETE", path, {}, std::move(cb), 1);
}

void Rest::send(const QByteArray &verb, const QString &path, const QByteArray &body, Callback cb, int attempt)
{
    const Identity &id = Identity::instance();
    QNetworkRequest req(QUrl(QString::fromLatin1(ApiBase) + path));
    req.setHeader(QNetworkRequest::UserAgentHeader, id.userAgent());
    req.setRawHeader("Accept", "*/*");
    req.setRawHeader("Accept-Language", id.locale().toUtf8() + ",en;q=0.9");
    if (!tok.isEmpty())
        req.setRawHeader("Authorization", tok.toUtf8());
    req.setRawHeader("X-Super-Properties", id.superProperties());
    req.setRawHeader("X-Discord-Locale", id.locale().toUtf8());
    req.setRawHeader("X-Discord-Timezone", id.timezone().toUtf8());
    req.setRawHeader("X-Debug-Options", "bugReporterEnabled");
    req.setRawHeader("Referer", "https://discord.com/channels/@me");
    if (verb != "GET") {
        req.setRawHeader("Origin", "https://discord.com");
        if (!body.isEmpty())
            req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    }

    QNetworkReply *reply = nam.sendCustomRequest(req, verb, body);
    connect(reply, &QNetworkReply::finished, this, [this, reply, verb, path, body, cb, attempt] {
        reply->deleteLater();
        RestReply r;
        r.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = reply->readAll();
        r.json = QJsonDocument::fromJson(data);

        // rate limited: wait as long as told and try again
        if (r.status == 429 && attempt < MaxAttempts) {
            const double wait = r.json.object().value(QStringLiteral("retry_after")).toDouble(1.0);
            QTimer::singleShot(int(wait * 1000) + 50, this, [this, verb, path, body, cb, attempt] {
                send(verb, path, body, cb, attempt + 1);
            });
            return;
        }

        if (reply->error() != QNetworkReply::NoError || r.status >= 400) {
            const QString msg = r.json.object().value(QStringLiteral("message")).toString();
            r.error = !msg.isEmpty() ? msg : reply->errorString();
            if (r.error.isEmpty())
                r.error = QStringLiteral("HTTP %1").arg(r.status);
        }
        if (cb)
            cb(r);
    });
}

} // namespace tc
