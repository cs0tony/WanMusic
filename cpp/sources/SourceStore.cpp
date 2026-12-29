// SPDX-License-Identifier: Apache-2.0
#include "SourceStore.h"

#include "SourceFile.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QStandardPaths>

#include <utility>

Q_LOGGING_CATEGORY(lcSourcesStore, "wan.sources.store")

namespace {
constexpr qint64 kMaxSettings = 256 * 1024;
constexpr qint64 kMaxErased = 4 * 1024 * 1024;
constexpr qint64 kMaxGranted = 4 * 1024;
constexpr int kCommunityFreshMs = SourceGitHub::communityFreshMs;

QVariantMap entryMap(const SourceInstalled &entry)
{
    QVariantMap out{{"id", entry.id}, {"name", entry.name}, {"version", entry.version},
        {"repo", entry.repo}, {"installedAt", entry.installedAt}, {"enabled", entry.enabled}};
    if (!entry.exports.isEmpty()) out.insert(QStringLiteral("exports"), entry.exports);
    return out;
}

SourceInstalled entryOf(const QVariantMap &map)
{
    SourceInstalled entry;
    entry.id = map.value(QStringLiteral("id")).toString();
    entry.name = map.value(QStringLiteral("name")).toString();
    entry.version = map.value(QStringLiteral("version")).toString();
    entry.repo = map.value(QStringLiteral("repo")).toString();
    entry.installedAt = map.value(QStringLiteral("installedAt")).toString();
    entry.exports = map.value(QStringLiteral("exports")).toStringList();
    entry.enabled = map.value(QStringLiteral("enabled"), true).toBool();
    return entry;
}
} // namespace

QVariantMap SourceInstalled::toVariant() const
{
    return entryMap(*this);
}

SourceStore::SourceStore(QObject *parent)
    : QObject(parent)
    , m_github(new SourceGitHub(this))
{
    load();
    m_github->setConfig(communityConfig());
}

QString SourceStore::sourcesDir() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/sources");
}

QString SourceStore::pluginDir(const QString &id) const
{
    return sourcesDir() + QLatin1Char('/') + id;
}

QString SourceStore::dataDir(const QString &id) const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/source-data/") + id;
}

QString SourceStore::erasedDir(const QString &id) const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/source-erased/") + id;
}

QString SourceStore::registryPath() const
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/sources.json");
}

QString SourceStore::erasedSha(const QByteArray &entrySource)
{
    return SourceFile::sha256(entrySource);
}

QString SourceStore::erasedPath(const QString &id, const QString &sha) const
{
    return erasedDir(id) + QLatin1Char('/') + sha + QStringLiteral(".js");
}

QByteArray SourceStore::readErased(const QString &id, const QString &sha) const
{
    QByteArray bytes;
    // The name is the content's hash, so what's cached is what's asked for.
    if (!SourceFile::read(erasedPath(id, sha), kMaxErased, &bytes)) return {};
    return bytes;
}

bool SourceStore::writeErased(const QString &id, const QString &sha, const QByteArray &js)
{
    if (sha.isEmpty() || js.isEmpty()) return false;
    if (!SourceFile::makePrivateDir(erasedDir(id))) return false;
    return SourceFile::write(erasedPath(id, sha), js, true);
}

void SourceStore::load()
{
    QJsonDocument document;
    if (SourceFile::readJson(registryPath(), kMaxSettings, &document) && document.isObject()) {
        const auto object = document.object();
        m_plugins = object.value(QLatin1String("plugins")).toArray().toVariantList();
        m_community = object.value(QLatin1String("community")).toObject().toVariantMap();
    }
}

bool SourceStore::save() const
{
    // The registry lives beside things that may not be there yet.
    if (!SourceFile::makePrivateDir(QFileInfo(registryPath()).absolutePath())) return false;
    QJsonObject object;
    QVariantList plugins;
    plugins.reserve(m_plugins.size());
    for (const auto &entry : m_plugins) plugins.append(entry.toMap());
    QJsonArray pluginArray;
    for (const auto &plugin : plugins) pluginArray.append(QJsonObject::fromVariantMap(plugin.toMap()));
    object.insert(QStringLiteral("plugins"), pluginArray);
    object.insert(QStringLiteral("community"), QJsonObject::fromVariantMap(m_community));
    return SourceFile::writeJson(registryPath(), QJsonDocument(object), true);
}

