// SPDX-License-Identifier: Apache-2.0
#include "SourceManifest.h"

#include "SourceFile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>

#include <utility>

namespace {
constexpr qint64 kMaxManifest = 1024 * 1024;
constexpr qint64 kMaxLocale = 4 * 1024 * 1024;

const QRegularExpression &forbiddenInHost()
{
    static const QRegularExpression pattern(QStringLiteral("[{}/:]"));
    return pattern;
}

// \A and \z, not ^ and $: $ also matches before a line break at the end, which
// Go's don't.
const QRegularExpression &idPattern()
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.-]*\\z"));
    return pattern;
}

const QRegularExpression &languagePattern()
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9-]+\\z"));
    return pattern;
}

bool fail(SourceError *error, SourceError::Kind kind, const QString &message, const QString &detail = {})
{
    if (!error) return false;
    *error = SourceError(kind, message);
    error->detail = detail;
    return false;
}

// A field that's missing or null leaves its default, as Go leaves the zero value.
bool absent(const QJsonValue &value) { return value.isUndefined() || value.isNull(); }

bool fieldString(const QJsonObject &object, const char *name, QString *out, QString *why)
{
    const auto value = object.value(QLatin1String(name));
    if (absent(value)) return true;
    if (!value.isString()) {
        *why = QStringLiteral("%1 应为字符串").arg(name);
        return false;
    }
    *out = value.toString();
    return true;
}

bool strings(const QJsonValue &value, const char *name, QStringList *out, QString *why)
{
    if (absent(value)) return true;
    if (!value.isArray()) {
        *why = QStringLiteral("%1 应为字符串列表").arg(name);
        return false;
    }
    for (const auto &item : value.toArray()) {
        if (!item.isString() && !item.isNull()) {
            *why = QStringLiteral("%1 应为字符串列表").arg(name);
            return false;
        }
        out->append(item.toString());
    }
    return true;
}

bool fieldStrings(const QJsonObject &object, const char *name, QStringList *out, QString *why)
{
    return strings(object.value(QLatin1String(name)), name, out, why);
}

bool objects(const QJsonValue &value, const char *name, QJsonArray *out, QString *why)
{
    if (absent(value)) return true;
    if (!value.isArray()) {
        *why = QStringLiteral("%1 应为数组").arg(name);
        return false;
    }
    *out = value.toArray();
    for (int i = 0; i < out->size(); ++i) {
        if (!out->at(i).isObject() && !out->at(i).isNull()) {
            *why = QStringLiteral("%1 的第 %2 项应为对象").arg(name).arg(i);
            return false;
        }
    }
    return true;
}

bool headerValues(const QJsonValue &value, const char *name, QList<QPair<QString, QString>> *out, QString *why)
{
    if (absent(value)) return true;
    if (!value.isObject()) {
        *why = QStringLiteral("%1 应为对象").arg(name);
        return false;
    }
    const auto object = value.toObject();
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (!it.value().isString() && !it.value().isNull()) {
            *why = QStringLiteral("%1 的值应为字符串").arg(name);
            return false;
        }
        out->append({it.key(), it.value().toString()});
    }
    return true;
}

