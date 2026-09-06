#pragma once

#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QObject>

#include <functional>

namespace tc {

struct RestReply {
    int status = 0;          // http status, 0 on network failure
    QJsonDocument json;
    QString error;           // empty on success
    bool ok() const { return error.isEmpty(); }
};

// discord's http api, authenticated as the user, headers matching the web client
class Rest : public QObject
{
    Q_OBJECT
public:
    using Callback = std::function<void(const RestReply &)>;

    explicit Rest(QObject *parent = nullptr);

    void setToken(const QString &token) { tok = token; }
    QNetworkAccessManager *network() { return &nam; }

    void get(const QString &path, Callback cb = {});
    void post(const QString &path, const QByteArray &json, Callback cb = {});
    void patch(const QString &path, const QByteArray &json, Callback cb = {});
    void del(const QString &path, Callback cb = {});

private:
    void send(const QByteArray &verb, const QString &path, const QByteArray &body, Callback cb, int attempt);

    QNetworkAccessManager nam;
    QString tok;
};

} // namespace tc
