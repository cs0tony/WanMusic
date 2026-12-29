// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
#include "StreamCacheManager.h"
#include "sources/SourceStream.h"

#include <QDebug>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileInfoList>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QMultiMap>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QCryptographicHash>
#include <QtEndian>

#include <algorithm>
#include <utility>

namespace {

constexpr qint64 kProbeChunkBytes = 64 * 1024;   // 探测取文件头 64KB
constexpr qint64 kReadyGateBytes = 512 * 1024;   // Streamed 起播门控：已下载 >= 512KB
constexpr qint64 kReadyGateMinBytes = 128 * 1024; // 慢网兜底：等满 kReadyGateMaxWaitMs 后有这些就先起播
constexpr int kReadyGateMaxWaitMs = 2500;
constexpr int kFetchTimeoutMs = 15000;           // 传输超时（无数据交换才计时，长歌不受影响）
constexpr int kProbeTimeoutMs = 8000;            // 探测小请求快速失败，尽快回退乐观流式
constexpr int kProgressIntervalMs = 500;         // progressed 节流间隔
constexpr int kRetryDelaysMs[] = {1000, 2000, 4000};   // 已起播会话断线后的续传退避

// 与 DownloadManager 一致的浏览器 UA：不少音频 CDN 缺 UA 直接 403
const char kBrowserUa[] =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";

// 缓存键：调用方给了歌曲身份就用身份（在线播放 URL 带签名/时间戳，每次都不同），否则用 URL
QString cacheKeyFor(const QUrl &url, const QString &identity)
{
    const QByteArray seed = identity.isEmpty()
                                ? "url:" + url.toString(QUrl::FullyEncoded).toUtf8()
                                : "id:" + identity.toUtf8();
    return QString::fromLatin1(QCryptographicHash::hash(seed, QCryptographicHash::Sha1).toHex());
}

// 扩展名取 URL 路径后缀；拿不到 / 非法 / 与 .part 命名冲突时用 "bin"
QString extensionFor(const QUrl &url)
{
    QString ext = QFileInfo(url.path()).suffix().toLower();
    if (ext.size() > 8)
        ext.truncate(8);
    for (const QChar c : ext) {
        if (c.unicode() > 127 || !c.isLetterOrNumber())
            return QStringLiteral("bin");
    }
    if (ext.isEmpty() || ext == QLatin1String("part") || ext == QLatin1String("json"))
        return QStringLiteral("bin");
    return ext;
}

// 在线歌曲的键包含实际音质，独立于 WebDAV 的 URL 缓存。
QString songKey(const QString &identity)
{
    return cacheKeyFor({}, QStringLiteral("song-v2:") + identity);
}

bool validType(const QString &type)
{
    return type == "mp3" || type == "flac" || type == "m4a" || type == "aac"
        || type == "ogg" || type == "wav" || type == "opus" || type == "mp4";
}

QString metadataPath(const QString &audio)
{
    return audio.left(audio.lastIndexOf('.')) + QStringLiteral(".json");
}

void writeMetadata(const CachedSong &song, const QString &path, qint64 bytes)
{
    QJsonObject meta{{"quality", SourceStream::qualityName(song.quality)},
                     {"type", song.type}, {"size", bytes}};
    if (song.gain)
        meta["gain"] = *song.gain;
    if (song.peak)
        meta["peak"] = *song.peak;
    const QByteArray json = QJsonDocument(meta).toJson(QJsonDocument::Compact);
    QSaveFile file(metadataPath(path));
    if (!file.open(QIODevice::WriteOnly) || file.write(json) != json.size() || !file.commit())
        qWarning() << "[stream-cache] 无法提交歌曲缓存索引";
}

// 缓存目录可自选。清理、统计和淘汰只认管理器命名的文件。
QFileInfoList cacheFiles(const QString &dir)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{40}\\.[a-z0-9]{1,8}$"));
    QFileInfoList files = QDir(dir).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::NoSort);
    files.removeIf([](const QFileInfo &fi) { return !pattern.match(fi.fileName()).hasMatch(); });
    return files;
}

void touchFile(const QString &path)
{
    QFile touched(path);
    if (touched.open(QIODevice::ReadWrite))
        touched.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
}

// "bytes 0-65535/123456" → 123456（缺失 / "*" → -1）
qint64 totalFromContentRange(const QByteArray &value)
{
    const int slash = value.lastIndexOf('/');
    if (slash < 0)
        return -1;
    const QByteArray total = value.mid(slash + 1).trimmed();
    if (total == '*' || total.isEmpty())
        return -1;
    return total.toLongLong();
}

