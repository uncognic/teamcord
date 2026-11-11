#include "net/Rest.h"

#include "net/Http.h"
#include "net/Identity.h"

#include <QJsonObject>
#include <QPointer>
#include <QTimer>

namespace tc {

namespace {

const char *ApiBase = "https://discord.com/api/v9";
constexpr int MaxAttempts = 3;

// where chromium puts each of these in a same-origin fetch(), measured from edge
const char *FetchHeaderOrder =
    "host,connection,content-length,sec-ch-ua-platform,authorization,x-debug-options,sec-ch-ua,"
    "sec-ch-ua-mobile,x-discord-timezone,x-super-properties,x-discord-locale,user-agent,content-type,"
    "accept,origin,sec-fetch-site,sec-fetch-mode,sec-fetch-dest,referer,accept-encoding,"
    "accept-language,cookie,priority";

} // namespace

Rest::Rest(Http *http, QObject *parent)
    : QObject(parent),
      net(http)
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

void Rest::put(const QString &path, const QByteArray &json, Callback cb)
{
    send("PUT", path, json, std::move(cb), 1);
}

void Rest::del(const QString &path, Callback cb)
{
    send("DELETE", path, {}, std::move(cb), 1);
}

void Rest::send(const QByteArray &verb, const QString &path, const QByteArray &body, Callback cb, int attempt)
{
    const Identity &id = Identity::instance();
    const bool cors = verb != "GET"; // anything but a plain get carries an origin

    HttpRequest req;
    req.method = verb;
    req.url = ApiBase + path.toUtf8();
    req.body = body;
    req.headerOrder = FetchHeaderOrder;
    req.headers = {
        "sec-ch-ua-platform: \"Windows\"",
    };
    if (!tok.isEmpty())
        req.headers += "Authorization: " + tok;
    req.headers += {
        "X-Debug-Options: bugReporterEnabled",
        "sec-ch-ua: " + id.secChUa(),
        "sec-ch-ua-mobile: ?0",
        "X-Discord-Timezone: " + id.timezone().toUtf8(),
        "X-Super-Properties: " + id.superProperties(),
        "X-Discord-Locale: " + id.locale().toUtf8(),
        "User-Agent: " + id.userAgent().toUtf8(),
    };
    if (!body.isEmpty())
        req.headers += "Content-Type: application/json";
    req.headers += "Accept: */*";
    if (cors)
        req.headers += "Origin: https://discord.com";
    req.headers += {
        "Sec-Fetch-Site: same-origin",
        "Sec-Fetch-Mode: cors",
        "Sec-Fetch-Dest: empty",
        "Referer: https://discord.com/channels/@me",
        "Accept-Encoding: gzip, deflate, br, zstd",
        "Accept-Language: " + id.acceptLanguage().toUtf8(),
        "priority: u=1, i",
    };

    net->send(std::move(req), [self = QPointer(this), verb, path, body, cb, attempt](const HttpResponse &resp) {
        if (!self)
            return;
        RestReply r;
        r.status = resp.status;
        r.json = QJsonDocument::fromJson(resp.body);

        // rate limited: wait as long as told and try again
        if (r.status == 429 && attempt < MaxAttempts && r.json.object().value(QStringLiteral("code")).toInt() != 20016) {
            const double wait = r.json.object().value(QStringLiteral("retry_after")).toDouble(1.0);
            QTimer::singleShot(int(wait * 1000) + 50, self.data(), [self, verb, path, body, cb, attempt] {
                self->send(verb, path, body, cb, attempt + 1);
            });
            return;
        }

        if (!resp.error.isEmpty() || r.status >= 400) {
            const QString msg = r.json.object().value(QStringLiteral("message")).toString();
            r.error = !msg.isEmpty() ? msg : resp.error;
            if (r.error.isEmpty())
                r.error = QStringLiteral("HTTP %1").arg(r.status);
        }
        if (cb)
            cb(r);
    });
}

} // namespace tc
