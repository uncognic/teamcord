#include "net/Http.h"

#include <curl/curl.h>

#include <algorithm>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tc {

namespace {

constexpr long ConnectTimeoutMs = 10000;
constexpr int IdlePollMs = 1000;

struct Job {
    HttpRequest req;
    Http::Callback cb;
    CURL *easy = nullptr;
    curl_slist *headers = nullptr;
    QByteArray response;
    char error[CURL_ERROR_SIZE] = {};

    ~Job()
    {
        curl_easy_cleanup(easy);
        curl_slist_free_all(headers);
    }
};

size_t collect(char *data, size_t size, size_t n, void *user)
{
    static_cast<QByteArray *>(user)->append(data, qsizetype(size * n));
    return size * n;
}

bool hasHeader(const QList<QByteArray> &headers, const QByteArray &name)
{
    const QByteArray prefix = name + ':';
    return std::any_of(headers.begin(), headers.end(),
                       [&](const QByteArray &h) { return h.toLower().startsWith(prefix); });
}

} // namespace

struct Http::Worker {
    explicit Worker(Http *owner)
        : owner(owner)
    {
        static std::once_flag init;
        std::call_once(init, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });

        multi = curl_multi_init();
        // one cookie jar, dns cache and tls session cache for everything, like a browser profile.
        // only the network thread touches it, so no locking
        share = curl_share_init();
        curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_COOKIE);
        curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
        curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);

        thread = std::thread([this] { run(); });
    }

    ~Worker()
    {
        {
            std::lock_guard lock(mutex);
            quit = true;
        }
        curl_multi_wakeup(multi);
        thread.join();

        for (auto &job : active)
            curl_multi_remove_handle(multi, job->easy);
        active.clear();
        curl_multi_cleanup(multi);
        curl_share_cleanup(share);
    }

    void setProxy(const QByteArray &url)
    {
        std::lock_guard lock(mutex);
        proxy = url.toStdString();
    }

    void enqueue(std::unique_ptr<Job> job)
    {
        {
            std::lock_guard lock(mutex);
            pending.push_back(std::move(job));
        }
        curl_multi_wakeup(multi);
    }

    void run()
    {
        for (;;) {
            std::deque<std::unique_ptr<Job>> incoming;
            {
                std::lock_guard lock(mutex);
                if (quit)
                    return;
                incoming.swap(pending);
            }
            for (auto &job : incoming)
                start(std::move(job));

            int running = 0;
            curl_multi_perform(multi, &running);
            int left = 0;
            while (CURLMsg *m = curl_multi_info_read(multi, &left)) {
                if (m->msg == CURLMSG_DONE)
                    finish(m->easy_handle, m->data.result);
            }
            curl_multi_poll(multi, nullptr, 0, IdlePollMs, nullptr);
        }
    }

    void start(std::unique_ptr<Job> job)
    {
        const HttpRequest &req = job->req;
        CURL *c = job->easy = curl_easy_init();

        // tls and http/2 settings only. headers are all ours so we control names, values and order
        curl_easy_impersonate(c, Http::Target, 0);
        // chrome reaches discord over http/3 and drops to http/2 when udp is blocked, curl races
        // them the same way. the quic connection ids and first packet number are chrome's, which
        // the chrome152 preset leaves at ngtcp2's defaults
        std::string via;
        {
            std::lock_guard lock(mutex);
            via = proxy;
        }
        // quic can't go through a proxy, so http/2 then
        curl_easy_setopt(c, CURLOPT_HTTP_VERSION, long(via.empty() ? CURL_HTTP_VERSION_3 : CURL_HTTP_VERSION_2TLS));
        if (!via.empty())
            curl_easy_setopt(c, CURLOPT_PROXY, via.c_str()); // curl copies it
        curl_easy_setopt(c, CURLOPT_QUIC_CID_LENGTH, "webkit");
        curl_easy_setopt(c, CURLOPT_QUIC_INITIAL_PACKET_NUMBER, 1L);
        curl_easy_setopt(c, CURLOPT_SHARE, share);
        curl_easy_setopt(c, CURLOPT_COOKIEFILE, ""); // cookie engine on, in memory
        curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, ""); // decode whatever the server compressed with
        curl_easy_setopt(c, CURLOPT_PIPEWAIT, 1L); // wait to multiplex rather than open a second connection
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, ConnectTimeoutMs);
        curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, long(req.timeoutMs));
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_URL, req.url.constData());
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, collect);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &job->response);
        curl_easy_setopt(c, CURLOPT_ERRORBUFFER, job->error);
        curl_easy_setopt(c, CURLOPT_PRIVATE, job.get());

        const bool withBody = !req.body.isEmpty() || req.method == "POST" || req.method == "PUT"
                              || req.method == "PATCH";
        if (req.method != "GET" && req.method != "POST")
            curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, req.method.constData());
        if (withBody) {
            curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(req.body.size()));
            curl_easy_setopt(c, CURLOPT_POSTFIELDS, req.body.constData());
        }

        for (const QByteArray &h : req.headers)
            job->headers = curl_slist_append(job->headers, h.constData());
        if (withBody) {
            // curl adds these on its own for a post, a browser wouldn't
            if (!hasHeader(req.headers, "content-type"))
                job->headers = curl_slist_append(job->headers, "Content-Type:");
            job->headers = curl_slist_append(job->headers, "Expect:");
        }
        curl_easy_setopt(c, CURLOPT_HTTPHEADER, job->headers);
        if (!req.headerOrder.isEmpty()) {
            // http/3 has its own order option, and the preset fills it, so set both
            curl_easy_setopt(c, CURLOPT_HTTPHEADER_ORDER, req.headerOrder.constData());
            curl_easy_setopt(c, CURLOPT_HTTP3_HTTPHEADER_ORDER, req.headerOrder.constData());
        }

        curl_multi_add_handle(multi, c);
        active.push_back(std::move(job));
    }

    void finish(CURL *easy, CURLcode result)
    {
        curl_multi_remove_handle(multi, easy);
        auto it = std::find_if(active.begin(), active.end(),
                               [easy](const std::unique_ptr<Job> &j) { return j->easy == easy; });
        if (it == active.end())
            return;
        std::unique_ptr<Job> job = std::move(*it);
        active.erase(it);

        HttpResponse r;
        long code = 0;
        curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
        r.status = int(code);
        r.body = std::move(job->response);
        if (result != CURLE_OK)
            r.error = QString::fromUtf8(job->error[0] ? job->error : curl_easy_strerror(result));

        // runs on the owner's thread. if the owner is gone by then qt drops it
        QMetaObject::invokeMethod(
            owner, [cb = std::move(job->cb), r = std::move(r)] {
                if (cb)
                    cb(r);
            },
            Qt::QueuedConnection);
    }

    Http *owner;
    CURLM *multi = nullptr;
    CURLSH *share = nullptr;
    std::thread thread;

    std::mutex mutex;
    std::deque<std::unique_ptr<Job>> pending; // guarded by mutex
    bool quit = false;
    std::string proxy; // under mutex                        // guarded by mutex

    std::vector<std::unique_ptr<Job>> active; // network thread only
};

Http::Http(QObject *parent)
    : QObject(parent),
      w(std::make_unique<Worker>(this))
{
}

Http::~Http() = default;

void Http::setProxy(const QByteArray &url)
{
    w->setProxy(url);
}

void Http::send(HttpRequest req, Callback cb)
{
    auto job = std::make_unique<Job>();
    job->req = std::move(req);
    job->cb = std::move(cb);
    w->enqueue(std::move(job));
}

} // namespace tc