// "bytes 123456-999999/..." → 123456
qint64 startFromContentRange(const QByteArray &value)
{
    const int space = value.indexOf(' ');
    const int dash = value.indexOf('-', space + 1);
    if (space < 0 || dash < 0)
        return -1;
    bool ok = false;
    const auto start = value.mid(space + 1, dash - space - 1).trimmed().toLongLong(&ok);
    return ok ? start : -1;
}

int httpStatusOf(const QNetworkReply *reply)
{
    return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
}

// MP4/M4A/MOV（ftyp 容器）顶层 box 顺序：moov 出现在 mdat 之前才算 faststart 可流式。
// size==1 的 64bit largesize、结构异常（size<8 / size==0）、走出 64KB 头块都按
// 「不确定」处理 → 返回 false，让调用方保守地等完整下载。
bool headHasMoovBeforeMdat(const QByteArray &head)
{
    qint64 offset = 0;
    while (offset + 8 <= head.size()) {
        const uchar *box = reinterpret_cast<const uchar *>(head.constData()) + offset;
        const quint32 boxSize = qFromBigEndian<quint32>(box);
        const QByteArray type = head.mid(offset + 4, 4);
        if (boxSize == 1)
            return false;   // largesize：不确定
        if (type == "moov")
            return true;    // moov 在 mdat 之前：faststart
        if (type == "mdat")
            return false;   // mdat 在前：moov 在文件尾
        if (boxSize < 8)
            return false;   // 结构异常：不确定
        offset += boxSize;
    }
    return false;           // 头块内没走完顶层 box：不确定
}

} // namespace

CachedSong CachedSong::fromStream(const SourceStream::Descriptor &stream, int requestedQuality)
{
    CachedSong song;
    song.type = stream.type.trimmed().toLower();
    if (song.type.isEmpty()) {
        song.type = extensionFor(QUrl(stream.url));
        if (!validType(song.type))
            song.type = QStringLiteral("mp3");
    }
    song.quality = SourceStream::actualQuality(stream, requestedQuality);
    song.size = stream.size;
    if (stream.hasGain)
        song.gain = stream.gain;
    if (stream.hasPeak)
        song.peak = stream.peak;
    return song;
}

SourceStream::Descriptor CachedSong::descriptor() const
{
    SourceStream::Descriptor stream;
    stream.url = QUrl::fromLocalFile(path).toString();
    stream.type = type;
    stream.quality = SourceStream::qualityName(quality);
    stream.size = size;
    stream.hasSize = size > 0;
    stream.gain = gain.value_or(0);
    stream.peak = peak.value_or(0);
    stream.hasGain = gain.has_value();
    stream.hasPeak = peak.has_value();
    return stream;
}

// ---------------------------------------------------------------- session

StreamCacheSession::StreamCacheSession(StreamCacheManager *manager, const QUrl &url,
                                       const QString &key, const QString &partPath,
                                       const QString &finalPath)
    : QObject(manager)
    , m_manager(manager)
    , m_url(url)
    , m_key(key)
    , m_partPath(partPath)
    , m_finalPath(finalPath)
{
    m_retryTimer.setSingleShot(true);
    connect(&m_retryTimer, &QTimer::timeout, this, &StreamCacheSession::onFetchRetry);
}

void StreamCacheSession::start(const QVariantMap &headers)
{
    m_headers = headers;
    startProbe();
}

void StreamCacheSession::handleReleased()
{
    m_feeding->store(false, std::memory_order_release);
    m_retryTimer.stop();
    abortProbe();
    abortFetch();
    closePartFile();
    if (m_complete.load() && !m_finalized)
        tryFinalize();   // 边下边播期间 .part 交给了解码器，改名推迟到此刻
    if (!m_complete.load() && !m_failed.load()) {
        m_stopped.store(true, std::memory_order_release);
        emit progressed();   // feeding → false
    }
}

qint64 StreamCacheSession::partSize() const
{
    const QFileInfo info(m_partPath);
    return info.exists() ? qMax<qint64>(0, info.size()) : 0;
}

// ---------------------------------------------------------------- 探测

void StreamCacheSession::startProbe()
{
    m_phase = Phase::Probe;
    m_probeBuf.clear();
    m_probeHead.clear();
    m_probeStatus = 0;
    m_probeContentLength = -1;
    m_probeContentRange.clear();
    m_rangeOk = false;

    QNetworkRequest request(m_url);
    applyRequestHeaders(request);
    // 头 64KB：判 ftyp 容器与顶层 box 顺序，顺带确认 Range 支持和全量大小
    request.setRawHeader("Range", "bytes=0-" + QByteArray::number(kProbeChunkBytes - 1));
    request.setTransferTimeout(kProbeTimeoutMs);
    m_probeReply = m_manager->nam()->get(request);
    connect(m_probeReply, &QNetworkReply::readyRead, this, &StreamCacheSession::onProbeReadyRead);
    connect(m_probeReply, &QNetworkReply::finished, this, &StreamCacheSession::onProbeFinished);
}

