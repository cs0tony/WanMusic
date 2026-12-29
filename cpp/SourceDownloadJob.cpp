// SPDX-License-Identifier: Apache-2.0
#include "SourceDownloadJob.h"

#include "Config.h"
#include "DownloadFiles.h"
#include "LocalLyricsReader.h"
#include "MediaIdentity.h"
#include "playback/Playback.h"
#include "sources/SourceRemote.h"
#include "sources/SourceSession.h"
#include "sources/SourceSessionManager.h"
#include "sources/SourceStream.h"

#include <QDir>
#include <QFutureWatcher>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QThread>
#include <QtConcurrentRun>

namespace {
const QStringList extensions{"mp3", "flac", "wav", "ogg", "opus", "m4a", "aac", "alac", "ape", "wma"};

QString audioFormat(const QByteArray &head, QString declared)
{
    // A CDN sometimes returns a sign-in page with status 200 or an incorrect suffix.
    if (head.startsWith("fLaC")) return "flac";
    if (head.startsWith("RIFF") && head.mid(8, 4) == "WAVE") return "wav";
    if (head.startsWith("OggS")) return head.contains("OpusHead") ? "opus" : "ogg";
    if (head.mid(4, 4) == "ftyp") return "m4a";
    if (head.startsWith("MAC ")) return "ape";
    if (head.startsWith("ID3")) return declared == "flac" || declared == "aac" ? declared : "mp3";
    if (head.size() >= 2 && quint8(head[0]) == 0xff && (quint8(head[1]) & 0xe0) == 0xe0)
        return (quint8(head[1]) & 6) == 0 ? "aac" : "mp3";
    if (head.startsWith(QByteArray::fromHex("3026b2758e66cf11"))) return "wma";
    return {};
}

QString cleanName(QString name)
{
    static const QRegularExpression unsafe(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1F]"));
    static const QRegularExpression edges(QStringLiteral("^[.\\s]+|[.\\s]+$"));
    name.replace(unsafe, "_").remove(edges);
    if (name.toUtf8().size() > 200) {
        QByteArray bytes;
        for (char32_t u : name.left(201).toUcs4()) {
            const auto next = QString::fromUcs4(&u, 1).toUtf8();
            if (bytes.size() + next.size() > 200) break;
            bytes += next;
        }
        name = QString::fromUtf8(bytes).remove(edges);
    }
    return name.isEmpty() ? QStringLiteral("未知歌曲") : name;
}

template<class Work, class Done>
void background(QObject *owner, Work work, Done done)
{
    auto *watcher = new QFutureWatcher<QString>(owner);
    QObject::connect(watcher, &QFutureWatcher<QString>::finished, owner, [watcher, done] {
        watcher->deleteLater();
        done(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run(std::move(work)));
}
} // namespace

struct SourceDownloadJob::Stage {
    QString path;
    ~Stage() { if (!path.isEmpty()) QFile::remove(path); }
};

QString SourceDownloadJob::baseName(const QVariantMap &song, const QString &pattern)
{
    const QString artist = song.value("artist").toString().trimmed();
    const QString title = song.value("title").toString().trimmed();
    if (pattern.isEmpty() || (artist.isEmpty() && pattern == "{artist} - {title}"))
        return cleanName(title);
    static const QRegularExpression field(QStringLiteral("\\{(artist|title|album)\\}"));
    QString name;
    qsizetype pos = 0;
    for (const auto &m : field.globalMatch(pattern)) {
        name += pattern.mid(pos, m.capturedStart() - pos);
        name += song.value(m.captured(1)).toString().trimmed();
        pos = m.capturedEnd();
    }
    return cleanName(name + pattern.mid(pos));
}

QVariantMap SourceDownloadJob::options(int source, const QString &id, const QVariantMap &song,
                                       const QString &directory)
{
    // Snapshot user settings at enqueue time. Do not trust plugin row fields
    // as file paths, transfer headers, quality, or switches.
    auto *cfg = Config::instance();
    QVariantMap meta{{"source",source}, {"hash",id}, {"providerId", MediaIdentity::providerId(source)},
                     {"directory", directory}, {"duration", song.value("duration").toInt()},
                     {"downloadAllowFallback",cfg->downloadAllowFallback()},
                     {"downloadMetadata",cfg->downloadMetadata()}, {"downloadLyrics",cfg->downloadLyrics()},
                     {"downloadCover",cfg->downloadCover()}, {"downloadEmbed",cfg->downloadEmbed()},
                     {"downloadAutoImport",cfg->downloadAutoImport()}, {"downloadConflict",cfg->downloadConflict()}};
    for (auto key : {"title", "artist", "album", "cover"})
        meta.insert(key, song.value(key).toString());
    if (meta.value("title").toString().isEmpty())
        meta["title"] = song.value("name", id).toString();
    const int requested = cfg->downloadQuality();
    meta["requested"] = qBound(0, requested < 0 ? cfg->soundQuality() : requested, 2);
    const QString picked = song.value("saveName").toString();
    const QFileInfo file(picked);
    meta["base"] = picked.isEmpty() ? baseName(meta, cfg->downloadNamePattern())
        : cleanName(extensions.contains(file.suffix().toLower()) ? file.completeBaseName() : picked);
    return meta;
}

SourceDownloadJob::SourceDownloadJob(SourceSessionManager *sources, QNetworkAccessManager *network,
                                     const QVariantMap &options, QObject *parent)
    : QObject(parent), m_sources(sources), m_network(network), m_meta(options),
      m_source(options.value("source").toInt()), m_id(options.value("hash").toString()),
      m_requested(options.value("requested").toInt()), m_stage(new Stage)
{}

SourceDownloadJob::~SourceDownloadJob() { cancel(); }

void SourceDownloadJob::cancel()
{
    m_stopped = true;
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply.clear();
    }
    m_file.close();
}

void SourceDownloadJob::fail(const QString &reason)
{
    if (m_stopped) return;
    cancel();
    emit done(reason, {});
}

void SourceDownloadJob::warn(const QString &warning)
{
    if (!warning.isEmpty()) m_warnings.append(warning);
}

SourceSession *SourceDownloadJob::session() const
{
    if (!m_sources || !m_sources->isEnabled(m_source) || m_sources->isRemote(m_source)
        || m_sources->idFor(m_source) != m_meta.value("providerId").toString()) return nullptr;
    auto *s = m_sources->session(m_source);
    return s && !s->manifest().isRemote() ? s : nullptr;
}

void SourceDownloadJob::start()
{
    if (m_stopped) return;
    auto *s = session();
    if (!s) return fail(tr("音源已停用或不提供音频流"));
    if (s->exportsKnown() && !s->exports().contains("stream"))
        return fail(tr("该音源未提供音频流"));
    const QDir dir(m_meta.value("directory").toString());
    if (!dir.isAbsolute() || !dir.mkpath("."))
        return fail(tr("无法创建下载目录"));
    QTemporaryFile temp(dir.filePath(".wanmusic-XXXXXX.part"));
    if (!temp.open()) return fail(tr("无法写入下载目录"));
    temp.setAutoRemove(false);
    m_stage->path = temp.fileName();
    temp.close();
    resolve(m_requested);
}

void SourceDownloadJob::resolve(int quality)
{
    m_level = quality;
    if (!session()) return fail(tr("音源已停用"));
    if (Config::instance()->streamCacheEnabled()) {
        auto *cache = Playback::create(nullptr, nullptr)->streamCacheManager();
        const auto hit = cache->findExactSong(m_source, m_id, quality);
        // Pin the file before yielding to the event loop: playback may release
        // the last reader and finalize a completed .part under another name.
        auto input = QSharedPointer<QFile>::create(hit.path);
        if (!hit.path.isEmpty() && input->open(QIODevice::ReadOnly)) {
            input->moveToThread(nullptr);
            m_meta.remove("bitRate");
            m_meta["quality"] = hit.quality;
            m_meta["type"] = hit.type;
            background(this, [hit, input, stage = m_stage]() -> QString {
                input->moveToThread(QThread::currentThread());
                QFile output(stage->path);
                if (!output.open(QIODevice::WriteOnly)) return "miss";
                while (!input->atEnd()) {
                    const auto chunk = input->read(256*1024);
                    if (chunk.isEmpty() || output.write(chunk) != chunk.size()) return "miss";
                }
                return output.flush() && output.size() == hit.size ? QString() : QStringLiteral("miss");
            }, [this, quality](const QString &error) {
                if (m_stopped) return;
                if (error.isEmpty()) audioReady();
                else requestLevel(quality);
            });
            return;
        }
    }
    requestLevel(quality);
}

void SourceDownloadJob::requestLevel(int quality)
{
    // An earlier response may have offered a lower tier. Use that stream only
    // after checking the intervening levels and this tier's own cache.
    if (quality == m_offerLevel) return receiveStream(m_offer, quality);
    auto *s = session();
    if (!s) return fail(tr("音源已停用"));
    s->request("stream", QVariantMap{{"id",m_id}, {"quality",SourceStream::qualityName(quality)}}, 0,
        [self = QPointer(this), quality](const QString &code, const QString &, const QVariant &value) {
        if (!self || self->m_stopped) return;
        if (!self->session()) return self->fail(tr("音源已停用"));
        const auto d = SourceStream::parse(value);
        const bool fallback = self->m_meta.value("downloadAllowFallback").toBool();
        if (!code.isEmpty() || !d.usable()) {
            if ((code.isEmpty() || code == "unavailable") && fallback && quality > 0)
                return self->resolve(quality - 1);
            if (code == "signIn") return self->fail(tr("请先登录此音源"));
            if (code == "setup") return self->fail(tr("请先配置此音源"));
            if (code == "unsupported") return self->fail(tr("该音源未提供音频流"));
            return self->fail(tr("歌曲或所选音质不可用"));
        }
        const int actual = SourceStream::actualQuality(d, quality);
        if (actual < quality) {
            if (!fallback) return self->fail(tr("音源返回了较低音质，已按设置跳过"));
            self->m_offer = d;
            self->m_offerLevel = actual;
            return self->resolve(quality - 1);
        }
        self->receiveStream(d, actual);
    });
}

void SourceDownloadJob::receiveStream(const SourceStream::Descriptor &stream, int actual)
{
    m_meta["quality"] = actual;
    m_meta["type"] = stream.type.toLower();
    m_meta["bitRate"] = stream.bitRate;
    m_expected = stream.size;
    m_file.setFileName(m_stage->path);
    if (!m_file.open(QIODevice::WriteOnly)) return fail(tr("无法创建下载文件"));
    fetch(QUrl(stream.url), stream.headers, false);
}

void SourceDownloadJob::fetch(QUrl url, QVariantMap headers, bool cover, int hops)
{
    if (m_stopped) return;
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()
        || (url.scheme() != "https" && url.scheme() != "http") || hops > 5) {
        if (!cover) return fail(tr("音源返回的下载地址无效"));
        warn(tr("封面不可用"));
        return requestLyrics();
    }
    QNetworkRequest request(url);
    request.setTransferTimeout(cover ? 12000 : 45000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    for (auto it = headers.cbegin(); it != headers.cend(); ++it) {
        const auto key = it.key().toLatin1().toLower(), value = it.value().toString().toUtf8();
        static const QRegularExpression allowedName("^[a-z0-9_-]+$");
        if (allowedName.match(QString::fromLatin1(key)).hasMatch()
            && key != "host" && key != "range" && key != "content-length"
            && key != "transfer-encoding" && key != "connection" && key != "proxy-authorization"
            && !value.contains('\r') && !value.contains('\n') && !value.contains('\0'))
            request.setRawHeader(key, value);
    }
    request.setRawHeader("Accept-Encoding", "identity");
    auto *reply = m_network->get(request);
    m_reply = reply;
    reply->setReadBufferSize(256 * 1024);
    auto drain = [this, reply, cover] {
        const auto data = reply->readAll();
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) return;
        if (cover) {
            if (m_cover.size() + data.size() > 10 * 1024 * 1024) reply->abort();
            else m_cover += data;
        } else if (m_file.write(data) != data.size()) {
            fail(tr("写入失败，请检查剩余空间"));
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, drain);
    if (!cover) {
        m_clock.start();
        connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
            if (total <= 0) total = m_expected;
            if (total > 0 && m_clock.elapsed() >= 100) {
                m_clock.restart();
                emit progress(qBound(0., double(received) / total, 1.) * .95);
            }
        });
    }
    connect(reply, &QNetworkReply::finished, this, [=, this] {
        if (m_stopped || reply != m_reply) return;
        if (reply->bytesAvailable()) drain();
        if (m_stopped || reply != m_reply) return;
        m_reply.clear();
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QUrl target = reply->attribute(QNetworkRequest::RedirectionTargetAttribute).toUrl();
        if (status >= 300 && status < 400 && !target.isEmpty()) {
            const auto next = url.resolved(target);
            const bool same = url.scheme() == next.scheme() && url.host() == next.host()
                           && url.port() == next.port();
            if (url.scheme() != "https" || next.scheme() == "https")
                return fetch(next, same ? headers : QVariantMap{}, cover, hops + 1);
        }
        const bool ok = reply->error() == QNetworkReply::NoError && status == 200;
        if (cover) {
            if (ok && !m_cover.isEmpty()) m_meta["coverData"] = m_cover;
            else warn(tr("封面下载失败"));
            return requestLyrics();
        }
        if (!ok && status == 200) return fail(tr("下载不完整，请重试"));
        if (!ok) return fail(status ? tr("服务器响应异常（HTTP %1）").arg(status) : tr("网络连接失败"));
        const auto length = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        if (!m_file.flush() || !m_file.size() || (length > 0 && m_file.size() != length)
            || (m_expected > 0 && m_file.size() != m_expected))
            return fail(tr("下载不完整，请重试"));
        m_file.close();
        audioReady();
    });
}