// checkRequestHeaders: hosts the network permission reaches, and headers that
// can be set. {setting:key} is one at load time; what it names is checked as
// requests go out.
bool checkRequestHeaders(const SourceManifest &manifest, QString *why)
{
    for (int i = 0; i < manifest.requestHeaders.size(); ++i) {
        const auto &rule = manifest.requestHeaders.at(i);
        const auto at = QStringLiteral("requestHeaders[%1]").arg(i);
        if (rule.hosts.isEmpty() || rule.headers.isEmpty()) {
            *why = at + QStringLiteral(" 需要 hosts 和 headers");
            return false;
        }
        for (const auto &kind : rule.kinds) {
            if (kind != QLatin1String("image") && kind != QLatin1String("audio")) {
                *why = at + QStringLiteral(" 的 kind 不是 image 或 audio：") + kind;
                return false;
            }
        }
        for (const auto &host : rule.hosts) {
            if (host.startsWith(QLatin1String("{setting:"))) {
                auto key = host.mid(9);
                if (!key.endsWith(QLatin1Char('}'))) {
                    *why = at + QStringLiteral(" 的 host 既不是主机名也不是 {setting:key}：") + host;
                    return false;
                }
                key.chop(1);
                if (key.isEmpty() || key.contains(QLatin1Char('{')) || key.contains(QLatin1Char('}'))) {
                    *why = at + QStringLiteral(" 的 host 既不是主机名也不是 {setting:key}：") + host;
                    return false;
                }
                continue;
            }
            // * isn't one: headers go to hosts named.
            if (host == QLatin1String("*") || host.contains(forbiddenInHost())) {
                *why = at + QStringLiteral(" 的 host 不是主机名或 *.domain：") + host;
                return false;
            }
            if (!SourceManifest::coversPattern(manifest.permissions, host)) {
                *why = at + QStringLiteral(" 的 host 不在网络权限内：") + host;
                return false;
            }
        }
        for (const auto &header : rule.headers) {
            if (header.first.compare(QLatin1String("host"), Qt::CaseInsensitive) == 0
                || header.first.compare(QLatin1String("content-length"), Qt::CaseInsensitive) == 0) {
                *why = at + QStringLiteral(" 不能设置请求头 ") + header.first;
                return false;
            }
        }
    }
    return true;
}

// locales/<language>.json: the English text to what it is in that language.
bool readLocale(const QString &path, QHash<QString, QHash<QString, QString>> *locales, SourceError *error)
{
    const auto name = QStringLiteral("locales/") + QFileInfo(path).fileName();
    QByteArray bytes;
    if (!SourceFile::read(path, kMaxLocale, &bytes))
        return fail(error, SourceError::Kind::BadManifest, QStringLiteral("无法读取翻译文件 %1").arg(name), path);
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(error, SourceError::Kind::BadManifest,
                    QStringLiteral("翻译文件 %1 不是有效的 JSON 对象").arg(name), path);
    }
    QHash<QString, QString> texts;
    const auto object = document.object();
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (!it.value().isString() && !it.value().isNull()) {
            return fail(error, SourceError::Kind::BadManifest,
                        QStringLiteral("翻译文件 %1 应为文本到文本的对照").arg(name), path);
        }
        texts.insert(it.key(), it.value().toString());
    }
    locales->insert(QFileInfo(path).completeBaseName(), texts);
    return true;
}

bool validOptions(const QList<SourceSettingOption> &options)
{
    // Ambiguous or incomplete selects fall back to text, never coercing a value.
    if (options.isEmpty()) return false;
    QSet<QString> values, labels;
    for (const auto &option : options) {
        if (option.label.isEmpty() || values.contains(option.value) || labels.contains(option.label)) return false;
        values.insert(option.value);
        labels.insert(option.label);
    }
    return true;
}
} // namespace

QVariantMap SourcePermissions::toVariant() const
{
    return {{"network", network}, {"process", process}, {"anyProcess", anyProcess()}};
}

QVariantMap SourceRequestHeaders::toVariant() const
{
    QVariantMap headersMap;
    for (const auto &header : headers) headersMap.insert(header.first, header.second);
    return {{"hosts", hosts}, {"kinds", kinds}, {"headers", headersMap}};
}

QVariantMap SourceSettingOption::toVariant() const
{
    return {{"value", value}, {"label", label}};
}

QVariantMap SourceSetting::toVariant() const
{
    QVariantList list;
    for (const auto &option : options) list.append(option.toVariant());
    QVariantMap out{{"key", key}, {"label", label}, {"help", help}, {"link", link}, {"type", type}};
    if (!list.isEmpty()) out.insert(QStringLiteral("options"), list);
    return out;
}