void StreamCacheSession::onProbeReadyRead()
{
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply || reply != m_probeReply)
        return;
    m_probeBuf += reply->readAll();
    // 服务器无视 Range 回 200 全量时及时掐断，别把整首歌灌进内存
    if (m_probeBuf.size() > kProbeChunkBytes) {
        m_probeStatus = httpStatusOf(reply);
        m_probeContentLength = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
        m_probeContentRange = reply->rawHeader(QByteArrayLiteral("Content-Range"));
        finishProbe(false);
    }
}

void StreamCacheSession::onProbeFinished()
{
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply || reply != m_probeReply)
        return;
    m_probeStatus = httpStatusOf(reply);
    m_probeContentLength = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
    m_probeContentRange = reply->rawHeader(QByteArrayLiteral("Content-Range"));
    finishProbe(reply->error() != QNetworkReply::NoError && m_probeStatus != 200);
}

void StreamCacheSession::finishProbe(bool networkError)
{
    const QByteArray data = m_probeBuf.left(kProbeChunkBytes);
    if (QNetworkReply *reply = std::exchange(m_probeReply, nullptr)) {
        reply->disconnect(this);   // 先断回调再 abort，避免残余 finished 串进来
        if (reply->isRunning())
            reply->abort();
        reply->deleteLater();
    }
    m_probeBuf.clear();
    if (m_stopped || m_failed)
        return;   // 归还 / 失败期间掐断后的残余回调

    m_rangeOk = !networkError && m_probeStatus == 206 && startFromContentRange(m_probeContentRange) == 0;
    m_probeHead = (m_probeStatus == 206 || m_probeStatus == 200) ? data : QByteArray();
    if (m_probeStatus == 404 || m_probeStatus == 403 || m_probeStatus == 401) {
        // 地址已过期 / 无权限：重下也没用，直接失败让调用方回退直连
        failSession(QStringLiteral("HTTP %1").arg(m_probeStatus));
        return;
    }
    // 206 时 Content-Length 是段长，全量大小从 Content-Range 解出
    m_totalBytes = m_rangeOk ? totalFromContentRange(m_probeContentRange)
                             : (m_probeStatus == 200 ? m_probeContentLength : -1);
    if (m_song.size > 0) {
        if (m_totalBytes > 0 && m_totalBytes != m_song.size) {
            failSession(QStringLiteral("探测长度与插件声明不符"));
            return;
        }
        m_totalBytes = m_song.size;
    }
    decideStrategyAndFetch();
}

void StreamCacheSession::decideStrategyAndFetch()
{
    // 探测失败（网络错 / 无 Range 支持）按非 ftyp 处理 → 乐观 Streamed
    if (m_rangeOk && m_probeHead.size() >= 8 && m_probeHead.mid(4, 4) == QByteArrayLiteral("ftyp"))
        m_strategy = headHasMoovBeforeMdat(m_probeHead) ? Strategy::Streamed : Strategy::WaitForComplete;
    else
        m_strategy = Strategy::Streamed;

    // .part 续传基线：只有探测确认 Range 支持（206）后才可信，否则重下
    qint64 size = partSize();
    if (m_rangeOk && size > 0 && m_song.quality >= 0) {
        // 换签名或转码后内容可能已变；只拼接与本次探测前缀一致的残段。
        QFile file(m_partPath);
        const auto prefix = m_probeHead.left(size);
        if (prefix.isEmpty() || !file.open(QIODevice::ReadOnly) || file.read(prefix.size()) != prefix)
            size = 0;
    }
    if (m_totalBytes > 0 && size > m_totalBytes) {
        QFile::remove(m_partPath);   // 远端文件变了：残段作废
        size = 0;
    } else if (m_rangeOk && m_totalBytes > 0 && size == m_totalBytes && tryFinalize()) {
        // 上次已下载完整、只差转正（进程退出残留）：当完整命中处理
        initDirect(m_totalBytes);
        QMetaObject::invokeMethod(this, [this] { emitReady(); emit completed(); },
                                  Qt::QueuedConnection);
        return;
    }
    if (!m_rangeOk)
        size = 0;

    m_resumeBase = size;
    m_bytes = size;
    m_phase = Phase::Download;
    if (m_strategy == Strategy::Streamed && !m_finalized)
        m_localPath = m_partPath;   // 边下边播：解码器从头到尾读的就是这个 .part
    m_fetchClock.start();
    startFetch();
    emit progressed();
}

