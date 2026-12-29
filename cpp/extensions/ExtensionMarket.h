// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "ExtensionStore.h"

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>
#include <QVariantMap>
#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

// Market metadata plus installation status from the local store.
struct ExtensionMarketItem
{
    QString id;
    QString name;
    QString author;
    QString version;
    QString description;
    QString updated;
    QString preview;      // absolute URL, when the index names one
    QString download;     // absolute URL, when the index names one
    QString sha256;
    qint64 size = 0;
    bool installed = false;
    QString localVersion;
    bool updatable = false;

    QVariantMap toVariant() const;
    // Back from an item's own toVariant (the RPC answers carry it along).
    static ExtensionMarketItem fromVariant(const QVariantMap &map)
    {
        ExtensionMarketItem item;
        item.id = map.value(QStringLiteral("id")).toString();
        item.name = map.value(QStringLiteral("name")).toString();
        item.author = map.value(QStringLiteral("author")).toString();
        item.version = map.value(QStringLiteral("version")).toString();
        item.description = map.value(QStringLiteral("description")).toString();
        item.updated = map.value(QStringLiteral("updated")).toString();
        item.preview = map.value(QStringLiteral("preview")).toString();
        item.download = map.value(QStringLiteral("download")).toString();
        item.sha256 = map.value(QStringLiteral("sha256")).toString();
        item.size = map.value(QStringLiteral("size")).toLongLong();
        item.installed = map.value(QStringLiteral("installed")).toBool();
        item.localVersion = map.value(QStringLiteral("localVersion")).toString();
        item.updatable = map.value(QStringLiteral("updatable")).toBool();
        return item;
    }
};

// Resolve package and preview URLs relative to <server>/market/index.json.
// A server URL ending in .json names the index itself. The client fetches
// the full index without search or pagination. Downloads are capped at 64 MB
// and verified against sha256 when present. All callbacks run on this object's thread.
class ExtensionMarket : public QObject
{
    Q_OBJECT
public:
    // One answer: empty error when it worked.
    using Done = std::function<void(const QString &error, const QVariantList &items)>;
    using DownloadDone = std::function<void(const QString &error, const QByteArray &archive)>;

    explicit ExtensionMarket(QObject *parent = nullptr);
    ~ExtensionMarket() override;

    // Optional index or server URL from WAN_EXTENSIONS_MARKET_URL.
    static QString environmentOverride();

    // The server serves out of the store; empty means the default.
    void setServer(const QString &url) { m_server = url; }
    QString server() const { return m_server; }
    // The resolved index URL.
    QString indexUrl() const;

    // The whole list, newest knowledge of installed beside each entry.
    void list(const QList<ExtensionInstalled> &installedNow, Done done);

    // One package, whole, checked against the index's sha256. progress says
    // how much of it has come, and may be null.
    void download(const ExtensionMarketItem &item,
                  const std::function<void(qint64 done, qint64 total)> &progress,
                  DownloadDone done);

private:
    void parseIndex(const QByteArray &data, const QUrl &base,
                    const QList<ExtensionInstalled> &installedNow, Done done);
    void abortReply();

    QNetworkAccessManager *m_net = nullptr;
    QNetworkReply *m_reply = nullptr;
    QString m_server;
};