QList<SourceInstalled> SourceStore::installed()
{
    // What's on disk is what there is; the registry only says where it came
    // from and what the listener chose about it.
    QHash<QString, SourceInstalled> entries;
    for (const auto &value : m_plugins) {
        const auto entry = entryOf(value.toMap());
        if (!entry.id.isEmpty()) entries.insert(entry.id, entry);
    }
    QList<SourceInstalled> found;
    QSet<QString> present;
    bool saveNeeded = !QFileInfo::exists(registryPath());
    const auto folders = QDir(sourcesDir())
        .entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name);
    for (const auto &folder : folders) {
        // A dot is what's on its way in, or anything else that's no source.
        if (!folder.isDir() || folder.isSymLink() || folder.fileName().startsWith(QLatin1Char('.')))
            continue;
        SourceManifest manifest;
        SourceError error;
        if (!SourceManifest::load(folder.absoluteFilePath(), &manifest, &error, {})) {
            // One that doesn't load is logged and left out; it keeps its entry,
            // for when it's fixed, to still know where it came from.
            qCWarning(lcSourcesStore) << "source" << folder.fileName() << "doesn't load:" << error.message;
            present.insert(folder.fileName());
            continue;
        }
        present.insert(manifest.id);
        SourceInstalled entry;
        if (entries.contains(manifest.id)) {
            entry = entries.take(manifest.id);
            if (entry.name.isEmpty()) entry.name = manifest.name;
        } else {
            // Dropped in by hand, or the registry went missing: from nowhere.
            entry.repo = QStringLiteral("local");
            entry.name = manifest.name;
            entry.version = manifest.version;
            entry.enabled = true;
            saveNeeded = true;
        }
        entry.id = manifest.id;
        found.append(entry);
    }
    // An entry whose folder is gone is forgotten.
    QList<QVariantMap> kept;
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (present.contains(it.key())) kept.append(entryMap(it.value()));
        else saveNeeded = true;
    }
    if (saveNeeded) {
        m_plugins.clear();
        for (const auto &entry : found) m_plugins.append(entryMap(entry));
        for (const auto &value : kept) m_plugins.append(value);
        save();
    }
    return found;
}

SourceInstalled SourceStore::installed(const QString &id)
{
    for (const auto &entry : installed())
        if (entry.id == id) return entry;
    return {};
}

// The registry's ids, read off what's in memory: unlike installed(), this
// never writes (it doesn't reconcile the folders), so a digest in the making
// can't trip the very change it is about to describe.
QStringList SourceStore::installedIds() const
{
    QStringList ids;
    for (const auto &value : m_plugins) {
        const auto id = entryOf(value.toMap()).id;
        if (!id.isEmpty()) ids.append(id);
    }
    return ids;
}

bool SourceStore::isEnabled(const QString &id) const
{
    for (const auto &value : m_plugins)
        if (value.toMap().value(QStringLiteral("id")).toString() == id)
            return value.toMap().value(QStringLiteral("enabled"), true).toBool();
    return true;   // on disk with nothing against it
}

void SourceStore::setEnabled(const QString &id, bool on)
{
    bool had = false;
    for (auto &value : m_plugins) {
        auto map = value.toMap();
        if (map.value(QStringLiteral("id")).toString() != id) continue;
        had = true;
        if (map.value(QStringLiteral("enabled"), true).toBool() == on) return;
        map.insert(QStringLiteral("enabled"), on);
        value = map;
    }
    if (!had) {
        // One dropped in with nothing about it yet, now switched.
        const auto manifest = [&] {
            SourceManifest out;
            SourceError error;
            SourceManifest::load(pluginDir(id), &out, &error, {});
            return out;
        }();
        SourceInstalled entry;
        entry.id = id;
        entry.name = manifest.name;
        entry.version = manifest.version;
        entry.repo = QStringLiteral("local");
        entry.enabled = on;
        m_plugins.append(entryMap(entry));
    }
    if (save()) touch();
}