// ---------------------------------------------------------------- 下载

void StreamCacheSession::startFetch()
{
    if (m_fetchReply || m_failed || m_stopped)
        return;
    const bool resume = m_resumeBase > 0;
    closePartFile();
    m_partFile = new QFile(m_partPath, this);
    if (!m_partFile->open(resume ? QIODevice::WriteOnly | QIODevice::Append
                                 : QIODevice::WriteOnly | QIODevice::Truncate)) {
        failSession(QStringLiteral("无法写入缓存文件：%1").arg(m_partFile->errorString()));
        return;
    }

    QNetworkRequest request(m_url);
    applyRequestHeaders(request);
    if (resume)
        request.setRawHeader("Range",
                             "bytes=" + QByteArray::number(m_resumeBase) + QByteArrayLiteral("-"));
    request.setTransferTimeout(kFetchTimeoutMs);   // 无数据交换超时，卡死的 CDN 不至于挂死会话
    m_fetchValidated = false;
    m_fetchReply = m_manager->nam()->get(request);
    connect(m_fetchReply, &QNetworkReply::readyRead, this, &StreamCacheSession::onFetchReadyRead);
    connect(m_fetchReply, &QNetworkReply::finished, this, &StreamCacheSession::onFetchFinished);
}

// 断线重试：从 .part 现状续传
void StreamCacheSession::onFetchRetry()
{
    if (m_stopped || m_failed || m_complete || m_fetchReply)
        return;
    m_resumeBase = m_rangeOk ? partSize() : 0;
    m_bytes = m_resumeBase;
    startFetch();
}

// 首包校验：全新下载直接放行；续传时 200 = 服务器无视 Range（响应体是全量内容，
// 就地截断从 0 写）；206 = 校验 Content-Range 起点；其余（416 等）从头重下，只补试一次。
// 返回 false 表示调用方应立即返回，不再写当前响应。
bool StreamCacheSession::validateFetchResponse(int status, const QByteArray &contentRange)
{
    if (status == 404 || status == 403 || status == 401) {
        failSession(QStringLiteral("HTTP %1").arg(status));
        return false;
    }
    if (status == 206) {
        const qint64 total = totalFromContentRange(contentRange);
        if (total > 0 && (m_totalBytes <= 0 || total == m_totalBytes)
            && startFromContentRange(contentRange) == m_resumeBase) {
            m_totalBytes = total;
            return true;
        }
    }
    if (m_resumeBase <= 0) {
        if (status == 200)
            return true;
        failSession(QStringLiteral("无效的音频响应（%1）").arg(status));
        return false;
    }
    if (status == 200) {
        m_partFile->resize(0);
        m_resumeBase = 0;
        m_bytes = 0;
        return true;
    }
    // 起点对不上 / 416：掐断后从头重下
    abortFetch();
    if (m_fetchRestarted) {
        failSession(QStringLiteral("服务器未按请求范围返回数据"));
        return false;
    }
    m_fetchRestarted = true;
    m_resumeBase = 0;
    m_bytes = 0;
    closePartFile();
    startFetch();
    return false;
}

void StreamCacheSession::onFetchReadyRead()
{
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply || reply != m_fetchReply || !m_partFile)
        return;

    if (!m_fetchValidated) {
        m_fetchValidated = true;
        m_fetchStatus = httpStatusOf(reply);
        if (!validateFetchResponse(m_fetchStatus, reply->rawHeader(QByteArrayLiteral("Content-Range"))))
            return;
    }

    const QByteArray chunk = reply->readAll();
    if (chunk.isEmpty())
        return;
    // 短写（磁盘满 / 权限）必须让会话失败，否则留下截断的 .part 还标记完成
    const qint64 written = m_partFile->write(chunk);
    if (written != chunk.size()) {
        failSession(QStringLiteral("写入缓存失败：%1").arg(m_partFile->errorString()));
        return;
    }
    m_bytes += written;
    m_partFile->flush();   // 解码器从文件系统读 .part，数据必须尽快可见

    // 起播门控（仅 Streamed；WaitForComplete 等转正）
    if (!m_readyEmitted && m_strategy == Strategy::Streamed) {
        const bool whole = m_totalBytes > 0 && m_bytes >= m_totalBytes;
        if (whole || m_bytes >= kReadyGateBytes
            || (m_bytes >= kReadyGateMinBytes && m_fetchClock.elapsed() >= kReadyGateMaxWaitMs)) {
            emitReady();
        }
    }
    emitProgressedThrottled();
}

