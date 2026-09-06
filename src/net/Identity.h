#pragma once

#include "net/Json.h"

#include <QString>

#include <functional>

class QNetworkAccessManager;

namespace tc {

// what the client says it is. mirrors the web client running in chrome on windows,
// since that's the profile discord expects for a user account
class Identity
{
public:
    static Identity &instance();

    QString userAgent() const;
    QByteArray secChUa() const;
    QString locale() const;
    QString acceptLanguage() const;
    QString timezone() const;
    int buildNumber() const { return build; }

    // client properties, as sent in identify and (base64) in X-Super-Properties
    json::Raw properties(bool forGateway) const;
    QByteArray superProperties() const;

    // scrape the current build number from the web app, falls back to a known one
    void ensureBuildNumber(QNetworkAccessManager *nam, std::function<void()> done);

private:
    Identity();

    QString launchId;
    QString launchSignature;
    int build;
    bool buildFetched = false;
};

} // namespace tc