QVariantMap SourceNavItem::toVariant() const
{
    return {{"title", title}, {"page", page}, {"builtin", builtin}, {"icon", icon}};
}

QString SourceManifest::compatibilityVersion() { return QStringLiteral("0.1.27"); }

QStringList SourceManifest::defaultLanguages() { return {QStringLiteral("en"), QStringLiteral("zh-CN")}; }

QString SourceManifest::listenerLanguage()
{
    // Use the first supported language and map all Chinese variants to zh-CN.
    // QLocale().name() can be misleading here:
    // in a .app bundle it reports the bundle's development region ("en_CN"
    // on a Chinese Mac), while uiLanguages() keeps naming the system's.
    const auto preferred = QLocale().uiLanguages();
    for (const auto &tag : preferred) {
        auto base = tag.toLower();
        base.replace(QLatin1Char('_'), QLatin1Char('-'));
        base = base.section(QLatin1Char('-'), 0, 0);
        if (base == QLatin1String("zh")) return QStringLiteral("zh-CN");
        if (base == QLatin1String("en")) return QStringLiteral("en");
    }
    return QStringLiteral("en");
}

QString SourceManifest::reservedId() { return QStringLiteral("local"); }

bool SourceManifest::isValidId(const QString &id) { return idPattern().match(id).hasMatch(); }

bool SourceManifest::isLocalPath(const QString &path)
{
    // Within the folder by lexical reading, and nothing that names another place
    // on some system: a drive, a stream, or a reserved device.
    if (path.isEmpty() || path.startsWith(QLatin1Char('/')) || path.startsWith(QLatin1Char('\\'))
        || path.contains(QLatin1Char(':')) || path.contains(QChar::Null)) {
        return false;
    }
    static const QRegularExpression separators(QStringLiteral("[/\\\\]"));
    QStringList parts;
    for (const auto &part : path.split(separators, Qt::SkipEmptyParts)) {
        if (part == QLatin1String(".")) continue;
        if (part == QLatin1String("..")) {
            // One with nothing before it leads out.
            if (parts.isEmpty()) return false;
            parts.removeLast();
            continue;
        }
        parts.append(part);
    }
#ifdef Q_OS_WIN
    static const QSet<QString> reserved = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5",
        "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
    for (const auto &part : std::as_const(parts))
        if (reserved.contains(part.section(QLatin1Char('.'), 0, 0).toUpper())) return false;
#endif
    return true;
}

// Splits a version like v1.2.3 into its integer segments. A segment takes one
// optional leading sign (a minus never passes) and digits only; anything else
// fails the whole tag. On failure the segments parsed before the bad one stay
// in the list.
bool SourceManifest::versionNumbers(const QString &tag, QList<qint64> *numbers)
{
    numbers->clear();
    QString text = tag;
    // One lowercase v comes off; V starts a segment that can't be a number.
    if (text.startsWith(QLatin1Char('v')))
        text.remove(0, 1);
    if (text.isEmpty())
        return false;
    const auto segments = text.split(QLatin1Char('.'), Qt::KeepEmptyParts);
    for (const QString &segment : segments) {
        QString digits = segment;
        bool negative = false;
        if (!digits.isEmpty() && (digits.front() == u'+' || digits.front() == u'-')) {
            negative = digits.front() == u'-';
            digits.remove(0, 1);
        }
        // A sign alone, a negative segment, or any non-digit refuses the tag.
        // Every character has to pass isDigit first: toLongLong would take a
        // second sign (and whitespace) that a version segment may not carry.
        if (negative || digits.isEmpty()) return false;
        for (const QChar &c : digits)
            if (!c.isDigit()) return false;
        bool ok = false;
        const qint64 value = digits.toLongLong(&ok);
        if (!ok) return false;   // a digit toLongLong can't place, or overflow past qint64
        numbers->append(value);
    }
    return true;
}