void StreamCacheSession::onFetchFinished()
{
    auto *reply = qobject_cast<QNetworkReply *>(sender());
    if (!reply || reply != m_fetchReply)
        return;
    const int error = int(reply->error());
    const int status = httpStatusOf(reply);
    const QString reason = QStringLiteral("HTTP %1，网络错误 %2").arg(status).arg(error);
    reply->disconnect(this);
    reply->deleteLater();
    m_fetchReply = nullptr;
    closePartFile();

    if (m_stopped || m_failed)
        return;   // 归还 / 失败时掐断的残余回调
    if (error != QNetworkReply::NoError) {
        handleFetchFailure(error, status, reason);
        return;
    }
    if (!m_fetchValidated || m_bytes <= 0 || partSize() != m_bytes
        || (m_totalBytes > 0 && m_bytes != m_totalBytes)) {
        handleFetchFailure(QNetworkReply::RemoteHostClosedError, status,
                           QStringLiteral("下载不完整（%1/%2）").arg(m_bytes).arg(m_totalBytes));
        return;
    }
    finishDownload();
}

void StreamCacheSession::handleFetchFailure(int networkError, int httpStatus, const QString &reason)
{
    Q_UNUSED(networkError)
    // 已起播的会话遇到临时性故障（断连 / 超时 / 5xx / 不完整）：从 .part 现状续传，有限次退避重试；
    // 重试间隔里 isFeeding() 保持 true，解码器在前沿等数据而不是报错。
    // 4xx（地址过期 / 无权限）与尚未起播的会话不重试：直接 failed，调用方回退直连。
    const bool permanent = httpStatus >= 400 && httpStatus < 500;
    if (m_readyEmitted && !permanent && m_retryLeft > 0) {
        const int delay = kRetryDelaysMs[std::size(kRetryDelaysMs) - m_retryLeft];   // 1s → 2s → 4s
        qWarning() << "[stream-cache] 下载中断，" << delay << "ms 后续传:" << reason;
        --m_retryLeft;
        emit progressed();
        m_retryTimer.start(delay);
        return;
    }
    failSession(reason);
}

void StreamCacheSession::finishDownload()
{
    m_feeding->store(false, std::memory_order_release);
    m_complete.store(true, std::memory_order_release);
    m_phase = Phase::Done;

    // .part 已经交给解码器（Streamed 起播后）：此刻改名会让还没来得及 open 的解码线程找不到
    // 文件，转正推迟到引用归还后（Windows 上文件被占用本来也改不了名）。
    // 尚未交出路径的（WaitForComplete，或小文件没经过门控就下完）现在转正，ready 给出正式路径。
    if (!m_partHandedOut && !tryFinalize()) {
        if (m_strategy == Strategy::WaitForComplete) {
            // 等完整播的会话没有可播文件：按失败上报，调用方回退直连
            m_complete.store(false, std::memory_order_release);
            failSession(QStringLiteral("缓存文件转正失败"));
            return;
        }
    }
    emit progressed();   // feeding → false
    emitReady();
    emit completed();
}

void StreamCacheSession::failSession(const QString &reason)
{
    if (m_failed.load())
        return;
    m_failed.store(true, std::memory_order_release);
    m_phase = Phase::Done;
    m_feeding->store(false, std::memory_order_release);
    m_retryTimer.stop();
    abortProbe();
    abortFetch();
    closePartFile();
    m_manager->forgetSession(this);   // 失败会话不再复用；下次 obtain 重新探测
    qWarning() << "[stream-cache] 下载失败:" << m_url.host();
    emit progressed();   // feeding → false
    emit failed(reason);
}

// .part → <key>.<ext>；目标已存在（陈旧缓存）先删。失败不删数据。
bool StreamCacheSession::tryFinalize()
{
    if (m_finalized)
        return true;
    closePartFile();
    QFile::remove(m_finalPath);
    if (!QFile::rename(m_partPath, m_finalPath)) {
        qWarning() << "[stream-cache] .part 转正失败:" << m_partPath;
        return false;
    }
    m_finalized = true;
    m_partHandedOut = false;
    m_localPath = m_finalPath;
    if (m_song.quality >= 0)
        writeMetadata(m_song, m_localPath, QFileInfo(m_finalPath).size());
    return true;
}

