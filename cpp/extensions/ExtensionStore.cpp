// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.
#include "BuiltinLyrics.h"
#include "ExtensionStore.h"

#include "../sources/SourceFile.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>

namespace {
constexpr qint64 kMaxRegistryBytes = 1024 * 1024;
} // namespace

QVariantMap ExtensionInstalled::toVariant() const
{
    return {{"id", id}, {"name", name}, {"version", version}, {"type", "lyrics"},
            {"repo", repo}, {"installedAt", installedAt}};
}

ExtensionStore::ExtensionStore(QObject *parent)
    : QObject(parent)
{
    load();
}

QString ExtensionStore::extensionsDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/extensions");
}

QString ExtensionStore::pluginDir(const QString &id)
{
    return extensionsDir() + QLatin1Char('/') + id;
}

QString ExtensionStore::registryPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
        + QStringLiteral("/extensions.json");
}

QString ExtensionStore::sanitizeId(const QString &raw)
{
    QString id = raw.trimmed();
    id.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")));
    while (id.startsWith(QLatin1Char('.')))
        id.remove(0, 1);
    if (id.size() > 64)
        id.truncate(64);
    return id;
}

void ExtensionStore::load()
{
    m_entries.clear();
    m_lyricsId.clear();
    m_server.clear();
    QJsonDocument document;
    if (!SourceFile::readJson(registryPath(), kMaxRegistryBytes, &document) || !document.isObject())
        return;
    const auto object = document.object();
    const auto entries = object.value(QLatin1String("extensions")).toArray();
    for (const auto &value : entries) {
        const auto map = value.toObject().toVariantMap();
        ExtensionInstalled entry;
        entry.id = map.value(QStringLiteral("id")).toString();
        if (entry.id.isEmpty() || map.value("type").toString() != "lyrics")
            continue;
        entry.name = map.value(QStringLiteral("name")).toString();
        entry.version = map.value(QStringLiteral("version")).toString();
        entry.repo = map.value(QStringLiteral("repo")).toString();
        entry.installedAt = map.value(QStringLiteral("installedAt")).toString();
        m_entries << entry;
    }
    m_lyricsId = object.value(QLatin1String("lyricsId")).toString();
    m_server = object.value(QLatin1String("server")).toString();
}

bool ExtensionStore::save() const
{
    if (!SourceFile::makePrivateDir(QFileInfo(registryPath()).absolutePath()))
        return false;
    QJsonObject object;
    QJsonArray entries;
    for (const auto &entry : m_entries)
        entries.append(QJsonObject::fromVariantMap(entry.toVariant()));
    object.insert(QStringLiteral("extensions"), entries);
    if (!m_lyricsId.isEmpty())
        object.insert(QStringLiteral("lyricsId"), m_lyricsId);
    if (!m_server.isEmpty())
        object.insert(QStringLiteral("server"), m_server);
    return SourceFile::writeJson(registryPath(), QJsonDocument(object), true);
}

QList<ExtensionInstalled> ExtensionStore::installed() const
{
    // The disk is the truth; the registry holds the notes. A folder that
    // arrived by hand shows up, one taken away is gone.
    QList<ExtensionInstalled> out;
    QHash<QString, ExtensionInstalled> notes;
    for (const auto &entry : m_entries)
        notes.insert(entry.id, entry);

    const QFileInfoList dirs = QDir(extensionsDir())
                                   .entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo &dir : dirs) {
        const QString folder = dir.fileName();
        if (folder.startsWith("builtin.") || folder.startsWith(QLatin1Char('.')) || folder == QLatin1String("lyrics"))
            continue;   // Skip reserved IDs, hidden folders and the lyrics category folder.
        const ExtensionInfo info = ExtensionInfo::load(dir.absoluteFilePath());
        if (!info.valid)
            continue;
        ExtensionInstalled entry;
        if (auto it = notes.constFind(folder); it != notes.constEnd())
            entry = it.value();
        entry.id = folder;
        if (entry.name.isEmpty())
            entry.name = info.name;
        if (entry.version.isEmpty())
            entry.version = info.version;
        if (entry.repo.isEmpty())
            entry.repo = QStringLiteral("drop");
        out << entry;
    }
    return out;
}

bool ExtensionStore::isInstalled(const QString &id) const
{
    if (id.isEmpty())
        return false;
    return ExtensionInfo::load(pluginDir(id)).valid;
}

void ExtensionStore::registerInstalled(const ExtensionInstalled &entry)
{
    if (entry.id.isEmpty())
        return;
    for (auto &value : m_entries) {
        if (value.id != entry.id)
            continue;
        value = entry;
        if (save())
            emit changed();
        return;
    }
    m_entries << entry;
    if (save())
        emit changed();
}

void ExtensionStore::removeInstalled(const QString &id)
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).id != id)
            continue;
        m_entries.removeAt(i);
        if (m_lyricsId == id)
            m_lyricsId = defaultLyricsId();
        if (save())
            emit changed();
        return;
    }
    if (m_lyricsId == id) // A selected drop-in has no registry entry.
        selectLyrics(defaultLyricsId());
}

QString ExtensionStore::lyricsId() const
{
    if (BuiltinLyrics::contains(m_lyricsId) || isInstalled(m_lyricsId))
        return m_lyricsId;
    return defaultLyricsId();
}

bool ExtensionStore::selectLyrics(const QString &id)
{
    if (!BuiltinLyrics::contains(id) && !isInstalled(id))
        return false;
    if (id == m_lyricsId)
        return true;
    const QString previous = m_lyricsId;
    m_lyricsId = id;
    if (!save()) {
        m_lyricsId = previous;
        return false;
    }
    emit changed();
    return true;
}

QString ExtensionStore::server() const
{
    return m_server.isEmpty() ? defaultServer() : m_server;
}

void ExtensionStore::setServer(const QString &url)
{
    const QString trimmed = url.trimmed();
    if (trimmed == m_server)
        return;
    // The default isn't noted at all: an empty note means the default.
    m_server = (trimmed.isEmpty() || trimmed == defaultServer()) ? QString() : trimmed;
    if (save())
        emit changed();
}
