// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.
#include "ExtensionMarket.h"

#include "ExtensionInfo.h"
#include "ExtensionStore.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QUrl>

namespace {
constexpr qint64 kMaxArchiveBytes = 64LL * 1024 * 1024;
constexpr int kTransferTimeoutMs = 8000;
constexpr int kDownloadTimeoutMs = 120000;

QString indexUrlFromBase(QString base)
{
    base = base.trimmed();
    if (base.isEmpty())
        return {};
    if (base.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive))
        return base;
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    return base + QStringLiteral("/market/index.json");
}

// A market index can be a URL or a local file path.
QUrl requestUrl(const QString &raw)
{
    const QUrl url(raw);
    if (url.isValid() && !url.scheme().isEmpty())
        return url;
    return QUrl::fromLocalFile(QFileInfo(raw).absoluteFilePath());
}

} // namespace

QVariantMap ExtensionMarketItem::toVariant() const
{
    return {{QStringLiteral("id"), id},
            {QStringLiteral("name"), name},
            {QStringLiteral("type"), QStringLiteral("lyrics")},
            {QStringLiteral("author"), author},
            {QStringLiteral("version"), version},
            {QStringLiteral("description"), description},
            {QStringLiteral("updated"), updated},
            {QStringLiteral("preview"), preview},
            {QStringLiteral("download"), download},
            {QStringLiteral("sha256"), sha256},
            {QStringLiteral("size"), size},
            {QStringLiteral("installed"), installed},
            {QStringLiteral("localVersion"), localVersion},
            {QStringLiteral("updatable"), updatable}};
}

QString ExtensionMarket::environmentOverride()
{
    return qEnvironmentVariable("WAN_EXTENSIONS_MARKET_URL");
}

ExtensionMarket::ExtensionMarket(QObject *parent)
    : QObject(parent), m_net(new QNetworkAccessManager(this))
{
}

ExtensionMarket::~ExtensionMarket()
{
    abortReply();
}

QString ExtensionMarket::indexUrl() const
{
    // Check WAN_EXTENSIONS_MARKET_URL first, then the configured server, then the default.
    const QString override = environmentOverride();
    if (!override.isEmpty())
        return indexUrlFromBase(override);
    return indexUrlFromBase(m_server.isEmpty() ? ExtensionStore::defaultServer() : m_server);
}

void ExtensionMarket::abortReply()
{
    if (!m_reply)
        return;
    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
}

void ExtensionMarket::list(const QList<ExtensionInstalled> &installedNow, Done done)
{
    abortReply();
    const QUrl url = requestUrl(indexUrl());
    if (url.isEmpty() || !url.isValid()) {
        done(QStringLiteral("插件市场地址无效"), {});
        return;
    }

    QNetworkRequest request{url};
    request.setTransferTimeout(kTransferTimeoutMs);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    auto *reply = m_net->get(request);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, done, installedNow] {
        if (reply != m_reply)
            return;
        m_reply = nullptr;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            done(QStringLiteral("无法获取扩展列表：%1").arg(reply->errorString()), {});
            return;
        }
        const QByteArray data = reply->readAll();
        if (data.isEmpty()) {
            done(QStringLiteral("扩展列表为空"), {});
            return;
        }
        parseIndex(data, requestUrl(indexUrl()), installedNow, done);
    });
}

void ExtensionMarket::parseIndex(const QByteArray &data, const QUrl &base,
                                 const QList<ExtensionInstalled> &installedNow, Done done)
{
    QJsonParseError parse{};
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject()) {
        done(QStringLiteral("扩展列表格式错误：%1").arg(parse.errorString()), {});
        return;
    }
    const QJsonArray array = doc.object().value(QStringLiteral("plugins")).toArray();

    QHash<QString, ExtensionInstalled> local;
    for (const auto &entry : installedNow)
        local.insert(entry.id, entry);

    QVariantList items;
    QSet<QString> seen;
    for (const auto &value : array) {
        const QJsonObject obj = value.toObject();
        const QString id = obj.value(QStringLiteral("id")).toString();
        if (id.isEmpty() || seen.contains(id))
            continue;
        ExtensionMarketItem item;
        item.id = id;
        item.name = obj.value(QStringLiteral("name")).toString(id);
        if (!ExtensionInfo::isLyricInterface(obj))
            continue;
        seen.insert(id);
        item.author = obj.value(QStringLiteral("author")).toString();
        item.version = obj.value(QStringLiteral("version")).toString();
        item.description = obj.value(QStringLiteral("description")).toString();
        item.updated = obj.value(QStringLiteral("updated")).toString();
        const QString preview = obj.value(QStringLiteral("preview")).toString();
        const QString download = obj.value(QStringLiteral("download")).toString();
        item.preview = preview.isEmpty() ? QString() : base.resolved(QUrl(preview)).toString();
        item.download = download.isEmpty() ? QString() : base.resolved(QUrl(download)).toString();
        item.sha256 = obj.value(QStringLiteral("sha256")).toString();
        item.size = qint64(obj.value(QStringLiteral("size")).toDouble());

        if (auto it = local.constFind(id); it != local.constEnd()) {
            item.installed = true;
            item.localVersion = it->version;
            item.updatable = !it->version.isEmpty() && it->version != item.version;
        }
        items.append(item.toVariant());
    }
    done({}, items);
}

void ExtensionMarket::download(const ExtensionMarketItem &item,
                               const std::function<void(qint64, qint64)> &progress,
                               DownloadDone done)
{
    abortReply();
    const QUrl url(item.download);
    if (url.isEmpty() || !url.isValid()) {
        done(QStringLiteral("扩展包地址无效"), {});
        return;
    }

    QNetworkRequest request{url};
    request.setTransferTimeout(kDownloadTimeoutMs);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("WanMusic-Extensions"));
    auto *reply = m_net->get(request);
    m_reply = reply;

    if (progress) {
        connect(reply, &QNetworkReply::downloadProgress, this,
                [this, reply, progress](qint64 received, qint64 total) {
            if (reply != m_reply)
                return;
            if ((total > 0 && total > kMaxArchiveBytes) || received > kMaxArchiveBytes) {
                reply->abort();
                return;
            }
            progress(received, total);
        });
    }
    connect(reply, &QNetworkReply::finished, this, [this, reply, done, item] {
        if (reply != m_reply)
            return;
        m_reply = nullptr;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            done(reply->error() == QNetworkReply::OperationCanceledError
                     ? QStringLiteral("扩展包超过 64 MB，已取消下载")
                     : QStringLiteral("下载失败：%1").arg(reply->errorString()),
                 {});
            return;
        }
        const QByteArray archive = reply->readAll();
        if (archive.isEmpty()) {
            done(QStringLiteral("扩展包为空"), {});
            return;
        }
        if (archive.size() > kMaxArchiveBytes) {
            done(QStringLiteral("扩展包超过 64 MB"), {});
            return;
        }
        if (!item.sha256.isEmpty()) {
            const QString actual = QString::fromLatin1(
                QCryptographicHash::hash(archive, QCryptographicHash::Sha256).toHex());
            if (actual.compare(item.sha256, Qt::CaseInsensitive) != 0) {
                done(QStringLiteral("校验失败，扩展包可能已损坏"), {});
                return;
            }
        }
        done({}, archive);
    });
}