QString SourceDownloadJob::availablePath() const
{
    const QDir dir(m_meta.value("directory").toString());
    const auto base = m_meta.value("base").toString();
    const auto suffix = "." + m_meta.value("type").toString();
    for (int i = 0; i < 10000; ++i) {
        const QString stem = dir.filePath(i ? base + QStringLiteral(" (%1)").arg(i) : base);
        const QFileInfo file(stem + suffix);
        if (!file.exists() && !file.isSymLink() && !QFileInfo::exists(stem + ".json")
            && !QFileInfo::exists(stem + ".lrc") && !QFileInfo::exists(stem + ".jpg"))
            return file.filePath();
        if (m_meta.value("downloadConflict").toInt() == 1) break;
    }
    return {};
}

void SourceDownloadJob::audioReady()
{
    QFile file(m_stage->path);
    if (!file.open(QIODevice::ReadOnly)) return fail(tr("下载文件无法读取"));
    const QString type = audioFormat(file.read(8192), m_meta.value("type").toString());
    file.close();
    if (type.isEmpty()) return fail(tr("未收到有效的音频文件"));
    SourceStream::Descriptor verified;
    verified.type = type;
    verified.bitRate = m_meta.value("bitRate").toLongLong();
    const int actual = SourceStream::actualQuality(verified, m_meta.value("quality").toInt());
    if (actual < m_requested && !m_meta.value("downloadAllowFallback").toBool())
        return fail(tr("音频实际音质较低，已按设置跳过"));
    // A source can label a lossy payload as lossless. Re-enter the next
    // tier before publishing it, even when only the file header reveals this.
    if (actual < m_level) return resolve(m_level - 1);
    const auto staged = m_stage->path + "." + type;
    if (!file.rename(staged)) return fail(tr("暂存音频失败"));
    m_stage->path = staged;
    m_meta["type"] = type;
    m_path = availablePath();
    if (m_path.isEmpty()) return fail(tr("同名文件已存在，已跳过"));
    m_meta["quality"] = actual;
    if (actual < m_requested) warn(tr("所选音质不可用，已降级"));
    if (actual > m_requested) warn(tr("音源提供了更高音质"));
    emit resolved(actual, type, m_path);
    emit progress(.96);
    if (m_meta.value("downloadCover").toBool() && !m_meta.value("cover").toString().isEmpty())
        fetch(QUrl(m_meta.value("cover").toString()), {}, true);
    else requestLyrics();
}

