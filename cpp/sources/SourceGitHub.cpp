// SPDX-License-Identifier: Apache-2.0
#include "SourceGitHub.h"

#include <QDateTime>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSysInfo>
#include <QTimer>
#include <QUrlQuery>

#include <utility>

namespace {
constexpr int kMaxRedirects = 10;
constexpr int kInactivityMs = 60 * 1000;      // nothing coming for this long gives up
constexpr int kDeadlineMs = 10 * 60 * 1000;   // total deadline per request
constexpr qint64 kChunk = 256 * 1024;

// The token rides only over TLS or to this machine, where a test stub lives.
bool safeForToken(const QUrl &url)
{
    if (url.scheme() == QLatin1String("https")) return true;
    const QHostAddress address(url.host());
    return address.isLoopback();
}

// The quota is spent when GitHub says nothing is left of it, or when it says
// 429 outright; another 403 is a plain refusal.
SourceError rateLimitError(QNetworkReply *reply, int status)
{
    qint64 retry = -1;
    const auto reset = reply->rawHeader("X-RateLimit-Reset").toLongLong();
    if (reset > 0) {
        const auto now = QDateTime::currentSecsSinceEpoch();
        if (reset > now) retry = reset - now;
    }
    bool ok = false;
    const auto after = reply->rawHeader("Retry-After").toLongLong(&ok);
    if (retry < 0 && ok && after > 0) retry = after;
    return SourceError(SourceError::Kind::RateLimited,
        QStringLiteral("GitHub 说稍后再来；过一会儿再试"), status, retry);
}

// Release names use separators in several styles. Match a whole field so an
// arm build cannot select arm64 merely because its name starts the same way.
bool hasNameField(const QString &name, const QString &field)
{
    if (field.isEmpty()) return false;
    qsizetype from = 0;
    while ((from = name.indexOf(field, from)) >= 0) {
        const qsizetype end = from + field.size();
        const bool left = from == 0 || !name.at(from - 1).isLetterOrNumber();
        bool right = end == name.size() || !name.at(end).isLetterOrNumber();
        // x86_64, x86-64 and their arm forms name one architecture.
        if ((field == QLatin1String("x86") || field == QLatin1String("arm"))
            && (name.mid(end, 3) == QLatin1String("_64")
                || name.mid(end, 3) == QLatin1String("-64")
                || name.mid(end, 3) == QLatin1String(".64")))
            right = false;
        if (left && right) return true;
        ++from;
    }
    return false;
}

bool hasAnyNameField(const QString &name, const QStringList &fields)
{
    for (const QString &field : fields)
        if (hasNameField(name, field)) return true;
    return false;
}

QStringList osFields(const QString &os)
{
    if (os == QLatin1String("darwin")) return {QStringLiteral("darwin"), QStringLiteral("macos"),
        QStringLiteral("osx"), QStringLiteral("mac")};
    if (os == QLatin1String("windows")) return {QStringLiteral("windows"), QStringLiteral("win32"),
        QStringLiteral("win64"), QStringLiteral("win")};
    return {os};
}

QStringList archFields(const QString &arch)
{
    if (arch == QLatin1String("amd64")) return {QStringLiteral("amd64"), QStringLiteral("x86_64"),
        QStringLiteral("x86-64"), QStringLiteral("x86.64"), QStringLiteral("x64")};
    if (arch == QLatin1String("arm64")) return {QStringLiteral("arm64"), QStringLiteral("arm_64"),
        QStringLiteral("arm-64"), QStringLiteral("arm.64"), QStringLiteral("aarch64")};
    if (arch == QLatin1String("386")) return {QStringLiteral("386"), QStringLiteral("i386"),
        QStringLiteral("i686"), QStringLiteral("x86")};
    if (arch == QLatin1String("arm")) return {QStringLiteral("arm"), QStringLiteral("armv7"),
        QStringLiteral("armv7l"), QStringLiteral("armhf")};
    return {arch};
}
} // namespace

