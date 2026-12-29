// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 QueMusic Contributors
// Modified for WanMusic.
//
#include "DownloadedMusicModel.h"
#include "DownloadFiles.h"
#include "LocalMedia.h"
#include "MediaTypes.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QStringList>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

namespace {

// 只展示应用登记且仍在磁盘上的下载，另存为的文件也以记录中的完整路径为准。
QVector<DownloadedItem> scanDownloads()
{
    auto entries = DownloadFiles::records();
    QVector<DownloadedItem> items;
    auto append = [&items](const QFileInfo &fi, const QVariantMap &meta) {
        DownloadedItem item;
        item.fileName = fi.fileName();
        item.fileUrl = QUrl::fromLocalFile(fi.absoluteFilePath()).toString();
        item.album = meta.value("album").toString();
        item.providerId = meta.value("providerId").toString();
        item.type = meta.value("type").toString();
        item.quality = meta.value("quality", -1).toInt();
        item.title = meta.value(QStringLiteral("title")).toString();
        item.artist = meta.value(QStringLiteral("artist")).toString();
        item.cover = meta.value(QStringLiteral("cover")).toString();
        item.duration = meta.value(QStringLiteral("duration")).toInt();
        item.hash = meta.value(QStringLiteral("hash")).toString();
        item.lyrics = meta.value(QStringLiteral("lyrics")).toList();
        item.translate = meta.value(QStringLiteral("translate")).toList();
        if (item.title.isEmpty())
            item.title = fi.completeBaseName();

        items.append(item);
    };

    for (auto i = entries.cbegin(); i != entries.cend(); ++i) {
        const QFileInfo fi(i.key());
        if (fi.isFile() && MediaTypes::isAudioFile(fi) && !fi.isSymLink())
            append(fi, i.value());
    }
    return items;
}

} // namespace

DownloadedMusicModel::DownloadedMusicModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

void DownloadedMusicModel::setDownloadDir(const QString &dir)
{
    if (m_downloadDir == dir)
        return;
    // 目录切换立即撤销旧扫描和旧行，防止在新目录标题下操作上一个目录的文件。
    ++m_generation;
    m_downloadDir = dir;
    if (!m_items.isEmpty())
        applyItems({});
    emit downloadDirChanged();
}

int DownloadedMusicModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_items.size());
}

QVariant DownloadedMusicModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_items.size())
        return {};

    const DownloadedItem &item = m_items.at(index.row());
    switch (role) {
    case TitleRole:     return item.title;
    case ArtistRole:    return item.artist;
    case AlbumRole:     return item.album;
    case ProviderIdRole: return item.providerId;
    case TypeRole:      return item.type;
    case QualityRole:   return item.quality;
    case CoverRole:     return item.cover;
    case DurationRole:  return item.duration;
    case HashRole:      return item.hash;
    case FileNameRole:  return item.fileName;
    case FileUrlRole:   return item.fileUrl;
    case LyricsRole:    return item.lyrics;
    case TranslateRole: return item.translate;
    case PaytypeRole:   return 0;   // 线上付费类型：下载页无此信息，恒免费
    default:            return {};
    }
}

QHash<int, QByteArray> DownloadedMusicModel::roleNames() const
{
    return {
        { TitleRole,      "title" },
        { ArtistRole,     "artist" },
        { AlbumRole,      "album" },
        { ProviderIdRole, "providerId" },
        { TypeRole,       "type" },
        { QualityRole,    "quality" },
        { CoverRole,      "cover" },
        { DurationRole,   "duration" },
        { HashRole,       "hash" },
        { FileNameRole,   "fileName" },
        { FileUrlRole,    "fileUrl" },
        { LyricsRole,     "lyrics" },
        { TranslateRole,  "translate" },
        { PaytypeRole,    "paytype" }
    };
}