QVariantMap SourceStore::settings(const QString &id) const
{
    QJsonDocument document;
    if (!SourceFile::readJson(dataDir(id) + QStringLiteral("/settings.json"), kMaxSettings, &document))
        return {};
    QVariantMap out;
    const auto object = document.object();
    for (auto it = object.begin(); it != object.end(); ++it)
        if (it.value().isString()) out.insert(it.key(), it.value().toString());
    return out;
}

QString SourceStore::setting(const QString &id, const QString &key) const
{
    return settings(id).value(key).toString();
}

bool SourceStore::setSetting(const QString &id, const QString &key, const QString &value)
{
    if (key.isEmpty()) return false;
    auto all = settings(id);
    all.insert(key, value);
    if (!SourceFile::makePrivateDir(dataDir(id))) return false;
    const bool ok = SourceFile::writeJson(dataDir(id) + QStringLiteral("/settings.json"),
        QJsonDocument(QJsonObject::fromVariantMap(all)), true);
    if (ok) touch();
    return ok;
}

bool SourceStore::granted(const QString &id) const
{
    QByteArray bytes;
    if (!SourceFile::read(dataDir(id) + QStringLiteral("/granted.json"), kMaxGranted, &bytes))
        return false;
    // granted.json is a bare true or false, as the host reads it.
    return bytes.trimmed() == QByteArrayLiteral("true");
}

bool SourceStore::setGranted(const QString &id, bool on)
{
    if (!SourceFile::makePrivateDir(dataDir(id)))
        return false;
    if (!SourceFile::write(dataDir(id) + QStringLiteral("/granted.json"), on ? "true" : "false", true))
        return false;
    touch();
    return true;
}

SourceGitHub::Config SourceStore::communityConfig() const
{
    SourceGitHub::Config config;
    config.apiBase = m_community.value(QStringLiteral("apiBase")).toString();
    config.downloadBase = m_community.value(QStringLiteral("downloadBase")).toString();
    config.token = m_community.value(QStringLiteral("token")).toString();
    return config;
}

void SourceStore::setCommunityConfig(const SourceGitHub::Config &config)
{
    m_community.insert(QStringLiteral("apiBase"), config.apiBase);
    m_community.insert(QStringLiteral("downloadBase"), config.downloadBase);
    m_community.insert(QStringLiteral("token"), config.token);
    m_github->setConfig(communityConfig());
    clearCommunityCache();
    if (save()) touch();
}

void SourceStore::community(const QString &query, int page, CommunityDone done)
{
    const auto key = qMakePair(query.trimmed(), qMax(page, 1));
    const auto cached = m_cache.value(key);
    if (cached.at > 0 && QDateTime::currentMSecsSinceEpoch() - cached.at < kCommunityFreshMs) {
        done(SourceError(), cached.page);
        return;
    }
    m_github->search(query, page, [this, key, done](const SourceError &error,
                                                        const SourceCommunityPage &answer) {
        m_communityError = error;
        if (!error) m_cache.insert(key, {answer, QDateTime::currentMSecsSinceEpoch()});
        touch();
        done(error, answer);
    });
}

void SourceStore::clearCommunityCache()
{
    m_cache.clear();
    m_communityError = {};
}

void SourceStore::registerInstalled(const SourceInstalled &entry)
{
    if (entry.id.isEmpty()) return;
    for (auto &value : m_plugins) {
        if (value.toMap().value(QStringLiteral("id")).toString() != entry.id) continue;
        value = entryMap(entry);
        if (save()) touch();
        return;
    }
    m_plugins.append(entryMap(entry));
    if (save()) touch();
}

void SourceStore::removeInstalled(const QString &id)
{
    for (int i = 0; i < m_plugins.size(); ++i) {
        if (m_plugins.at(i).toMap().value(QStringLiteral("id")).toString() != id) continue;
        m_plugins.removeAt(i);
        if (save()) touch();
        return;
    }
}