namespace {
struct UpdateVersion
{
    QList<qint64> numbers;
    QStringList prerelease;
    bool hasPrerelease = false;
};

bool validIdentifiers(const QString &text)
{
    static const QRegularExpression pattern(
        QStringLiteral("\\A[A-Za-z0-9-]+(?:\\.[A-Za-z0-9-]+)*\\z"));
    return pattern.match(text).hasMatch();
}

bool parseUpdateVersion(const QString &tag, UpdateVersion *out)
{
    // Keep the older numeric grammar, including a leading plus on a segment.
    if (SourceManifest::versionNumbers(tag, &out->numbers)) return true;
    QString core = tag;
    const qsizetype buildAt = core.indexOf(u'+');
    if (buildAt >= 0) {
        if (!validIdentifiers(core.mid(buildAt + 1))) return false;
        core.truncate(buildAt);
    }
    const qsizetype prereleaseAt = core.indexOf(u'-');
    if (prereleaseAt >= 0) {
        const QString labels = core.mid(prereleaseAt + 1);
        if (!validIdentifiers(labels)) return false;
        out->prerelease = labels.split(u'.');
        out->hasPrerelease = true;
        core.truncate(prereleaseAt);
    }
    return SourceManifest::versionNumbers(core, &out->numbers);
}

bool numericIdentifier(const QString &label)
{
    for (QChar c : label)
        if (c < u'0' || c > u'9') return false;
    return true;
}

int compareNumericIdentifiers(const QString &a, const QString &b)
{
    qsizetype ai = 0, bi = 0;
    while (ai < a.size() - 1 && a.at(ai) == u'0') ++ai;
    while (bi < b.size() - 1 && b.at(bi) == u'0') ++bi;
    const QStringView x(a.constData() + ai, a.size() - ai);
    const QStringView y(b.constData() + bi, b.size() - bi);
    if (x.size() != y.size()) return x.size() > y.size() ? 1 : -1;
    return x.compare(y, Qt::CaseSensitive);
}

int comparePrerelease(const UpdateVersion &a, const UpdateVersion &b)
{
    if (a.hasPrerelease != b.hasPrerelease) return a.hasPrerelease ? -1 : 1;
    if (!a.hasPrerelease) return 0;
    const qsizetype common = qMin(a.prerelease.size(), b.prerelease.size());
    for (qsizetype i = 0; i < common; ++i) {
        const QString &x = a.prerelease.at(i);
        const QString &y = b.prerelease.at(i);
        const bool xn = numericIdentifier(x), yn = numericIdentifier(y);
        int compared = 0;
        if (xn && yn) compared = compareNumericIdentifiers(x, y);
        else if (xn != yn) compared = xn ? -1 : 1;
        else compared = QString::compare(x, y, Qt::CaseSensitive);
        if (compared != 0) return compared;
    }
    if (a.prerelease.size() == b.prerelease.size()) return 0;
    return a.prerelease.size() > b.prerelease.size() ? 1 : -1;
}
} // namespace

// Compare numeric tags and prerelease labels. Different unparseable text,
// including commit hashes, still signals an update as it did before.
bool SourceManifest::isNewer(const QString &latest, const QString &installed)
{
    if (latest == installed) return false;
    UpdateVersion a, b;
    if (!parseUpdateVersion(latest, &a) || !parseUpdateVersion(installed, &b)) return true;
    const auto length = qMax(a.numbers.size(), b.numbers.size());
    for (qsizetype i = 0; i < length; ++i) {
        const qint64 x = i < a.numbers.size() ? a.numbers[i] : 0;
        const qint64 y = i < b.numbers.size() ? b.numbers[i] : 0;
        if (x != y) return x > y;
    }
    return comparePrerelease(a, b) > 0;
}

bool SourceManifest::permissionsGrown(const SourcePermissions &had, const SourcePermissions &wants)
{
    const auto more = [](const QStringList &from, const QStringList &to) {
        if (from.contains(QStringLiteral("*"))) return false;
        for (const auto &entry : to)
            if (!from.contains(entry)) return true;
        return false;
    };
    return more(had.network, wants.network) || more(had.process, wants.process);
}

