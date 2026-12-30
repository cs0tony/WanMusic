// SPDX-License-Identifier: Apache-2.0

#include "CoverLoader.h"

#include <QAbstractItemView>
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFutureWatcher>
#include <QImageReader>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThreadPool>
#include <QtConcurrentRun>
#include <QtMath>

int CoverSize::pixels(const QWidget *widget) const
{
    const int px = qBound(1, qCeil(logical * (widget ? widget->devicePixelRatioF() : 1.0)), 1024);
    return adaptive ? (px + 15) / 16 * 16 : px;
}

CoverLoader *CoverLoader::instance()
{
    static CoverLoader s_loader;
    return &s_loader;
}

namespace {
constexpr qint64 kMaxResponseBytes = 16 * 1024 * 1024;

QString resolveCoverUrl(const QString &raw, int side)
{
    if (raw.startsWith(QLatin1String("data:"), Qt::CaseInsensitive))
        return raw;
    QString url = raw;
    url.replace(QStringLiteral("%7Bsize%7D"), QString::number(side), Qt::CaseInsensitive);
    url.replace(QStringLiteral("{size}"), QString::number(side));
    return url;
}

QString coverId(const QString &url)
{
    // data: 和很长的签名 URL 不应在每个尺寸、失败冷却记录中常驻。
    if (url.size() <= 512)
        return url;
    const QByteArrayView bytes(reinterpret_cast<const char *>(url.constData()), url.size() * 2);
    return QStringLiteral("sha256:") + QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QString coverKey(const QString &id, int side)
{
    // 不把 URL 中的 %xx（如 %20）误作 QString::arg 的后续占位符。
    return QString::number(side) + QLatin1Char(':') + id;
}

// 外层滚动页中的列表可高达几千行；只考虑祖先裁剪后实际可见的部分。
QRect visibleTarget(const QWidget *widget, const QModelIndex &index)
{
    if (!widget || !widget->isVisible())
        return {};
    if (const auto *view = qobject_cast<const QAbstractItemView *>(widget)) {
        if (!index.isValid() || index.model() != view->model())
            return {};
        const QRect row = view->visualRect(index);
        return view->viewport()->visibleRegion().intersects(row) ? row : QRect();
    }
    return widget->visibleRegion().isEmpty() ? QRect() : widget->rect();
}
}

CoverLoader::CoverLoader()
    : QObject(nullptr)
    , m_nam(new QNetworkAccessManager(this))
    , m_workers(new QThreadPool(this))
    , m_cache(24 * 1024 * 1024)
    , m_failed(2048)
{
    m_workers->setMaxThreadCount(3);
}

QPixmap CoverLoader::cached(const QString &raw, CoverSize size, const QWidget *widget) const
{
    const auto *hit = m_cache.object(coverKey(coverId(resolveCoverUrl(raw, size.request)), size.pixels(widget)));
    return hit ? hit->pixmap : QPixmap();
}

void CoverLoader::fetch(const QString &raw, CoverSize size, const QWidget *widget, const Callback &cb)
{
    request(raw, size, widget, {}, cb);
}

QPixmap CoverLoader::forPaint(const QString &raw, CoverSize size, const QWidget *widget,
                              const QModelIndex &index)
{
    return raw.isEmpty() ? QPixmap() : request(raw, size, widget, index, {});
}

QPixmap CoverLoader::request(const QString &raw, CoverSize size, const QWidget *widget,
                             const QModelIndex &index, const Callback &cb)
{
    const QString url = resolveCoverUrl(raw, size.request);
    const QString id = coverId(url);
    const int pixels = size.pixels(widget);
    const QString key = coverKey(id, pixels);
    if (const auto *pm = m_cache.object(key)) {
        const QPixmap hit = pm->pixmap;
        if (cb)
            cb(hit);
        return hit;
    }
    // 拖动窗口跨档时先借用上一档，等新图完成再局部重绘，不额外持有位图。
    QPixmap previous;
    const auto *original = m_cache.object(coverKey(id, 0));
    if (!cb && size.adaptive && original && !original->lastThumbnail.isEmpty()) {
        if (const auto *last = m_cache.object(original->lastThumbnail))
            previous = last->pixmap;
    }
    if (!cb && m_cacheOnly) {
        auto pending = m_pending.find(key);
        if (pending != m_pending.end())
            pending->sampled = true;
        return previous;
    }
    const auto *failure = m_failed.object(id);
    if (url.isEmpty() || (failure && !failure->hasExpired())) {
        if (cb)
            cb({});
        return previous;
    }
    if (!cb && visibleTarget(widget, index).isEmpty())
        return previous;

    auto [it, first] = m_pending.tryEmplace(key);
    it->adaptive |= size.adaptive;
    if (cb) {
        it->callbacks.append(cb);
    } else {
        const Target target(widget, index);
        if (!it->targets.contains(target))
            it->targets.append(target);
    }
    if (!first)
        return previous;

    it->id = id;
    const QUrl source(url);
    if (QDir::isAbsolutePath(url) || source.isLocalFile()) {
        decode(key, pixels, source.isLocalFile() ? source.toLocalFile() : url, {});
        return previous;
    }
    if (original && !original->data.isEmpty()) {
        decode(key, pixels, {}, original->data);
        return previous;
    }
    auto &download = m_downloads[id];
    download.adaptive |= size.adaptive;
    download.sizes.append({key, pixels});
    if (download.sizes.size() > 1)
        return previous;
    QNetworkRequest req(source);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(15000);
    QNetworkReply *reply = m_nam->get(req);
    reply->setReadBufferSize(kMaxResponseBytes + 1);
    connect(reply, &QNetworkReply::metaDataChanged, reply, [reply] {
        if (reply->header(QNetworkRequest::ContentLengthHeader).toLongLong() > kMaxResponseBytes)
            reply->abort();
    });
    connect(reply, &QNetworkReply::readyRead, reply, [reply] {
        if (reply->bytesAvailable() > kMaxResponseBytes)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, id] {
        reply->deleteLater();
        const auto download = m_downloads.take(id);
        const auto data = reply->error() == QNetworkReply::NoError && reply->bytesAvailable() <= kMaxResponseBytes
            ? reply->readAll() : QByteArray();
        // 网格宽度可变。小响应可直接在本地重新缩图，拒绝把大原图常驻内存。
        if (download.adaptive && !data.isEmpty() && data.size() <= 256 * 1024
            && reply->url().scheme() != QLatin1String("data"))
            m_cache.insert(coverKey(id, 0), new Cached{{}, data}, qMax<qsizetype>(512, data.size()));
        for (const auto &[key, pixels] : download.sizes) {
            if (!data.isEmpty())
                decode(key, pixels, {}, data);
            else
                deliver(key, {});
        }
    });
    return previous;
}

void CoverLoader::decode(const QString &key, int pixels, const QString &file, QByteArray data)
{
    auto *watcher = new QFutureWatcher<QImage>(this);
    connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, key] {
        watcher->deleteLater();
        deliver(key, QPixmap::fromImage(watcher->future().takeResult()));
    });
    // 工作线程只接触自有文件/字节，不保留视图、网络回复或加载器指针。
    watcher->setFuture(QtConcurrent::run(m_workers, [pixels, file, data = std::move(data)]() mutable {
        QBuffer buffer(&data);
        QImageReader reader;
        if (file.isEmpty()) {
            buffer.open(QIODevice::ReadOnly);
            reader.setDevice(&buffer);
        } else {
            reader.setFileName(file);
        }
        reader.setAutoTransform(true);
        // 给平滑缩小留一次 2x 采样余量。按短边裁方，同时约束极宽长图的解码大小。
        const QSize size = reader.size();
        if (!size.isEmpty()) {
            const int shortSide = qMin(size.width(), size.height());
            const int longSide = qMax(size.width(), size.height());
            const int cap = qCeil(qMin(3072.0, 2.0 * pixels * longSide / shortSide));
            if (longSide > cap)
                reader.setScaledSize(size.scaled(cap, cap, Qt::KeepAspectRatio).expandedTo({1, 1}));
        }
        QImage image = reader.read();
        if (image.isNull())
            return QImage();
        const int side = qMin(image.width(), image.height());
        if (image.width() != image.height())
            image = image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side);
        if (side > pixels)
            image = image.scaled(pixels, pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        return std::move(image).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }));
}

