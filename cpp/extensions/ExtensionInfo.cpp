// SPDX-License-Identifier: Apache-2.0
#include "ExtensionInfo.h"

#include "../sources/SourceFile.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>

namespace {
constexpr qint64 kMaxInfoBytes = 128 * 1024;
constexpr int kApiVersion = 1;
} // namespace

bool ExtensionInfo::isLyricInterface(const QJsonObject &object)
{
    // runtime and entry are optional. Reject explicit non-QML declarations.
    return object.value("type").toString().compare("lyrics", Qt::CaseInsensitive) == 0
        && (!object.contains("runtime") || object.value("runtime").toString() == "qml")
        && (!object.contains("entry") || object.value("entry").toString().endsWith(".qml", Qt::CaseInsensitive));
}

ExtensionInfo ExtensionInfo::load(const QString &path, QString *error)
{
    ExtensionInfo info;
    info.path = path;
    info.id = QFileInfo(path).fileName();

    const auto fail = [&](const QString &reason) {
        info.error = reason;
        if (error)
            *error = reason;
        return info;
    };
    const QDir dir(path);
    const QString file = QStringLiteral("info.json");
    if (QFileInfo(path).isSymLink() || QFileInfo(dir.filePath(file)).isSymLink()
        || dir.exists("manifest.json"))
        return fail(QStringLiteral("扩展目录或清单无效"));
    QJsonDocument document;
    if (!SourceFile::readJson(dir.filePath(file), kMaxInfoBytes, &document) || !document.isObject())
        return fail(file + QStringLiteral(" 缺失或格式错误"));
    const auto object = document.object();
    if (object.contains("apiVersion") && object.value("apiVersion").toInt() != kApiVersion)
        return fail(QStringLiteral("扩展 API 版本不兼容"));

    if (!isLyricInterface(object))
        return fail(QStringLiteral("只支持使用 QML 入口的歌词界面插件"));
    const QString entry = object.value("entry").toString(QStringLiteral("plugin.qml"));
    const QFileInfo target(dir.filePath(entry));
    if (entry.isEmpty() || QDir::isAbsolutePath(entry) || entry.contains("..")
        || entry.contains('\\') || entry.contains(':') || target.isSymLink() || !target.isFile()
        || !target.canonicalFilePath().startsWith(dir.canonicalPath() + '/'))
        return fail(QStringLiteral("扩展入口必须是目录内的文件"));

    info.entry = entry;
    info.rawId = object.value(QLatin1String("id")).toString();
    info.name = object.value(QLatin1String("name")).toString(info.id);
    info.author = object.value("author").toString();
    info.version = object.value(QLatin1String("version")).toString();
    info.description = object.value(QLatin1String("description")).toString();
    info.preview = object.value(QLatin1String("preview")).toString(QStringLiteral("info.png"));
    info.valid = true;
    return info;
}
