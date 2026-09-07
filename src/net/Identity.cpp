#include "net/Identity.h"

#include "net/Http.h"

#include <QLocale>
#include <QRegularExpression>
#include <QTimeZone>
#include <QUuid>

namespace tc {

namespace {

constexpr int FallbackBuild = 600539;
constexpr int FetchTimeoutMs = 8000;

// matches the tls fingerprint Http impersonates, bump them together
const char *ChromeVersion = "152.0.0.0";
const char *ChromeMajor = "152";

// header order chromium uses loading the app page and its scripts, measured from edge's net log.
// edge's dnt is left out, chrome doesn't send it
const char *NavigateOrder =
    "host,connection,sec-ch-ua,sec-ch-ua-mobile,sec-ch-ua-platform,upgrade-insecure-requests,user-agent,"
    "accept,sec-fetch-site,sec-fetch-mode,sec-fetch-user,sec-fetch-dest,accept-encoding,accept-language,"
    "cookie,priority";
const char *ScriptOrder =
    "host,connection,sec-ch-ua-platform,user-agent,sec-ch-ua,sec-ch-ua-mobile,accept,sec-fetch-site,"
    "sec-fetch-mode,sec-fetch-dest,referer,accept-encoding,accept-language,cookie,priority";

QString randomLaunchSignature()
{
    // the web client zeroes a fixed set of bits in a random uuid
    static constexpr quint8 mask[16] = { 0xff, 0x7f, 0xef, 0xef, 0xf7, 0xef, 0xf7, 0xff,
                                         0xdf, 0x7e, 0xff, 0xbf, 0xfe, 0xff, 0xf7, 0xff };
    QByteArray bytes = QUuid::createUuid().toRfc4122();
    for (int i = 0; i < 16; ++i)
        bytes[i] = char(quint8(bytes[i]) & mask[i]);
    return QUuid::fromRfc4122(bytes).toString(QUuid::WithoutBraces);
}

} // namespace

Identity &Identity::instance()
{
    static Identity id;
    return id;
}

Identity::Identity()
    : launchId(QUuid::createUuid().toString(QUuid::WithoutBraces)),
      launchSignature(randomLaunchSignature()),
      build(FallbackBuild)
{
}

QString Identity::userAgent() const
{
    return QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
                          "Chrome/%1 Safari/537.36")
        .arg(QLatin1String(ChromeVersion));
}

QByteArray Identity::secChUa() const
{
    return QByteArray("\"Chromium\";v=\"") + ChromeMajor + "\", \"Not?A_Brand\";v=\"24\", \"Google Chrome\";v=\""
           + ChromeMajor + "\"";
}

QString Identity::locale() const
{
    QString name = QLocale::system().name();
    if (name.isEmpty() || name == QLatin1String("C"))
        return QStringLiteral("en-US");
    return name.replace(QLatin1Char('_'), QLatin1Char('-'));
}

QString Identity::acceptLanguage() const
{
    // chrome's default: the ui locale, then its bare language
    const QString loc = locale();
    const QString lang = loc.section(QLatin1Char('-'), 0, 0);
    if (lang == loc)
        return loc;
    return loc + QLatin1Char(',') + lang + QLatin1String(";q=0.9");
}

QString Identity::timezone() const
{
    return QString::fromUtf8(QTimeZone::systemTimeZoneId());
}

json::Raw Identity::properties(bool forGateway) const
{
    // same fields in the same order as the web client
    QList<json::Field> f = {
        { "os", "Windows" },
        { "browser", "Chrome" },
        { "device", "" },
        { "device_model_name", "" },
        { "system_locale", locale() },
        { "has_client_mods", false },
        { "browser_user_agent", userAgent() },
        { "browser_version", ChromeVersion },
        { "os_version", "10" },
        { "referrer", "" },
        { "referring_domain", "" },
        { "referrer_current", "" },
        { "referring_domain_current", "" },
        { "release_channel", "stable" },
        { "client_build_number", build },
        { "client_event_source", nullptr },
        { "client_launch_id", launchId },
        { "launch_signature", launchSignature },
        { "client_app_state", "focused" },
    };
    if (forGateway)
        f += { { "is_fast_connect", false }, { "gateway_connect_reasons", "AppSkeleton" } };
    return json::object(f);
}

QByteArray Identity::superProperties() const
{
    return properties(false).text.toBase64();
}

void Identity::ensureBuildNumber(Http *http, std::function<void()> done)
{
    if (buildFetched) {
        done();
        return;
    }

    // the build number lives in the sentry bundle the app page links to. fetched the way the
    // browser loads them, which also picks up discord's cookies for the api calls after
    HttpRequest page;
    page.url = "https://discord.com/app";
    page.timeoutMs = FetchTimeoutMs;
    page.headerOrder = NavigateOrder;
    page.headers = {
        "sec-ch-ua: " + secChUa(),
        "sec-ch-ua-mobile: ?0",
        "sec-ch-ua-platform: \"Windows\"",
        "Upgrade-Insecure-Requests: 1",
        "User-Agent: " + userAgent().toUtf8(),
        "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,image/avif,image/webp,image/apng,*/*;q=0.8,"
        "application/signed-exchange;v=b3;q=0.7",
        "Sec-Fetch-Site: none",
        "Sec-Fetch-Mode: navigate",
        "Sec-Fetch-User: ?1",
        "Sec-Fetch-Dest: document",
        "Accept-Encoding: gzip, deflate, br, zstd",
        "Accept-Language: " + acceptLanguage().toUtf8(),
        "priority: u=0, i",
    };
    http->send(std::move(page), [this, http, done](const HttpResponse &r) {
        static const QRegularExpression sentryRe(QStringLiteral("/assets/sentry[^\"']*?\\.js"));
        const auto m = sentryRe.match(QString::fromUtf8(r.body));
        if (!r.error.isEmpty() || r.status != 200 || !m.hasMatch()) {
            buildFetched = true;
            done();
            return;
        }

        HttpRequest js;
        js.url = "https://discord.com" + m.captured(0).toUtf8();
        js.timeoutMs = FetchTimeoutMs;
        js.headerOrder = ScriptOrder;
        js.headers = {
            "sec-ch-ua-platform: \"Windows\"",
            "User-Agent: " + userAgent().toUtf8(),
            "sec-ch-ua: " + secChUa(),
            "sec-ch-ua-mobile: ?0",
            "Accept: */*",
            "Sec-Fetch-Site: same-origin",
            "Sec-Fetch-Mode: no-cors",
            "Sec-Fetch-Dest: script",
            "Referer: https://discord.com/app",
            "Accept-Encoding: gzip, deflate, br, zstd",
            "Accept-Language: " + acceptLanguage().toUtf8(),
            "priority: u=1",
        };
        http->send(std::move(js), [this, done](const HttpResponse &r) {
            static const QRegularExpression buildRe(QStringLiteral("buildNumber\",\"(\\d+)"));
            const auto bm = buildRe.match(QString::fromUtf8(r.body));
            if (r.error.isEmpty() && r.status == 200 && bm.hasMatch())
                build = bm.captured(1).toInt();
            buildFetched = true;
            done();
        });
    });
}

} // namespace tc
