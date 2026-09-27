#pragma once

#include <QJsonDocument>
#include <QObject>

#include <functional>

namespace tc {

class Http;

struct RestReply {
    int status = 0;          // http status, 0 on network failure
    QJsonDocument json;
    QString error;           // empty on success
    bool ok() const { return error.isEmpty(); }
};

// discord's http api, authenticated as the user, sent exactly like the web client's fetch()
class Rest : public QObject
{
    Q_OBJECT
public:
    using Callback = std::function<void(const RestReply &)>;

    explicit Rest(Http *http, QObject *parent = nullptr);

    void setToken(const QString &token) { tok = token.toUtf8(); }
    Http *http() const { return net; }

    void get(const QString &path, Callback cb = {});
    void post(const QString &path, const QByteArray &json, Callback cb = {});
    void patch(const QString &path, const QByteArray &json, Callback cb = {});
    void put(const QString &path, const QByteArray &json, Callback cb = {});
    void del(const QString &path, Callback cb = {});

private:
    void send(const QByteArray &verb, const QString &path, const QByteArray &body, Callback cb, int attempt);

    Http *net;
    QByteArray tok;
};

} // namespace tc