bool SourceManifest::reaches(const SourcePermissions &permissions, const QString &hostName)
{
    const auto host = hostName.toLower();
    for (const auto &entry : permissions.network) {
        const auto allowed = entry.toLower();
        // *.example.com reaches a.example.com, and isn't one for example.com itself.
        if (allowed == QLatin1String("*") || allowed == host
            || (allowed.startsWith(QLatin1String("*.")) && host.endsWith(allowed.mid(1)))) {
            return true;
        }
    }
    return false;
}

bool SourceManifest::coversPattern(const SourcePermissions &permissions, const QString &pattern)
{
    const auto wanted = pattern.toLower();
    for (const auto &entry : permissions.network) {
        const auto host = entry.toLower();
        // *.example.com covers a.example.com and *.a.example.com.
        if (host == QLatin1String("*") || host == wanted
            || (host.startsWith(QLatin1String("*."))
                && (wanted.startsWith(QLatin1Char('*')) ? wanted.mid(1) : wanted).endsWith(host.mid(1)))) {
            return true;
        }
    }
    return false;
}

QString SourceManifest::controlType(const SourceSetting &setting, const QString &value)
{
    if (setting.type == QLatin1String("password")) return QStringLiteral("password");
    if (setting.type == QLatin1String("boolean")) {
        return value.isEmpty() || value == QLatin1String("true") || value == QLatin1String("false")
            ? QStringLiteral("boolean") : QStringLiteral("text");
    }
    if (setting.type == QLatin1String("select") && validOptions(setting.options)) return QStringLiteral("select");
    return QStringLiteral("text");
}

