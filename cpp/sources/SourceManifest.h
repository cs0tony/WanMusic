// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QHash>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include "SourceError.h"

// What a plugin asks for beyond its sandbox, as the permissions of its plugin.json say.
struct SourcePermissions
{
    QStringList network;   // the hosts fetch reaches: api.example.com, *.example.com, or * for any
    QStringList process;   // the programs host.spawn may start: bin/helper-*, ffmpeg, or * for any
    bool anyProcess() const { return process.contains(QStringLiteral("*")); }
    bool operator==(const SourcePermissions &other) const = default;
    QVariantMap toVariant() const;
};

// Headers the app sends with what it fetches itself of the plugin's hosts: its
// pictures and its songs' audio.
struct SourceRequestHeaders
{
    QStringList hosts;                        // hosts, *.domain, or {setting:key}
    QStringList kinds;                        // image, audio; both when empty
    QList<QPair<QString, QString>> headers;   // values may hold {setting:key} and {storage:key}
    QVariantMap toVariant() const;
};

struct SourceSettingOption
{
    QString value, label;
    QVariantMap toVariant() const;
};

// A setting the plugin asks the listener for; its value is kept as a string.
struct SourceSetting
{
    QString key, label, help, link, type;     // type: text (the default), password, boolean or select
    QList<SourceSettingOption> options;
    QVariantMap toVariant() const;
};

// An entry of the source's sidebar: a browse page of its own by page, or one of
// the app's by builtin.
struct SourceNavItem
{
    QString title, page, builtin, icon;
    QVariantMap toVariant() const;
};

// Validate plugin.json and its resources without compiling or executing the entry.
class SourceManifest
{
public:
    // Supported mygo-music plugin API version for minAppVersion checks.
    static QString compatibilityVersion();
    // The languages the app speaks besides English, whose locales/<language>.json are read.
    static QStringList defaultLanguages();
    // Resolve zh-CN or en from the system language preferences. Bundle defaults
    // can affect QLocale::name() independently of the language list.
    static QString listenerLanguage();
    // The id of the app's own source, which a plugin may not take.
    static QString reservedId();

    static bool isValidId(const QString &id);
    // As Go's filepath.IsLocal, on every system: within the folder by lexical reading.
    static bool isLocalPath(const QString &path);

    // plugin.json's bytes alone: its fields, and what Load checks of them. On
    // NeedsNewerApp *out holds what parsed, for the message that names the plugin.
    static bool parse(const QByteArray &json, SourceManifest *out, SourceError *error = nullptr);
    // plugin.json in dir, its entry file and its locales: the languages' when given,
    // else the app's. A broken locale of those fails it, as the author's mistake.
    static bool load(const QString &dir, SourceManifest *out, SourceError *error = nullptr,
                     const QStringList &languages = {});

    // A tag such as v1.2.3 or 1.2 reads as numbers; one with a label, such as 1.2.3-beta, doesn't.
    static bool versionNumbers(const QString &tag, QList<qint64> *numbers);
    // Whether latest is one to update to from installed: numbers compare as numbers,
    // and anything else has no order, so a commit that differs is new.
    static bool isNewer(const QString &latest, const QString &installed);
    // Whether wants has something had doesn't, which * has all of.
    static bool permissionsGrown(const SourcePermissions &had, const SourcePermissions &wants);
    // Whether the network permission reaches host, a name with no wildcard in it.
    static bool reaches(const SourcePermissions &permissions, const QString &host);
    // Whether it reaches every host pattern does, a host or *.domain.
    static bool coversPattern(const SourcePermissions &permissions, const QString &pattern);

    // Use a text control if the setting type is unknown or incompatible with the stored value.
    static QString controlType(const SourceSetting &setting, const QString &value);

    QString id, name, version;
    QString main = QStringLiteral("index.js");
    QString icon;
    QString minAppVersion;
    QString playback = QStringLiteral("stream");   // stream, or remote
    SourcePermissions permissions;
    QList<SourceRequestHeaders> requestHeaders;
    QList<SourceSetting> settings;
    QList<SourceNavItem> navigation;
    QHash<QString, QHash<QString, QString>> locales;   // language → the English text → its translation

    bool isRemote() const { return playback == QLatin1String("remote"); }
    bool isTypeScript() const { return main.endsWith(QLatin1String(".ts")); }
    QString entryPath(const QString &dir) const { return dir + '/' + main; }
    // The icon's path, or "" when it names none in the folder: a plugin reads no file but its own.
    QString iconPath(const QString &dir) const;
    // text in language, as the plugin translated it, or as it is. This is host.t.
    QString text(const QString &language, const QString &english) const;
    // How the source introduces itself, translated: its name, settings and sidebar.
    QVariantMap info(const QString &language) const;
    // Everything plugin.json says, untranslated.
    QVariantMap toVariant() const;
};