void CoverLoader::deliver(const QString &key, const QPixmap &pm)
{
    const Pending pending = m_pending.take(key);
    if (pm.isNull()) {
        m_cache.remove(coverKey(pending.id, 0));
        // 固定冷却，无重试定时器；到期后的下一次真实需求才会重试。
        m_failed.insert(pending.id, new QDeadlineTimer(30000));
    } else {
        m_failed.remove(pending.id);
        m_cache.insert(key, new Cached{pm, {}}, qMax<qsizetype>(512, pm.toImage().sizeInBytes()));
        if (pending.adaptive) {
            const QString sourceKey = coverKey(pending.id, 0);
            if (auto *original = m_cache.object(sourceKey))
                original->lastThumbnail = key;
            else
                m_cache.insert(sourceKey, new Cached{{}, {}, key}, 512);
        }
        if (pending.sampled)
            emit sampledCoverReady();
        for (const auto &[widget, index] : pending.targets) {
            const QRect area = visibleTarget(widget, index);
            if (area.isEmpty())
                continue;
            auto *target = const_cast<QWidget *>(widget.data());
            if (auto *view = qobject_cast<QAbstractItemView *>(target))
                target = view->viewport();
            target->update(area);
        }
    }
    for (const auto &cb : pending.callbacks)
        cb(pm);
}