namespace SourceDetail {

// What one request chain answers to, exactly once. A JSON request holds the
// whole body; a download streams it and keeps none of it in memory.
struct Sink
{
    virtual ~Sink() = default;
    virtual void done(const SourceError &error, const QByteArray &body) = 0;
    // As a piece of the body arrives; false stops the request as too large.
    virtual bool chunk(const QByteArray &data) { return true; }
    virtual bool streams() const { return false; }
};

// Hands a JSON answer over parsed, or the reason it isn't one.
struct JsonSink : Sink
{
    std::function<void(const SourceError &, const QJsonDocument &)> handle;
    void done(const SourceError &error, const QByteArray &body) override
    {
        if (error) {
            handle(error, {});
            return;
        }
        const auto document = QJsonDocument::fromJson(body);
        handle(document.isObject() ? SourceError()
                                   : SourceError(SourceError::Kind::Malformed,
                                       QStringLiteral("GitHub 的回答不是 JSON 对象")),
            document);
    }
};

// Writes what arrives to one file, refusing more than the archive cap, and
// answers the caller once the file is settled.
struct DownloadSink : Sink
{
    DownloadSink(QString destination, qint64 cap) : m_dest(std::move(destination)), m_cap(cap) { }
    ~DownloadSink() override { delete m_file; }

    bool start()
    {
        m_file = new QSaveFile(m_dest);
        return m_file->open(QIODevice::WriteOnly);
    }
    bool chunk(const QByteArray &data) override
    {
        m_size += data.size();
        return m_size <= m_cap && m_file && m_file->write(data) == data.size();
    }
    void done(const SourceError &error, const QByteArray &body) override
    {
        if (!error && !body.isEmpty()) chunk(body);
        if (m_file) {
            // Not committed is not written: what failed leaves nothing.
            if (!error && !m_file->commit())
                m_result = SourceError(SourceError::Kind::Io, QStringLiteral("无法写入下载的压缩包"));
            delete m_file;
            m_file = nullptr;
        }
        if (!error.ok()) m_result = error;
        if (handle) handle(m_result);
    }
    std::function<void(const SourceError &)> handle;

private:
    QString m_dest;
    qint64 m_cap;
    qint64 m_size = 0;
    QSaveFile *m_file = nullptr;
    SourceError m_result;
};

} // namespace SourceDetail

using SourceDetail::DownloadSink;
using SourceDetail::JsonSink;
using SourceDetail::Sink;

// One answer of an error, and nothing more comes of the request.
void failSink(const std::shared_ptr<Sink> &sink, const SourceError &error)
{
    sink->done(error, {});
}

QString SourceGitHub::defaultApiBase() { return QStringLiteral("https://api.github.com"); }

QString SourceGitHub::defaultDownloadBase() { return QStringLiteral("https://github.com"); }

QString SourceGitHub::topic() { return QStringLiteral("mygo-music-plugin"); }

SourceGitHub::SourceGitHub(QObject *parent)
    : QObject(parent)
{
}

SourceGitHub::~SourceGitHub() = default;

void SourceGitHub::setConfig(const Config &config)
{
    m_config = config;
    if (m_config.apiBase.isEmpty()) m_config.apiBase = defaultApiBase();
    if (m_config.downloadBase.isEmpty()) m_config.downloadBase = defaultDownloadBase();
}

SourceGitHub::Config SourceGitHub::config() const { return m_config; }

QUrl SourceGitHub::apiUrl(const QString &pathAndQuery) const
{
    // The base ends where the path begins, whatever a mirror put before the origin.
    QString base = m_config.apiBase;
    while (base.endsWith(QLatin1Char('/'))) base.chop(1);
    return QUrl(base + pathAndQuery);
}