QVariantMap DownloadedMusicModel::get(int row) const
{
    if (row < 0 || row >= m_items.size())
        return {};

    const DownloadedItem &item = m_items.at(row);
    QVariantMap m;
    m.insert(QStringLiteral("title"), item.title);
    m.insert(QStringLiteral("artist"), item.artist);
    m.insert(QStringLiteral("album"), item.album);
    m.insert(QStringLiteral("providerId"), item.providerId);
    m.insert(QStringLiteral("type"), item.type);
    m.insert(QStringLiteral("quality"), item.quality);
    m.insert(QStringLiteral("cover"), item.cover);
    m.insert(QStringLiteral("duration"), item.duration);
    m.insert(QStringLiteral("hash"), item.hash);
    m.insert(QStringLiteral("fileName"), item.fileName);
    m.insert(QStringLiteral("fileUrl"), item.fileUrl);
    m.insert(QStringLiteral("lyrics"), item.lyrics);
    m.insert(QStringLiteral("translate"), item.translate);
    m.insert(QStringLiteral("paytype"), 0);
    return m;
}

// 读取数据库与文件检查放到线程池，避免阻塞界面
void DownloadedMusicModel::reload()
{
    // 同一时刻只跑一次扫描：删除多个文件不该触发同样多次全目录枚举
    if (m_scanRunning) {
        m_rescanPending = true;
        return;
    }
    m_scanRunning = true;
    const quint64 generation = ++m_generation;

    auto *watcher = new QFutureWatcher<QVector<DownloadedItem>>(this);
    connect(watcher, &QFutureWatcher<QVector<DownloadedItem>>::finished, this,
            [this, watcher, generation] {
        watcher->deleteLater();
        m_scanRunning = false;
        if (generation == m_generation)
            applyItems(watcher->result());
        if (m_rescanPending) {
            m_rescanPending = false;
            reload();
        }
    });
    watcher->setFuture(QtConcurrent::run(scanDownloads));
}

void DownloadedMusicModel::scheduleReload()
{
    if (m_reloadScheduled)
        return;
    m_reloadScheduled = true;
    QMetaObject::invokeMethod(this, [this] {
        m_reloadScheduled = false;
        reload();
    }, Qt::QueuedConnection);
}

void DownloadedMusicModel::removeFile(const QString &fileUrl)
{
    const QString path = QUrl(fileUrl).toLocalFile();
    if (path.isEmpty())
        return;

    auto *watcher = new QFutureWatcher<void>(this);
    connect(watcher, &QFutureWatcher<void>::finished, this, [this, watcher] {
        watcher->deleteLater();
        scheduleReload();
    });
    watcher->setFuture(QtConcurrent::run([path] {
        if (!QFile::moveToTrash(path) && !QFile::remove(path))
            return;
        DownloadFiles::forget(path);
    }));
}

void DownloadedMusicModel::syncSidecar(const QString &fileUrl)
{
    const QString path = QUrl(fileUrl).toLocalFile();
    if (path.isEmpty())
        return;

    auto *watcher = new QFutureWatcher<void>(this);
    connect(watcher, &QFutureWatcher<void>::finished, this, [this, watcher] {
        watcher->deleteLater();
        scheduleReload();
    });
    watcher->setFuture(QtConcurrent::run([path] {
        const auto tags = LocalMedia::readAudioInfo(path);
        QVariantMap fields;
        for (const auto &key : {"title", "artist", "album"}) {
            if (!tags.value(key).toString().isEmpty())
                fields.insert(key, tags.value(key));
        }
        if (tags.value("duration").toInt() > 0)
            fields.insert("duration", tags.value("duration").toLongLong() * 1000);
        if (!fields.isEmpty())
            DownloadFiles::syncMetadata(path, fields);
    }));
}

void DownloadedMusicModel::applyItems(const QVector<DownloadedItem> &items)
{
    // 行集合没变时只发 dataChanged：整表 reset 会重建所有 delegate
    if (items.size() == m_items.size()) {
        bool sameOrder = true;
        for (int i = 0; i < items.size(); ++i) {
            if (items.at(i).fileUrl != m_items.at(i).fileUrl) {
                sameOrder = false;
                break;
            }
        }
        if (sameOrder) {
            m_items = items;
            if (!items.isEmpty())
                emit dataChanged(index(0), index(int(items.size()) - 1));
            emit countChanged();
            return;
        }
    }

    beginResetModel();
    m_items = items;
    endResetModel();
    emit countChanged();
}