void StreamCacheSession::initDirect(qint64 fileSize)
{
    m_strategy = Strategy::Direct;
    m_feeding->store(false, std::memory_order_release);
    m_complete.store(true, std::memory_order_release);
    m_finalized = true;
    m_partHandedOut = false;
    m_phase = Phase::Done;
    m_localPath = m_finalPath;
    m_totalBytes = fileSize;
    m_bytes = fileSize;
}

void StreamCacheSession::emitReady()
{
    if (m_localPath == m_partPath)
        m_partHandedOut = true;
    if (m_readyEmitted)
        return;
    m_readyEmitted = true;
    emit ready();
}

void StreamCacheSession::closePartFile()
{
    if (QFile *file = std::exchange(m_partFile, nullptr)) {
        file->close();   // close 含 flush；完整性由 onFetchFinished 的长度校验兜底
        file->deleteLater();
    }
}

void StreamCacheSession::abortProbe()
{
    if (QNetworkReply *reply = std::exchange(m_probeReply, nullptr)) {
        reply->disconnect(this);   // 与 DownloadManager::abortCurrentDownload 同款：先断回调再 abort
        reply->abort();
        reply->deleteLater();
    }
}

void StreamCacheSession::abortFetch()
{
    if (QNetworkReply *reply = std::exchange(m_fetchReply, nullptr)) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
}

void StreamCacheSession::applyRequestHeaders(QNetworkRequest &request) const
{
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setRawHeader("User-Agent", kBrowserUa);
    for (auto it = m_headers.cbegin(); it != m_headers.cend(); ++it) {
        if (!it.key().isEmpty())
            request.setRawHeader(it.key().toUtf8(), it.value().toString().toUtf8());
    }
}

void StreamCacheSession::emitProgressedThrottled()
{
    if (m_progressClock.isValid() && m_progressClock.elapsed() < kProgressIntervalMs)
        return;
    m_progressClock.restart();
    emit progressed();
}

// ---------------------------------------------------------------- manager

StreamCacheManager::StreamCacheManager(QObject *parent)
    : QObject(parent)
    , m_nam(new QNetworkAccessManager(this))
{
}

void StreamCacheManager::setCacheDir(const QString &dir)
{
    if (dir.isEmpty())
        return;
    const QString normalized = QDir(dir).absolutePath();
    if (normalized == m_cacheDir)
        return;
    m_cacheDir = normalized;
    ensureDir();
}

void StreamCacheManager::setLimitBytes(qint64 bytes)
{
    m_limitBytes = bytes;
    pruneLru();
}

CachedSong StreamCacheManager::findSong(int source, const QString &trackId, int quality) const
{
    for (int level = qBound(0, quality, 2); level <= 2; ++level) {
        const auto hit = findExactSong(source, trackId, level);
        if (!hit.path.isEmpty()) return hit;
    }
    return {};
}

CachedSong StreamCacheManager::findExactSong(int source, const QString &trackId, int quality) const
{
    if (m_cacheDir.isEmpty() || source <= 0 || trackId.isEmpty() || quality < 0 || quality > 2)
        return {};
    const QString id = SourceStream::cacheKey(source, trackId, quality);
    if (id.isEmpty()) return {};
    const auto hit = readSong(songKey(id), quality);
    if (!hit.path.isEmpty()) touchFile(hit.path);
    return hit;
}

CachedSong StreamCacheManager::readSong(const QString &key, int quality) const
{
    const QString base = QDir(m_cacheDir).filePath(key);
    const QString part = base + ".part";
    if (m_deferredDeletes.contains(part))
        return {};

    CachedSong song;
    if (const auto *active = m_sessions.value(part)) {
        // Streamed 交出过路径时，完整下载也要等归还后才能改名。只信本进程的完成标志。
        if (!active->complete() || active->m_song.quality != quality)
            return {};
        song = active->m_song;
        song.path = active->localPath();
        song.size = active->downloadedBytes();
    } else {
        QFile index(base + ".json");
        const QFileInfo info(index);
        if (!info.isFile() || info.isSymLink() || info.size() > 4096 || !index.open(QIODevice::ReadOnly))
            return {};
        const auto meta = QJsonDocument::fromJson(index.read(4096)).object();
        if (meta["quality"].toString() != SourceStream::qualityName(quality))
            return {};
        song.type = meta["type"].toString();
        if (!validType(song.type))
            return {};
        song.path = base + '.' + song.type;
        song.quality = quality;
        song.size = meta["size"].toInteger();
        if (meta["gain"].isDouble())
            song.gain = meta["gain"].toDouble();
        if (meta["peak"].toDouble() > 0)
            song.peak = meta["peak"].toDouble();
    }
    const QFileInfo file(song.path);
    if (song.size <= 0 || !file.isFile() || file.isSymLink()
        || !file.isReadable() || file.size() != song.size)
        return {};
    return song;
}