QUrl SourceGitHub::mapUrl(const QString &original) const
{
    // A URL as GitHub names it goes through the base standing for it; one of
    // another host stays as it is.
    const QString api = defaultApiBase();
    const QString download = defaultDownloadBase();
    if (original.startsWith(api + QLatin1Char('/'))) return apiUrl(original.mid(api.size()));
    if (original.startsWith(download + QLatin1Char('/'))) {
        QString base = m_config.downloadBase;
        while (base.endsWith(QLatin1Char('/'))) base.chop(1);
        return QUrl(base + original.mid(download.size()));
    }
    return QUrl(original);
}

QString SourceGitHub::searchQuery(const QString &query)
{
    return QStringLiteral("%1 topic:%2 archived:false").arg(query.trimmed(), topic()).trimmed();
}

QString SourceGitHub::shortName(const QString &name)
{
    static const QRegularExpression prefix(QStringLiteral("^mygo-music-(plugin-)?"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = prefix.match(name);
    if (!match.hasMatch()) return name;
    const auto stripped = name.mid(match.capturedLength(0));
    return stripped.isEmpty() ? name : stripped;
}

QString SourceGitHub::platformOs()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("darwin");
#else
    return QStringLiteral("linux");
#endif
}

QString SourceGitHub::platformArch()
{
    const auto arch = QSysInfo::currentCpuArchitecture();
    if (arch == QLatin1String("x86_64")) return QStringLiteral("amd64");
    if (arch == QLatin1String("arm64") || arch == QLatin1String("aarch64")) return QStringLiteral("arm64");
    if (arch.startsWith(QLatin1String("i3")) || arch.startsWith(QLatin1String("i4"))
        || arch.startsWith(QLatin1String("i5")) || arch.startsWith(QLatin1String("i6")))
        return QStringLiteral("386");
    if (arch.startsWith(QLatin1String("arm"))) return QStringLiteral("arm");
    return arch;
}

// Prefer a ZIP named for both this platform and architecture. A ZIP with no
// platform field is a fallback only when it does not name a different CPU.
// If neither exists, the release's source archive remains the fallback.
int SourceGitHub::pickAsset(const QStringList &names, const QString &os, const QString &arch)
{
    const QStringList platformFields = osFields(QStringLiteral("darwin"))
        + osFields(QStringLiteral("linux")) + osFields(QStringLiteral("windows"))
        + QStringList{QStringLiteral("android"), QStringLiteral("ios"),
            QStringLiteral("freebsd"), QStringLiteral("openbsd"), QStringLiteral("netbsd"),
            QStringLiteral("dragonfly"), QStringLiteral("solaris"), QStringLiteral("illumos"),
            QStringLiteral("aix"), QStringLiteral("plan9")};
    const QStringList architectureFields = archFields(QStringLiteral("amd64"))
        + archFields(QStringLiteral("arm64")) + archFields(QStringLiteral("386"))
        + archFields(QStringLiteral("arm"));
    const QStringList wantedOs = osFields(os);
    const QStringList wantedArch = archFields(arch);
    int general = -1;
    for (int i = 0; i < names.size(); ++i) {
        const QString name = names.at(i).toLower();
        if (!name.endsWith(QLatin1String(".zip")))
            continue;
        const bool osNamed = hasAnyNameField(name, platformFields);
        const bool archNamed = hasAnyNameField(name, architectureFields);
        const bool matchesArch = hasAnyNameField(name, wantedArch);
        if (hasAnyNameField(name, wantedOs) && matchesArch)
            return i;
        if (!osNamed && (!archNamed || matchesArch) && general < 0)
            general = i;
    }
    return general;
}

QVariantMap SourceListing::toVariant() const
{
    return {{"repo", repo}, {"name", name}, {"owner", owner}, {"avatar", avatar},
        {"description", description}, {"url", url}, {"pushedAt", pushedAt}, {"stars", stars}};
}

QVariantMap SourceCommunityPage::toVariant() const
{
    QVariantList list;
    for (const auto &listing : listings) list.append(listing.toVariant());
    return {{"listings", list}, {"more", more}, {"total", total}};
}

QVariantMap SourceRelease::toVariant() const
{
    return {{"repo", repo}, {"version", version}, {"url", url}};
}

SourceRelease SourceRelease::fromVariant(const QVariantMap &map)
{
    SourceRelease release;
    release.repo = map.value(QStringLiteral("repo")).toString();
    release.version = map.value(QStringLiteral("version")).toString();
    release.url = map.value(QStringLiteral("url")).toString();
    return release;
}

SourceError SourceGitHub::httpError(QNetworkReply *reply, int status) const
{
    const auto phrase = reply->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString();
    const auto text = phrase.isEmpty()
        ? QStringLiteral("GitHub answered %1").arg(status)
        : QStringLiteral("GitHub answered %1 %2").arg(status).arg(phrase);
    switch (status) {
    case 401: return SourceError(SourceError::Kind::Unauthorized, text, status);
    case 404: return SourceError(SourceError::Kind::NotFound, text, status);
    case 403: {
        // The quota is spent when GitHub says nothing is left of it; another
        // 403 is a plain refusal.
        const auto remaining = reply->rawHeader("X-RateLimit-Remaining");
        if (!remaining.isEmpty() && remaining.toInt() == 0) return rateLimitError(reply, status);
        return SourceError(SourceError::Kind::Forbidden, text, status);
    }
    case 429: return rateLimitError(reply, status);
    default: return SourceError(SourceError::Kind::Http, text, status);
    }
}

void SourceGitHub::get(const QUrl &url, const QString &accept, bool mayAuthorize, int redirects,
    const std::shared_ptr<Sink> &sink, int inactivityMs, int deadlineMs)
{
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("WanMusic"));
    if (!accept.isEmpty()) request.setRawHeader("Accept", accept.toUtf8());
    const bool authorize = mayAuthorize && !m_config.token.isEmpty() && !m_tokenRefused
        && safeForToken(url) && url.toString().startsWith(m_config.apiBase + QLatin1Char('/'));
    if (authorize) request.setRawHeader("Authorization", "Bearer " + m_config.token.toUtf8());
    if (inactivityMs > 0) request.setTransferTimeout(inactivityMs);

    auto *reply = m_network.get(request);
    m_replies.insert(reply);

    auto *deadline = new QTimer(reply);
    deadline->setSingleShot(true);
    connect(deadline, &QTimer::timeout, this, [this, reply]() {
        // The clock, not the listener: it answers as the network does.
        if (m_replies.contains(reply))
            m_aborted.insert(reply, SourceError(SourceError::Kind::Offline,
                QStringLiteral("等 GitHub 太久了")));
        reply->abort();
    });

    connect(reply, &QNetworkReply::finished, this,
        [this, reply, sink, deadline, authorize, url, accept, redirects, inactivityMs, deadlineMs]() {
            deadline->stop();
            m_replies.remove(reply);
            reply->deleteLater();
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (m_aborted.contains(reply)) return failSink(sink, m_aborted.take(reply));
            if (m_cancelled.contains(reply)) {
                m_cancelled.remove(reply);
                return failSink(sink, SourceError(SourceError::Kind::Cancelled, QStringLiteral("已取消")));
            }
            const auto location = QString::fromUtf8(reply->rawHeader("Location"));
            if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308)
                && !location.isEmpty()) {
                if (redirects <= 0)
                    return failSink(sink,
                        SourceError(SourceError::Kind::Http, QStringLiteral("重定向过多"), status));
                // A redirect goes where GitHub says; the token is asked for again only
                // if it still names the API base.
                return get(reply->url().resolved(QUrl(location)), accept, true, redirects - 1, sink,
                    inactivityMs, deadlineMs);
            }
            if (status == 401 && authorize) {
                // GitHub turned the token down, as it does an expired one: go on without it.
                m_tokenRefused = true;
                emit tokenRefusedChanged();
                return get(url, accept, false, redirects, sink, inactivityMs, deadlineMs);
            }
            if (reply->error() != QNetworkReply::NoError) {
                // No status at all is the network itself.
                if (status == 0)
                    return failSink(sink, SourceError(SourceError::Kind::Offline,
                        QStringLiteral("连不上 GitHub：%1").arg(reply->errorString())));
                return failSink(sink, httpError(reply, status));
            }
            if (status == 200) {
                if (sink->streams()) {
                    while (reply->bytesAvailable() > 0)
                        if (!sink->chunk(reply->read(kChunk)))
                            return failSink(sink,
                                SourceError(SourceError::Kind::TooLarge, QStringLiteral("压缩包过大")));
                    sink->done(SourceError(), {});
                    return;
                }
                sink->done(SourceError(), reply->readAll());
                return;
            }
            failSink(sink, httpError(reply, status));
        });

    if (sink->streams()) {
        connect(reply, &QNetworkReply::downloadProgress, this, &SourceGitHub::downloadProgress);
        connect(reply, &QNetworkReply::readyRead, this, [this, reply, sink]() {
            // The answer only reaches the file as it arrives; too much, or a write
            // that fails, stops the transfer here, once, through the finish handler.
            while (reply->bytesAvailable() > 0)
                if (!sink->chunk(reply->read(kChunk))) {
                    if (!m_aborted.contains(reply))
                        m_aborted.insert(reply, SourceError(SourceError::Kind::TooLarge,
                            QStringLiteral("压缩包过大")));
                    reply->abort();
                    return;
                }
        });
    }
}

