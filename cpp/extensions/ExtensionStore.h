// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "ExtensionInfo.h"

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantMap>

// An extension installed here: what the registry notes and the folder shows.
// repo is "market" when a market server delivered it, "local" for anything
// that came from this machine, and "drop" for a folder that appeared without a
// registry note.
struct ExtensionInstalled
{
    QString id;
    QString name;
    QString version;
    QString repo;         // market, local, or drop
    QString installedAt;  // ISO 8601, empty for a drop-in

    QVariantMap toVariant() const;
};

// The extensions' store on disk. Everything lives under
// QStandardPaths::AppDataLocation, beside but apart from the music sources:
//
//   extensions/<id>/           one folder per extension, info.json at its top
//   extensions.json            the registry, active lyrics interface and market URL
//
// Scan folders on demand so drop-ins and removals are reflected in the catalog.
class ExtensionStore : public QObject
{
    Q_OBJECT
public:
    explicit ExtensionStore(QObject *parent = nullptr);

    static QString extensionsDir();
    static QString pluginDir(const QString &id);
    static QString registryPath();

    // What one id's folder shows, without the registry's part.
    static ExtensionInfo readInfo(const QString &id) { return ExtensionInfo::load(pluginDir(id)); }

    // What's installed now: the disk scanned, with the registry's notes on it.
    QList<ExtensionInstalled> installed() const;
    bool isInstalled(const QString &id) const;
    // Registers what the installer put in place, and says so.
    void registerInstalled(const ExtensionInstalled &entry);
    // Takes the registry note back; the folders are the installer's to remove.
    void removeInstalled(const QString &id);

    // The lyrics plugin in use: an installed id, or the app's own renderer.
    static QString defaultLyricsId() { return QStringLiteral("builtin.default"); }
    QString lyricsId() const;
    // False when the id names neither the built-in renderer nor an installed
    // lyrics extension.
    bool selectLyrics(const QString &id);

    // Accept a server base URL or a complete index URL. Empty selects the default server.
    QString server() const;
    void setServer(const QString &url);
    static QString defaultServer() { return QStringLiteral("http://8.133.18.144/"); }

    // A name a folder of extensions may carry.
    static QString sanitizeId(const QString &raw);

    // Re-reads the disk and the registry; for a scan the listener asks for.
    void rescan() { emit changed(); }

signals:
    void changed();

private:
    void load();
    bool save() const;

    QList<ExtensionInstalled> m_entries;   // the registry's notes, as written
    QString m_lyricsId;
    QString m_server;   // empty: the default
};
