// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <QMap>
#include <QVariantMap>

// 只在线程池调用。先处理带正确后缀的隔离副本，发布成功后才生成附件和数据库记录。
namespace DownloadFiles {
QString prepare(const QString &tempAudioPath, const QString &finalPath, const QVariantMap &meta);
QString record(const QString &finalPath, const QVariantMap &meta);
QMap<QString, QVariantMap> importedSongs();
QMap<QString, QVariantMap> records();
void syncMetadata(const QString &path, const QVariantMap &fields);
void forget(const QString &path);
}
