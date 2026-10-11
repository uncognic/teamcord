#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>

namespace tc {

struct HttpRequest {
    QByteArray method = "GET";
    QByteArray url;
    QList<QByteArray> headers; // "name: value"
    QByteArray headerOrder;    // comma separated lowercase names, how they go on the wire
    QByteArray body;
    int timeoutMs = 30000;
};

struct HttpResponse {
    int status = 0;    // 0 when the request never got a response
    QByteArray body;
    QString error;     // transport failure, empty when the whole response arrived
};

// every request goes through here: libcurl-impersonate with chrome's tls, http/2 and http/3
// fingerprint, one multiplexed connection per host, cookies kept like a browser would.
// requests run on a network thread, callbacks come back on this object's thread
class Http : public QObject
{
    Q_OBJECT
public:
    using Callback = std::function<void(const HttpResponse &)>;

    // the curl-impersonate target, keep in step with Identity's user agent
    static constexpr const char *Target = "chrome152";

    explicit Http(QObject *parent = nullptr);
    ~Http() override;

    void send(HttpRequest req, Callback cb);
    // for requests from now on: "http://host:port", "socks5h://host:port", or empty for none
    void setProxy(const QByteArray &url);

private:
    struct Worker;
    std::unique_ptr<Worker> w;
};

} // namespace tc