void SourceGitHub::search(const QString &query, int page, SearchDone done)
{
    QUrlQuery parts;
    parts.addQueryItem(QStringLiteral("q"), searchQuery(query));
    parts.addQueryItem(QStringLiteral("sort"), QStringLiteral("stars"));
    parts.addQueryItem(QStringLiteral("per_page"), QString::number(perPage));
    parts.addQueryItem(QStringLiteral("page"), QString::number(qMax(page, 1)));
    QUrl url = apiUrl(QStringLiteral("/search/repositories"));
    url.setQuery(parts);
    const auto sink = std::make_shared<JsonSink>();
    sink->handle = [done, page](const SourceError &error, const QJsonDocument &document) {
        if (error) {
            done(error, {});
            return;
        }
        const auto object = document.object();
        SourceCommunityPage answer;
        answer.total = object.value(QLatin1String("total_count")).toInt();
        for (const auto &item : object.value(QLatin1String("items")).toArray()) {
            const auto repo = item.toObject();
            SourceListing listing;
            listing.repo = repo.value(QLatin1String("full_name")).toString();
            listing.name = shortName(repo.value(QLatin1String("name")).toString());
            const auto owner = repo.value(QLatin1String("owner")).toObject();
            listing.owner = owner.value(QLatin1String("login")).toString();
            listing.avatar = owner.value(QLatin1String("avatar_url")).toString();
            listing.description = repo.value(QLatin1String("description")).toString();
            listing.url = repo.value(QLatin1String("html_url")).toString();
            listing.pushedAt = repo.value(QLatin1String("pushed_at")).toString();
            listing.stars = repo.value(QLatin1String("stargazers_count")).toInt();
            answer.listings.append(listing);
        }
        // A full page has more after it while GitHub found more, up to the
        // thousand its search goes to.
        const int seen = qMax(page, 1) * perPage;
        answer.more = answer.listings.size() == perPage && seen < qMin(answer.total, searchLimit);
        done(SourceError(), answer);
    };
    get(url, QStringLiteral("application/vnd.github+json"), true, kMaxRedirects, sink,
        kInactivityMs, kDeadlineMs);
}