bool SourceManifest::parse(const QByteArray &json, SourceManifest *out, SourceError *error)
{
    if (!out) return false;
    SourceManifest &m = *out;
    m = SourceManifest();
    QString why;
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(error, SourceError::Kind::BadManifest, QStringLiteral("plugin.json 不是有效的 JSON 对象"));
    const auto object = document.object();
    if (!fieldString(object, "id", &m.id, &why) || !fieldString(object, "name", &m.name, &why)
        || !fieldString(object, "version", &m.version, &why) || !fieldString(object, "playback", &m.playback, &why)
        || !fieldString(object, "main", &m.main, &why) || !fieldString(object, "icon", &m.icon, &why)
        || !fieldString(object, "minAppVersion", &m.minAppVersion, &why)) {
        return fail(error, SourceError::Kind::BadManifest, why);
    }
    if (!absent(object.value(QLatin1String("permissions")))) {
        if (!object.value(QLatin1String("permissions")).isObject())
            return fail(error, SourceError::Kind::BadManifest, QStringLiteral("permissions 应为对象"));
        const auto permissions = object.value(QLatin1String("permissions")).toObject();
        if (!fieldStrings(permissions, "network", &m.permissions.network, &why))
            return fail(error, SourceError::Kind::BadManifest, why);
        const auto process = permissions.value(QLatin1String("process"));
        if (process.isBool()) {
            // true is any, from before programs were named; false and null are none.
            if (process.toBool()) m.permissions.process = {QStringLiteral("*")};
        } else if (!strings(process, "process", &m.permissions.process, &why)) {
            return fail(error, SourceError::Kind::BadManifest,
                        QStringLiteral("process 应为程序列表，或 true 表示任意程序"));
        }
    }
    QJsonArray rules;
    if (!objects(object.value(QLatin1String("requestHeaders")), "requestHeaders", &rules, &why))
        return fail(error, SourceError::Kind::BadManifest, why);
    for (const auto &item : rules) {
        const auto entry = item.toObject();
        SourceRequestHeaders rule;
        if (!fieldStrings(entry, "hosts", &rule.hosts, &why) || !fieldStrings(entry, "kinds", &rule.kinds, &why)
            || !headerValues(entry.value(QLatin1String("headers")), "requestHeaders.headers", &rule.headers, &why)) {
            return fail(error, SourceError::Kind::BadManifest, why);
        }
        m.requestHeaders.append(rule);
    }
    QJsonArray settings;
    if (!objects(object.value(QLatin1String("settings")), "settings", &settings, &why))
        return fail(error, SourceError::Kind::BadManifest, why);
    for (const auto &item : settings) {
        const auto entry = item.toObject();
        SourceSetting setting;
        if (!fieldString(entry, "key", &setting.key, &why) || !fieldString(entry, "label", &setting.label, &why)
            || !fieldString(entry, "help", &setting.help, &why) || !fieldString(entry, "link", &setting.link, &why)
            || !fieldString(entry, "type", &setting.type, &why)) {
            return fail(error, SourceError::Kind::BadManifest, why);
        }
        QJsonArray options;
        if (!objects(entry.value(QLatin1String("options")), "settings.options", &options, &why))
            return fail(error, SourceError::Kind::BadManifest, why);
        for (const auto &option : options) {
            const auto value = option.toObject();
            SourceSettingOption choice;
            if (!fieldString(value, "value", &choice.value, &why)
                || !fieldString(value, "label", &choice.label, &why)) {
                return fail(error, SourceError::Kind::BadManifest, why);
            }
            setting.options.append(choice);
        }
        m.settings.append(setting);
    }
    QJsonArray navigation;
    if (!objects(object.value(QLatin1String("navigation")), "navigation", &navigation, &why))
        return fail(error, SourceError::Kind::BadManifest, why);
    for (const auto &item : navigation) {
        const auto entry = item.toObject();
        SourceNavItem nav;
        if (!fieldString(entry, "title", &nav.title, &why) || !fieldString(entry, "page", &nav.page, &why)
            || !fieldString(entry, "builtin", &nav.builtin, &why) || !fieldString(entry, "icon", &nav.icon, &why)) {
            return fail(error, SourceError::Kind::BadManifest, why);
        }
        m.navigation.append(nav);
    }

    // What Load checks, in its order.
    if (m.id.isEmpty()) return fail(error, SourceError::Kind::BadManifest, QStringLiteral("plugin.json 缺少 id"));
    // The id names the plugin's folder and data, so it may not lead out of them.
    if (!isValidId(m.id))
        return fail(error, SourceError::Kind::BadManifest, QStringLiteral("插件不能叫 %1").arg(m.id));
    if (m.name.isEmpty()) m.name = m.id;
    if (m.playback.isEmpty()) m.playback = QStringLiteral("stream");
    if (m.main.isEmpty()) m.main = QStringLiteral("index.js");
    if (!m.minAppVersion.isEmpty()) {
        QList<qint64> numbers;
        if (!versionNumbers(m.minAppVersion, &numbers)) {
            return fail(error, SourceError::Kind::BadManifest,
                        QStringLiteral("minAppVersion 不是版本号：%1").arg(m.minAppVersion));
        }
        if (isNewer(m.minAppVersion, compatibilityVersion())) {
            return fail(error, SourceError::Kind::NeedsNewerApp,
                        QStringLiteral("“%1”需要 MyGo Music %2 或更高版本，请先更新应用").arg(m.name, m.minAppVersion),
                        m.minAppVersion);
        }
    }
    if (!checkRequestHeaders(m, &why)) return fail(error, SourceError::Kind::BadManifest, why);
    // An id of ".." would run code from outside the plugin.
    if (!isLocalPath(m.main))
        return fail(error, SourceError::Kind::BadManifest,
                    QStringLiteral("main 必须是插件目录内的文件：%1").arg(m.main));
    return true;
}

