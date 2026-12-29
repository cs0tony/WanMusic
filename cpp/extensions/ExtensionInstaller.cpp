// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 QueMusic Contributors
// Modified for WanMusic.
#include "ExtensionInstaller.h"

#include "ExtensionStore.h"

#include "../sources/SourceArchive.h"
#include "../sources/SourceError.h"
#include "../sources/SourceFile.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUrl>

namespace {
constexpr qint64 kMaxArchiveBytes = 64LL * 1024 * 1024;   // the market's own cap
constexpr qint64 kMaxUnpackedBytes = 256LL * 1024 * 1024;

// Whether input names a zip on this machine, file:// URLs included.
QString zipPath(const QString &raw)
{
    QString local = raw;
    const QUrl url(raw);
    if (url.isLocalFile())
        local = url.toLocalFile();
    const QFileInfo info(local);
    if (info.isFile() && local.endsWith(".zip", Qt::CaseInsensitive))
        return local;
    return {};
}

// Look for the manifest at the archive root or inside a single wrapper folder.
QString infoRoot(const QString &dir)
{
    const auto hasManifest = [](const QString &folder) {
        return QDir(folder).exists("info.json") || QDir(folder).exists("manifest.json");
    };
    if (hasManifest(dir))
        return dir;
    const QFileInfoList dirs = QDir(dir).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    if (dirs.size() == 1 && hasManifest(dirs.first().absoluteFilePath()))
        return dirs.first().absoluteFilePath();
    return {};
}
} // namespace

ExtensionInstaller::ExtensionInstaller(ExtensionStore *store, QObject *parent)
    : QObject(parent), m_store(store)
{
}

QString ExtensionInstaller::installArchive(const QByteArray &archive, const QString &idHint,
                                           const QString &repo,
                                           QString *installedId, const QString &localPackage)
{
    if (archive.isEmpty())
        return QStringLiteral("插件包为空");
    if (archive.size() > kMaxArchiveBytes)
        return QStringLiteral("插件包超过 64 MB");

    const QString root = ExtensionStore::extensionsDir();
    if (!SourceFile::makePrivateDir(root))
        return QStringLiteral("无法创建扩展目录");

    QTemporaryDir temp(root + QStringLiteral("/.unpack-XXXXXX"));
    if (!temp.isValid())
        return QStringLiteral("无法创建临时目录");

    const QString archivePath = temp.filePath(QStringLiteral("package.zip"));
    if (!SourceFile::write(archivePath, archive, false))
        return QStringLiteral("无法写入临时文件");

    SourceError error;
    const QString unpacked = temp.filePath(QStringLiteral("pkg"));
    if (!SourceArchive::unzip(archivePath, unpacked, &error,
                              SourceLimits{kMaxArchiveBytes, kMaxUnpackedBytes, 50000}))
        return QStringLiteral("解压失败：%1").arg(error.message);

    const QString sourceRoot = infoRoot(unpacked);
    if (sourceRoot.isEmpty())
        return QStringLiteral("插件包里没有 info.json");

    const QString hint = sourceRoot == unpacked && idHint.isEmpty()
        ? QFileInfo(localPackage).completeBaseName() : idHint;
    return installFromDisk(sourceRoot, hint, repo, installedId);
}

QString ExtensionInstaller::installZip(const QString &path, QString *installedId)
{
    const QString local = zipPath(path);
    if (local.isEmpty())
        return QStringLiteral("不是可安装的 zip 包");
    QFile file(local);
    if (!file.open(QIODevice::ReadOnly))
        return QStringLiteral("无法打开插件包");
    return installArchive(file.read(kMaxArchiveBytes + 1), QString(),
                          QStringLiteral("local"), installedId, local);
}

QString ExtensionInstaller::installFolder(const QString &path, QString *installedId)
{
    QString local = path;
    const QUrl url(path);
    if (url.isLocalFile())
        local = url.toLocalFile();
    const QFileInfo info(local);
    if (!info.isDir())
        return QStringLiteral("不是扩展文件夹");
    const QString root = infoRoot(info.absoluteFilePath());
    if (root.isEmpty())
        return QStringLiteral("文件夹里没有 info.json");
    return installFromDisk(root, info.fileName(), QStringLiteral("local"), installedId);
}

QString ExtensionInstaller::installFromDisk(const QString &source, const QString &idHint,
                                            const QString &repo,
                                            QString *installedId)
{
    // Validate the copy we will actually install. A rejected package must never
    // displace the current renderer, even for an update.
    const QString root = ExtensionStore::extensionsDir();
    if (!SourceFile::makePrivateDir(root))
        return QStringLiteral("无法创建扩展目录");
    QTemporaryDir work(root + "/.install-XXXXXX");
    if (!work.isValid())
        return QStringLiteral("无法创建临时目录");
    const QString stage = work.filePath("new");
    SourceError error;
    if (!SourceArchive::copyFolder(source, stage, &error))
        return QStringLiteral("复制扩展文件失败：%1").arg(error.message);
    const ExtensionInfo info = ExtensionInfo::load(stage);
    if (!info.valid)
        return QStringLiteral("扩展无效：%1").arg(info.error);
    // Prefer the market ID or wrapper folder over the temporary "pkg" name.
    QString id = ExtensionStore::sanitizeId(idHint);
    if (id.isEmpty() && QFileInfo(source).fileName() != "pkg")
        id = ExtensionStore::sanitizeId(QFileInfo(source).fileName());
    if (id.isEmpty())
        id = ExtensionStore::sanitizeId(info.rawId);
    if (id.isEmpty() || id.startsWith("builtin.") || id == "lyrics" || id == "function"
        || (repo == "market" && id != idHint))
        return QStringLiteral("扩展 ID 无效或与市场不符");

    const QString target = ExtensionStore::pluginDir(id);
    const bool replacing = QFileInfo::exists(target);
    if (replacing) {
        const auto old = ExtensionInfo::load(target);
        if (!old.valid)
            return QStringLiteral("同名扩展类型不同，请先移除原插件");
        if (!QDir().rename(target, work.filePath("old")))
            return QStringLiteral("无法覆盖同名扩展，请先删除");
    }
    if (!QDir().rename(stage, target)) {
        if (replacing && !QDir().rename(work.filePath("old"), target))
            work.setAutoRemove(false);
        return QStringLiteral("无法写入扩展目录");
    }
    if (installedId)
        *installedId = id;

    ExtensionInstalled entry;
    entry.id = id;
    entry.name = info.name == info.id ? id : info.name;
    entry.version = info.version;
    entry.repo = repo;
    entry.installedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    m_store->registerInstalled(entry);
    return {};
}

QString ExtensionInstaller::uninstall(const QString &id)
{
    if (id.isEmpty() || id == "." || id == ".." || id.startsWith("builtin.")
        || id.contains('/') || id.contains('\\'))
        return QStringLiteral("扩展不存在");
    if (!SourceFile::remove(ExtensionStore::pluginDir(id)))
        return QStringLiteral("删除歌词界面目录失败");
    m_store->removeInstalled(id);
    return {};
}