void SourceGitHub::latestRelease(const QString &repo, ReleaseDone done)
{
    const auto sink = std::make_shared<JsonSink>();
    sink->handle = [this, repo, done](const SourceError &error, const QJsonDocument &document) {
        if (error.kind == SourceError::Kind::NotFound) {
            // No release: the latest commit of its default branch.
            latestCommit(repo, std::move(done));
            return;
        }
        if (error) {
            done(error, {});
            return;
        }
        const auto release = document.object();
        QStringList names;
        struct Asset
        {
            QString browser, api;
        };
        QList<Asset> assets;
        for (const auto &item : release.value(QLatin1String("assets")).toArray()) {
            const auto asset = item.toObject();
            names.append(asset.value(QLatin1String("name")).toString());
            assets.append({asset.value(QLatin1String("browser_download_url")).toString(),
                asset.value(QLatin1String("url")).toString()});
        }
        SourceRelease answer;
        answer.repo = repo;
        answer.version = release.value(QLatin1String("tag_name")).toString();
        answer.url = release.value(QLatin1String("zipball_url")).toString();
        if (const int at = pickAsset(names, platformOs(), platformArch()); at >= 0) {
            answer.url = assets.at(at).browser;
            // A private repository's assets download from the API alone.
            if (!m_config.token.isEmpty() && !m_tokenRefused && !assets.at(at).api.isEmpty())
                answer.url = assets.at(at).api;
        }
        done(SourceError(), answer);
    };
    get(apiUrl(QStringLiteral("/repos/") + repo + QStringLiteral("/releases/latest")),
        QStringLiteral("application/vnd.github+json"), true, kMaxRedirects, sink,
        kInactivityMs, kDeadlineMs);
}