StreamCacheSession *StreamCacheManager::obtain(const QUrl &url, const QVariantMap &headers,
                                               const QString &cacheKey, const CachedSong *song)
{
    const bool localHit = song && !song->path.isEmpty() && url.isLocalFile();
    if (!localHit && url.scheme() != "http" && url.scheme() != "https")
        return nullptr;
    if (song && (!validType(song->type) || song->quality < 0 || song->quality > 2 || cacheKey.isEmpty()))
        return nullptr;
    if (m_cacheDir.isEmpty())
        return nullptr;

    const QString key = song ? songKey(cacheKey) : cacheKeyFor(url, cacheKey);
    const QString base = QDir(m_cacheDir).filePath(key);
    const QString partPath = base + ".part";
    if (QFileInfo(partPath).isSymLink() || m_deferredDeletes.contains(partPath))
        return nullptr;
    if (auto *session = m_sessions.value(partPath)) {
        ++session->m_refCount;
        if (session->m_readyEmitted)
            QMetaObject::invokeMethod(session, [session] { emit session->ready(); },
                                      Qt::QueuedConnection);
        if (session->complete())
            QMetaObject::invokeMethod(session, [session] { emit session->completed(); },
                                      Qt::QueuedConnection);
        return session;
    }

    // 插件流的命中必须来自完整索引，不能让同名残缺文件在拿到 URL 后被二次命中。
    const CachedSong hit = song ? readSong(key, song->quality) : CachedSong{};
    if (localHit && hit.path != song->path)
        return nullptr;
    const QString finalPath = !hit.path.isEmpty() ? hit.path
                              : base + '.' + (song ? song->type : extensionFor(url));
    if (QFileInfo(finalPath).isSymLink() || (song && QFileInfo(metadataPath(finalPath)).isSymLink()))
        return nullptr;

    auto *session = new StreamCacheSession(this, url, key, partPath, finalPath);
    if (song)
        session->m_song = hit.path.isEmpty() ? *song : hit;
    m_sessions.insert(partPath, session);
    session->m_refCount = 1;
    pruneLru();
    const QFileInfo file(finalPath);
    if (song ? !hit.path.isEmpty() : (file.isFile() && file.size() > 0)) {
        session->initDirect(file.size());
        if (!localHit)
            touchFile(finalPath);
        QMetaObject::invokeMethod(session, [session] { session->emitReady(); emit session->completed(); },
                                  Qt::QueuedConnection);
    } else {
        session->start(headers);
    }
    return session;
}

void StreamCacheManager::release(StreamCacheSession *s)
{
    if (!s)
        return;
    if (s->m_refCount <= 0) {
        qWarning() << "[stream-cache] release 引用计数异常（重复 release?）:" << s->m_key;
        return;
    }
    if (--s->m_refCount > 0)
        return;
    s->handleReleased();
    // 无引用会话不持有旧 URL、请求头或旧目录。下次按磁盘上的 .part 和新 URL 重新探测。
    forgetSession(s);
    s->deleteLater();
    onSessionSettled();
    pruneLru();
}

void StreamCacheManager::discard(StreamCacheSession *s)
{
    if (!s)
        return;
    s->m_retryTimer.stop();
    s->abortProbe();
    s->abortFetch();
    s->closePartFile();
    forgetSession(s);
    // 标记失败：解码线程的供数探针立即变 false，不再为这份文件等数据
    s->m_failed.store(true, std::memory_order_release);
    s->m_feeding->store(false, std::memory_order_release);
    s->m_refCount = 0;
    // 解码器可能还开着这个文件：类 Unix 上删除后已打开的句柄仍可读，Windows 上删不掉就留着
    QFile::remove(s->m_partPath);
    QFile::remove(s->m_finalPath);
    if (s->m_song.quality >= 0)
        QFile::remove(metadataPath(s->m_finalPath));
    s->deleteLater();
    onSessionSettled();
}

qint64 StreamCacheManager::cacheUsageBytes() const
{
    if (m_cacheDir.isEmpty())
        return -1;
    qint64 total = 0;
    const QFileInfoList files = cacheFiles(m_cacheDir);
    for (const QFileInfo &fi : files)
        total += fi.size();
    return total;
}

