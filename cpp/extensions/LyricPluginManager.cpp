// SPDX-License-Identifier: Apache-2.0
#include "BuiltinLyrics.h"
#include "LyricPluginManager.h"

#include "../sources/SourceFile.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <optional>
#include <QUrl>

LyricPluginManager::LyricPluginManager(ExtensionStore *store,
                                       ExtensionInstaller *installer, QObject *parent)
    : QObject(parent), m_store(store), m_installer(installer), m_market(new ExtensionMarket(this))
{
    m_market->setServer(store->server());
    connect(store, &ExtensionStore::changed, this, [this] {
        m_market->setServer(m_store->server());
        emit changed();
    });
}

QString LyricPluginManager::revision() const
{
    QByteArray bytes;
    if (!SourceFile::read(m_store->registryPath(), 1 << 20, &bytes))
        bytes = QByteArrayLiteral("{}");
    return QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().left(16));
}

QVariantMap LyricPluginManager::entryVariant(const ExtensionInstalled &entry) const
{
    const ExtensionInfo info = ExtensionInfo::load(m_store->pluginDir(entry.id));
    if (!info.valid)
        return {};
    QVariantMap out{{QStringLiteral("id"), entry.id},
                    {QStringLiteral("name"), info.name},
                    {QStringLiteral("author"), info.author},
                    {QStringLiteral("version"), info.version},
                    {QStringLiteral("description"), info.description},
                    {QStringLiteral("type"), QStringLiteral("lyrics")},
                    {QStringLiteral("entry"), info.entry},
                    {QStringLiteral("runtime"), QStringLiteral("qml")},
                    {QStringLiteral("installed"), true},
                    {QStringLiteral("repo"), entry.repo},
                    {QStringLiteral("path"), info.path}};
    // Updates keep the same entry path. Give the QML component cache a new URL.
    const QFileInfo file(info.path + '/' + info.entry);
    QUrl source = QUrl::fromLocalFile(file.filePath());
    source.setQuery("v=" + QString::number(file.lastModified().toMSecsSinceEpoch()));
    out.insert("source", source.toString(QUrl::FullyEncoded));
    const QFileInfo preview(info.path + '/' + info.preview);
    const bool local = preview.isFile() && !preview.isSymLink()
        && preview.canonicalFilePath().startsWith(QDir(info.path).canonicalPath() + '/');
    out.insert("preview", local ? QUrl::fromLocalFile(preview.filePath()).toString() : QString());
    return out;
}

QVariantMap LyricPluginManager::catalog() const
{
    QVariantList lyrics;
    const auto installed = m_store->installed();
    const QString selected = m_store->lyricsId();
    for (const auto &entry : BuiltinLyrics::entries()) {
        auto row = entry.toMap();
        row.insert(QStringLiteral("enabled"), row.value(QStringLiteral("id")).toString() == selected);
        row.insert(QStringLiteral("installed"), false);
        lyrics.append(row);
    }
    for (const auto &entry : installed) {
        auto row = entryVariant(entry);
        if (row.isEmpty())
            continue;
        row.insert(QStringLiteral("enabled"), entry.id == selected);
        row.insert(QStringLiteral("builtin"), false);
        lyrics.append(row);
    }
    return {{QStringLiteral("lyrics"), lyrics},
            {QStringLiteral("lyricsId"), selected},
            {QStringLiteral("revision"), revision()},
            {QStringLiteral("server"), m_store->server()},
            {QStringLiteral("defaultServer"), ExtensionStore::defaultServer()}};
}

bool LyricPluginManager::selectLyrics(const QString &id)
{
    return m_store->selectLyrics(id);   // changed → the catalog's lyricsId moves
}

void LyricPluginManager::install(const QString &input, Done done)
{
    QString local = input;
    const QUrl url(input);
    if (url.isLocalFile())
        local = url.toLocalFile();

    QString id;
    const QString error = QFileInfo(local).isDir()
        ? m_installer->installFolder(local, &id)
        : m_installer->installZip(local, &id);
    const QVariantMap out{{"ok", error.isEmpty()}, {"id", id}, {"error", error}};
    if (done)
        done(out);
}

void LyricPluginManager::uninstall(const QString &id, Done done)
{
    if (!m_store->isInstalled(id)) {
        if (done)
            done({{"ok", false}, {"error", QStringLiteral("歌词界面不存在")}});
        return;
    }
    const QString error = m_installer->uninstall(id);
    QVariantMap out{{"ok", error.isEmpty()}};
    if (!error.isEmpty())
        out.insert(QStringLiteral("error"), error);
    if (done)
        done(out);
}

void LyricPluginManager::marketList(Done done)
{
    m_market->list(m_store->installed(), [this, done](const QString &error, const QVariantList &items) {
        QVariantMap out{{"ok", error.isEmpty()},
                        {QStringLiteral("server"), m_store->server()},
                        {QStringLiteral("defaultServer"), ExtensionStore::defaultServer()}};
        if (error.isEmpty()) {
            out.insert(QStringLiteral("items"), items);
        } else {
            out.insert(QStringLiteral("error"), error);
        }
        if (done)
            done(out);
    });
}

void LyricPluginManager::marketInstall(const QString &id, Done done)
{
    // The list comes first: the install goes by what the index says, hash and
    // all, not by an address the UI might have kept from an older pull.
    m_market->list(m_store->installed(), [this, id, done](const QString &error,
                                                          const QVariantList &items) {
        if (!error.isEmpty()) {
            if (done)
                done({{"ok", false}, {"id", id}, {"error", error}});
            return;
        }
        std::optional<ExtensionMarketItem> target;
        for (const auto &value : items) {
            const auto item = ExtensionMarketItem::fromVariant(value.toMap());
            if (item.id == id) {
                target = item;
                break;
            }
        }
        if (!target) {
            if (done)
                done({{"ok", false}, {"id", id},
                      {"error", QStringLiteral("扩展不在列表里，请刷新后重试")}});
            return;
        }
        if (target->installed && !target->updatable) {
            if (done)
                done({{"ok", true}, {"id", id}, {"installed", true}});
            return;
        }
        m_market->download(*target,
                           [this, id](qint64 received, qint64 total) {
                               emit progress(QVariantMap{{"id", id},
                                                         {QStringLiteral("stage"), QStringLiteral("download")},
                                                         {"done", received}, {"total", total}});
                           },
                           [this, id, done](const QString &why, const QByteArray &archive) {
                               if (!why.isEmpty()) {
                                   if (done)
                                       done({{"ok", false}, {"id", id}, {"error", why}});
                                   return;
                               }
                               const QString installError =
                                   m_installer->installArchive(archive, id, QStringLiteral("market"));
                               QVariantMap out{{"ok", installError.isEmpty()}, {"id", id}};
                               if (!installError.isEmpty())
                                   out.insert(QStringLiteral("error"), installError);
                               if (done)
                                   done(out);
                           });
    });
}

QString LyricPluginManager::server() const
{
    return m_store->server();
}

void LyricPluginManager::setServer(const QString &url)
{
    m_store->setServer(url);
}