bool SourceManifest::load(const QString &dir, SourceManifest *out, SourceError *error, const QStringList &languages)
{
    if (!out) return false;
    const auto path = QDir(dir).filePath(QStringLiteral("plugin.json"));
    QByteArray bytes;
    // No symlink: a plugin reads no file but its own.
    if (QFileInfo(path).isSymLink() || !SourceFile::read(path, kMaxManifest, &bytes))
        return fail(error, SourceError::Kind::BadManifest, QStringLiteral("无法读取 plugin.json"), path);
    if (!parse(bytes, out, error)) return false;
    // The app's own source has this id.
    if (out->id == reservedId())
        return fail(error, SourceError::Kind::BadManifest, QStringLiteral("插件不能叫 %1").arg(out->id));
    const QFileInfo entry(out->entryPath(dir));
    if (!entry.isFile() || entry.isSymLink())
        return fail(error, SourceError::Kind::BadManifest, QStringLiteral("插件入口文件不存在：%1").arg(out->main),
                    entry.filePath());
    for (const auto &language : languages.isEmpty() ? defaultLanguages() : languages) {
        if (language == QLatin1String("en") || !languagePattern().match(language).hasMatch()) continue;
        const auto locale = dir + QStringLiteral("/locales/") + language + QStringLiteral(".json");
        // One the plugin didn't write isn't its mistake.
        if (!QFileInfo::exists(locale)) continue;
        if (!readLocale(locale, &out->locales, error)) return false;
    }
    return true;
}

QString SourceManifest::iconPath(const QString &dir) const
{
    return icon.isEmpty() || !isLocalPath(icon) ? QString() : dir + '/' + icon;
}

QString SourceManifest::text(const QString &language, const QString &english) const
{
    if (language.isEmpty() || language == QLatin1String("en")) return english;
    const auto translated = locales.value(language).value(english);
    return translated.isEmpty() ? english : translated;
}

QVariantMap SourceManifest::info(const QString &language) const
{
    QVariantList list;
    for (const auto &setting : settings) {
        QVariantList options;
        // Option values are never translated.
        for (const auto &option : setting.options)
            options.append(QVariantMap{{"value", option.value}, {"label", text(language, option.label)}});
        QVariantMap item{{"key", setting.key}, {"label", text(language, setting.label)},
            {"help", text(language, setting.help)}, {"link", setting.link}, {"type", setting.type}};
        if (!options.isEmpty()) item.insert(QStringLiteral("options"), options);
        list.append(item);
    }
    QVariantList sidebar;
    for (const auto &item : navigation)
        sidebar.append(QVariantMap{{"title", text(language, item.title)}, {"page", item.page},
            {"builtin", item.builtin}, {"icon", item.icon}});
    QVariantMap out{{"id", id}, {"name", text(language, name)}, {"version", version}, {"playback", playback}};
    if (!list.isEmpty()) out.insert(QStringLiteral("settings"), list);
    if (!sidebar.isEmpty()) out.insert(QStringLiteral("navigation"), sidebar);
    return out;
}

QVariantMap SourceManifest::toVariant() const
{
    QVariantList rules, list, sidebar;
    for (const auto &rule : requestHeaders) rules.append(rule.toVariant());
    for (const auto &setting : settings) list.append(setting.toVariant());
    for (const auto &item : navigation) sidebar.append(item.toVariant());
    QVariantMap out{{"id", id}, {"name", name}, {"version", version}, {"main", main}, {"playback", playback},
        {"entryType", isTypeScript() ? "ts" : "js"}, {"permissions", permissions.toVariant()}};
    if (!icon.isEmpty()) out.insert(QStringLiteral("icon"), icon);
    if (!minAppVersion.isEmpty()) out.insert(QStringLiteral("minAppVersion"), minAppVersion);
    if (!rules.isEmpty()) out.insert(QStringLiteral("requestHeaders"), rules);
    if (!list.isEmpty()) out.insert(QStringLiteral("settings"), list);
    if (!sidebar.isEmpty()) out.insert(QStringLiteral("navigation"), sidebar);
    return out;
}
