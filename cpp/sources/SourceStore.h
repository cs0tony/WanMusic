// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QHash>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <functional>

#include "SourceError.h"
#include "SourceGitHub.h"
#include "SourceManifest.h"

// A source installed here, as the registry says and the folder shows. repo is
// owner/repo when it came from GitHub, or "local" when it came from this machine.
struct SourceInstalled
{
    QString id;
    QString name;         // what plugin.json says
    QString version;      // of its origin: the release tag or commit; for local, plugin.json's
    QString repo;         // owner/repo, or "local"
    QString installedAt;  // ISO 8601
    QStringList exports;  // what the runtime saw it export, when it ran
    bool enabled = true;

    QVariantMap toVariant() const;
};

// The music sources' store on disk. Everything lives under
// QStandardPaths::AppDataLocation:
//
//   sources/<id>/            the installed plugin folders
//   source-data/<id>/        settings.json (ours), storage.json (the host's
//                            alone: nothing here writes it), granted.json
//   source-erased/<id>/      the type-erased JavaScript of .ts entries, named
//                            by the SHA-256 of their source
//   sources.json             the registry, written whole with QSaveFile
//
// All methods are for the thread this object lives on. Changes of what's
// installed, of a setting, of the community config, say so through changed().
class SourceStore : public QObject
{
    Q_OBJECT
public:
    explicit SourceStore(QObject *parent = nullptr);

    // Where things lie. The dirs are made as they're needed, 0700.
    QString sourcesDir() const;               // installed plugins
    QString pluginDir(const QString &id) const;
    QString dataDir(const QString &id) const; // settings.json, storage.json, granted.json
    QString erasedDir(const QString &id) const;
    QString registryPath() const;             // sources.json

    // The SHA-256 that names a .ts entry's erased JavaScript, and where it lies.
    // The erased form is cached by the entry's bytes, so a new version erases again.
    static QString erasedSha(const QByteArray &entrySource);
    QString erasedPath(const QString &id, const QString &sha) const;
    // The erased JavaScript cached for that entry, or empty when there is none.
    QByteArray readErased(const QString &id, const QString &sha) const;
    // Caches erased JavaScript for the entry; for the installer.
    bool writeErased(const QString &id, const QString &sha, const QByteArray &js);

    // What's installed, from the folders on disk and the registry: a folder of
    // a plugin.json with them, one that doesn't is logged and left out (its
    // entry stays, for when it's fixed), and an entry without a folder is
    // forgotten. A folder dropped in by hand shows as local and enabled.
    QList<SourceInstalled> installed();
    // The entry of one id, or {} when it isn't installed.
    SourceInstalled installed(const QString &id);
    // The registry's ids as they stand in memory, without the folder walk and
    // the saving installed() may do; for digests of what's configured.
    QStringList installedIds() const;
    // Whether a source the listener hasn't switched off: one on disk with
    // nothing against it is on.
    bool isEnabled(const QString &id) const;
    // Stops, or starts, the source taking effect; the choice stays.
    void setEnabled(const QString &id, bool on);

    // What the listener filled in for the source: key to its string.
    QVariantMap settings(const QString &id) const;
    QString setting(const QString &id, const QString &key) const;
    // Keeps one setting; false when it couldn't be written.
    bool setSetting(const QString &id, const QString &key, const QString &value);
    // Whether the listener let the source start its programs.
    bool granted(const QString &id) const;
    bool setGranted(const QString &id, bool on);

    // What GitHub is asked through: the bases a mirror may stand in front of,
    // and the listener's token. Empty bases mean the defaults.
    SourceGitHub::Config communityConfig() const;
    void setCommunityConfig(const SourceGitHub::Config &config);
    // The client the config drives; one thing of the store's own.
    SourceGitHub *github() const { return m_github; }

    // The community's list, a page from 1, the most starred first. Fresh within
    // an hour per query and page, from the cache when it is. What it fails as,
    // GitHub's quota included, comes in the error.
    using CommunityDone = std::function<void(const SourceError &, const SourceCommunityPage &)>;
    void community(const QString &query, int page, CommunityDone done);
    // What the last community attempt that missed its cache failed as.
    SourceError communityError() const { return m_communityError; }
    // Forgets the cache, so the next ask goes to GitHub again.
    void clearCommunityCache();

    // The registry's changes, for the installer; each says changed().
    void registerInstalled(const SourceInstalled &entry);   // installs or updates an entry
    void removeInstalled(const QString &id);               // forgets one

signals:
    // Something of what's installed or configured changed.
    void changed();

private:
    void load();
    bool save() const;
    void touch() { emit changed(); }

    SourceGitHub *m_github;
    QVariantList m_plugins;              // the registry's entries, as they're written
    QVariantMap m_community;
    struct CacheEntry
    {
        SourceCommunityPage page;
        qint64 at = 0;
    };
    QHash<QPair<QString, int>, CacheEntry> m_cache;   // query and page → what it answered
    mutable SourceError m_communityError;
};
Q_DECLARE_METATYPE(SourceInstalled)