void SourceDownloadJob::requestLyrics()
{
    auto *s = session();
    if (!s) return fail(tr("音源已停用"));
    if (!m_meta.value("downloadLyrics").toBool()
        || (s->exportsKnown() && !s->exports().contains("lyrics"))) return prepare();
    s->request("lyrics", QVariantMap{{"id",m_id}}, 0,
        [self = QPointer(this)](const QString &code, const QString &, const QVariant &value) {
        if (!self || self->m_stopped) return;
        if (code.isEmpty()) {
            const auto parsed = SourceLyrics::convert(value, [](const QString &lrc) {
                const auto parsed = LocalLyricsReader::parseLrcWithTranslation(lrc);
                return SourceLyrics::Parsed{parsed.lyrics, parsed.translate};
            });
            self->m_meta["lyrics"] = parsed.lines;
            self->m_meta["translate"] = parsed.translate;
        } else if (code != "unsupported" && code != "unavailable") self->warn(tr("歌词获取失败"));
        self->prepare();
    });
}

void SourceDownloadJob::prepare()
{
    background(this, [stage = m_stage, path = m_path, meta = m_meta] {
        return DownloadFiles::prepare(stage->path, path, meta);
    }, [this](const QString &warning) {
        if (m_stopped) return;
        warn(warning);
        publish();
    });
}

void SourceDownloadJob::publish()
{
    if (!session()) return fail(tr("音源已停用"));
    // Serialize collision resolution with publication on the daemon event loop.
    m_path = availablePath();
    if (m_path.isEmpty()) return fail(tr("同名文件已存在，已跳过"));
    if (!QFile::rename(m_stage->path, m_path)) return fail(tr("保存文件失败，请检查下载目录"));
    m_stage->path.clear();
    m_published = true;
    emit resolved(m_meta.value("quality").toInt(), m_meta.value("type").toString(), m_path);
    background(this, [path = m_path, meta = m_meta] {
        return DownloadFiles::record(path, meta);
    }, [this](const QString &warning) {
        if (m_stopped) return;
        warn(warning);
        emit done({}, m_warnings.join(" · "));
    });
}