qint64 StreamCacheManager::clearCache()
{
    if (m_cacheDir.isEmpty())
        return -1;
    const QDir dir(m_cacheDir);
    if (!dir.exists() || !dir.isReadable())
        return -1;
    qint64 remaining = 0;
    bool failed = false;
    const QSet<QString> protect = protectedSessionPaths();
    // 包括尚未出现的正式文件和元数据，避免活跃 .part 在归还转正时逃过清理。
    for (const auto &path : protect)
        if (QFileInfo(path).absolutePath() == m_cacheDir)
            m_deferredDeletes.insert(path);
    const QFileInfoList files = cacheFiles(m_cacheDir);
    for (const QFileInfo &fi : files) {
        const QString path = fi.absoluteFilePath();
        if (protect.contains(path)) {
            // 活跃会话还占着：登记延迟删除，等引用归零 / 网络停止后补删
            remaining += fi.size();
            continue;
        }
        if (!QFile::remove(path) && QFileInfo::exists(path))
            failed = true;
    }
    return failed ? -1 : remaining;
}

void StreamCacheManager::forgetSession(const StreamCacheSession *session)
{
    const auto it = m_sessions.constFind(session->m_partPath);
    if (it != m_sessions.cend() && it.value() == session)
        m_sessions.erase(it);
}

// 活跃会话（引用 > 0 或网络在途）涉及的文件：LRU 与 clearCache 都不得删除
QSet<QString> StreamCacheManager::protectedSessionPaths() const
{
    QSet<QString> paths;
    paths.reserve(m_sessions.size() * 2);
    for (const StreamCacheSession *s : std::as_const(m_sessions)) {
        if (s->m_refCount <= 0 && !s->networkActive())
            continue;   // 空闲会话不占保护名额
        paths.insert(s->m_partPath);
        paths.insert(s->m_finalPath);
        if (s->m_song.quality >= 0)
            paths.insert(metadataPath(s->m_finalPath));
    }
    return paths;
}

// LRU：超限时按 mtime 从老到新淘汰，闲置残段也计入上限。活跃会话始终保护。
void StreamCacheManager::pruneLru()
{
    if (m_limitBytes <= 0 || m_cacheDir.isEmpty())
        return;
    const QDir dir(m_cacheDir);
    if (!dir.exists())
        return;
    const QFileInfoList files = cacheFiles(m_cacheDir);
    qint64 total = 0;
    for (const auto &fi : files)
        total += fi.size();
    if (total <= m_limitBytes)
        return;

    const auto protect = protectedSessionPaths();
    QMultiMap<qint64, QFileInfo> byMtime;
    QSet<QString> paired;
    for (const QFileInfo &fi : files) {
        const QString path = fi.absoluteFilePath();
        if (path.endsWith(".json"))
            continue;
        if (!path.endsWith(".part"))
            paired.insert(metadataPath(path));
        if (!protect.contains(path))
            byMtime.insert(fi.lastModified().toMSecsSinceEpoch(), fi);
    }
    for (const QFileInfo &fi : files) {
        const QString path = fi.absoluteFilePath();
        if (path.endsWith(".json") && !paired.contains(path) && !protect.contains(path))
            byMtime.insert(fi.lastModified().toMSecsSinceEpoch(), fi);
    }
    while (total > m_limitBytes && !byMtime.isEmpty()) {
        auto it = byMtime.constBegin();
        const QFileInfo fi = it.value();
        byMtime.erase(it);
        if (protect.contains(fi.absoluteFilePath()))
            continue;   // 双保险：会话可能在扫描过程中变为活跃
        const qint64 size = fi.size();
        if (QFile::remove(fi.absoluteFilePath())) {
            total -= size;
            if (fi.suffix() == "part" || fi.suffix() == "json")
                continue;
            const QString index = metadataPath(fi.absoluteFilePath());
            const qint64 metaSize = QFileInfo(index).size();
            if (!protect.contains(index) && QFile::remove(index))
                total -= metaSize;
        } else
            break;   // 删不掉（被占用）：避免死循环
    }
}

// clearCache 欠下的延迟删除：保护名单里没有的现在补删
void StreamCacheManager::onSessionSettled()
{
    if (m_deferredDeletes.isEmpty())
        return;
    const QSet<QString> protect = protectedSessionPaths();
    for (auto it = m_deferredDeletes.begin(); it != m_deferredDeletes.end();) {
        if (protect.contains(*it)) {
            ++it;
            continue;
        }
        QFile::remove(*it);
        it = m_deferredDeletes.erase(it);
    }
}

void StreamCacheManager::ensureDir()
{
    if (!m_cacheDir.isEmpty() && !QDir().mkpath(m_cacheDir))
        qWarning() << "[stream-cache] 无法创建缓存目录:" << m_cacheDir;
}