void SourceGitHub::latestCommit(const QString &repo, ReleaseDone done)
{
    const auto sink = std::make_shared<JsonSink>();
    sink->handle = [repo, done = std::move(done)](const SourceError &error, const QJsonDocument &document) {
        if (error) {
            // Neither a release nor commits: there is no such public repository.
            done(error.kind == SourceError::Kind::NotFound
                    ? SourceError(SourceError::Kind::NoRepo, QStringLiteral("GitHub 上没有这个公开仓库"))
                    : error,
                {});
            return;
        }
        const auto sha = document.object().value(QLatin1String("sha")).toString();
        if (sha.isEmpty()) {
            done(SourceError(SourceError::Kind::NoRepo, QStringLiteral("GitHub 上没有这个公开仓库")), {});
            return;
        }
        SourceRelease answer;
        answer.repo = repo;
        answer.version = sha.left(12);
        answer.url = defaultApiBase() + QStringLiteral("/repos/") + repo
            + QStringLiteral("/zipball/") + sha;
        done(SourceError(), answer);
    };
    get(apiUrl(QStringLiteral("/repos/") + repo + QStringLiteral("/commits/HEAD")),
        QStringLiteral("application/vnd.github+json"), true, kMaxRedirects, sink,
        kInactivityMs, kDeadlineMs);
}

void SourceGitHub::download(const QString &url, const QString &dest, Done done)
{
    const auto sink = std::make_shared<DownloadSink>(dest, maxArchive);
    if (!sink->start()) {
        done(withDetail(SourceError(SourceError::Kind::Io, QStringLiteral("无法写入下载的压缩包")), dest));
        return;
    }
    sink->handle = std::move(done);
    // An asset from the API comes as itself with this, and as its description
    // without; a zipball refuses it.
    const auto accept = url.contains(QLatin1String("/releases/assets/"))
        ? QStringLiteral("application/octet-stream") : QString();
    get(mapUrl(url), accept, true, kMaxRedirects, sink, kInactivityMs, kDeadlineMs);
}

void SourceGitHub::cancelAll()
{
    for (auto *reply : std::as_const(m_replies)) {
        m_cancelled.insert(reply);
        reply->abort();
    }
}
