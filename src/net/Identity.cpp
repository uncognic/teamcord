#include "net/Identity.h"

#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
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
    using json::Raw;
    const Raw base[] = {
        "Windows",                      // os
        "Chrome",                       // browser
        "",                             // device
        locale(),                       // system_locale
        false,                          // has_client_mods
        userAgent(),                    // browser_user_agent
        ChromeVersion,                  // browser_version
        "10",                           // os_version
        "", "", "", "",                 // referrers
        "stable",                       // release_channel
        build,                          // client_build_number
        nullptr,                        // client_event_source
        launchId,                       // client_launch_id
        launchSignature,                // launch_signature
        "focused",                      // client_app_state
    };
    if (!forGateway)
        return json::object({
            { "os", base[0] }, { "browser", base[1] }, { "device", base[2] }, { "system_locale", base[3] },
            { "has_client_mods", base[4] }, { "browser_user_agent", base[5] }, { "browser_version", base[6] },
            { "os_version", base[7] }, { "referrer", base[8] }, { "referring_domain", base[9] },
            { "referrer_current", base[10] }, { "referring_domain_current", base[11] },
            { "release_channel", base[12] }, { "client_build_number", base[13] },
            { "client_event_source", base[14] }, { "client_launch_id", base[15] },
            { "launch_signature", base[16] }, { "client_app_state", base[17] },
        });
    return json::object({
        { "os", base[0] }, { "browser", base[1] }, { "device", base[2] }, { "system_locale", base[3] },
        { "has_client_mods", base[4] }, { "browser_user_agent", base[5] }, { "browser_version", base[6] },
        { "os_version", base[7] }, { "referrer", base[8] }, { "referring_domain", base[9] },
        { "referrer_current", base[10] }, { "referring_domain_current", base[11] },
        { "release_channel", base[12] }, { "client_build_number", base[13] },
        { "client_event_source", base[14] }, { "client_launch_id", base[15] },
        { "launch_signature", base[16] }, { "client_app_state", base[17] },
        { "is_fast_connect", false }, { "gateway_connect_reasons", "AppSkeleton" },
    });
}

QByteArray Identity::superProperties() const
{
    return properties(false).text.toBase64();
}

void Identity::ensureBuildNumber(QNetworkAccessManager *nam, std::function<void()> done)
{
    if (buildFetched) {
        done();
        return;
    }

    // the build number lives in the sentry bundle the app page links to
    QNetworkRequest req(QUrl(QStringLiteral("https://discord.com/app")));
    req.setHeader(QNetworkRequest::UserAgentHeader, userAgent());
    req.setTransferTimeout(FetchTimeoutMs);
    QNetworkReply *page = nam->get(req);
    QObject::connect(page, &QNetworkReply::finished, page, [this, nam, page, done] {
        page->deleteLater();
        static const QRegularExpression sentryRe(QStringLiteral("/assets/sentry[^\"']*?\\.js"));
        const auto m = sentryRe.match(QString::fromUtf8(page->readAll()));
        if (page->error() != QNetworkReply::NoError || !m.hasMatch()) {
            buildFetched = true;
            done();
            return;
        }

        QNetworkRequest jsReq(QUrl(QStringLiteral("https://discord.com") + m.captured(0)));
        jsReq.setHeader(QNetworkRequest::UserAgentHeader, userAgent());
        jsReq.setTransferTimeout(FetchTimeoutMs);
        QNetworkReply *js = nam->get(jsReq);
        QObject::connect(js, &QNetworkReply::finished, js, [this, js, done] {
            js->deleteLater();
            static const QRegularExpression buildRe(QStringLiteral("buildNumber\",\"(\\d+)"));
            const auto bm = buildRe.match(QString::fromUtf8(js->readAll()));
            if (js->error() == QNetworkReply::NoError && bm.hasMatch())
                build = bm.captured(1).toInt();
            buildFetched = true;
            done();
        });
    });
}

} // namespace tc
