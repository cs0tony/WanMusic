// SPDX-License-Identifier: Apache-2.0

#include "LocalLibraryModel.h"

#include "api/LocalFavoritesStore.h"
#include "api/MusicApiService.h"
#include "cpp/DbService.h"
#include "cpp/DownloadFiles.h"
#include "cpp/module/LocalTrackReader.h"
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QFileInfo>
#include <QSet>
#include "cpp/LocalMusicScanner.h"
#include "cpp/FolderModel.h"
#include "cpp/playback/PlaybackHistory.h"
#include "cpp/MediaIdentity.h"
#include <QRegularExpression>
#include "widgets/Config.h"

#include <QUrl>
#include <algorithm>

namespace {
QStringList audioNameFilters()
{
    return {
        QStringLiteral("*.mp3"), QStringLiteral("*.wav"), QStringLiteral("*.aac"),
        QStringLiteral("*.flac"), QStringLiteral("*.ogg"), QStringLiteral("*.eac3"),
        QStringLiteral("*.wma"), QStringLiteral("*.ac3"), QStringLiteral("*.alac"),
        QStringLiteral("*.mkv"), QStringLiteral("*.wmv"), QStringLiteral("*.avi"),
        QStringLiteral("*.mpeg4"), QStringLiteral("*.m4a"),
    };
}

// 单次扫描同时按专辑和歌手分组。缺失标签归入未知组，封面取首个可用值。
void groupTracks(const QVector<TrackRow> &rows,
                 QVector<GroupCard> &albumsOut, QVector<GroupCard> &artistsOut)
{
    albumsOut.clear();
    artistsOut.clear();
    QHash<QString, int> albumIndex;
    QHash<QString, int> artistIndex;
    for (const TrackRow &row : rows) {
        const QString albumName = row.groupAlbum();

        const auto albumIt = albumIndex.constFind(albumName);
        if (albumIt == albumIndex.cend()) {
            albumIndex.insert(albumName, albumsOut.size());
            albumsOut.append({ albumName, row.groupArtist(), row.cover, 1 });
        } else {
            GroupCard &card = albumsOut[albumIt.value()];
            card.count += 1;
            if (card.cover.isEmpty() && !row.cover.isEmpty())
                card.cover = row.cover;
            if (card.artist == QStringLiteral("未知歌手") && !row.artist.isEmpty())
                card.artist = row.artist;
        }

        for (const auto &name : row.artistNames()) {
            const auto key = name.toCaseFolded();
            auto it = artistIndex.constFind(key);
            if (it == artistIndex.cend()) {
                artistIndex.insert(key, artistsOut.size());
                artistsOut.append({ name, QString(), row.cover, 1 });
            } else {
                GroupCard &card = artistsOut[it.value()];
                ++card.count;
                if (card.cover.isEmpty())
                    card.cover = row.cover;
            }
        }
    }
    const auto byName = [](const GroupCard &a, const GroupCard &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    };
    std::sort(albumsOut.begin(), albumsOut.end(), byName);
    std::sort(artistsOut.begin(), artistsOut.end(), byName);
}
} // namespace

QStringList TrackRow::artistNames() const
{
    // 只按明确的分隔符拆分，保留 AC/DC 和 Earth, Wind & Fire 等完整名称。
    static const QRegularExpression separator(QStringLiteral(R"( / |;|、| feat\. | ft\. )"),
                                              QRegularExpression::CaseInsensitiveOption);
    QStringList names;
    for (const auto &part : artist.split(separator, Qt::SkipEmptyParts)) {
        const auto name = part.trimmed();
        if (!name.isEmpty() && !names.contains(name, Qt::CaseInsensitive))
            names.append(name);
    }
    if (names.isEmpty())
        names.append(QStringLiteral("未知歌手"));
    return names;
}

// ──────────────────────────── LocalLibraryModel ────────────────────────────

LocalLibraryModel::LocalLibraryModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int LocalLibraryModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

QVariant LocalLibraryModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const TrackRow &r = m_rows.at(index.row());
    switch (role) {
    case PathRole: return r.path;
    case FileNameRole: return r.fileName;
    case TitleRole: return r.displayTitle();
    case ArtistRole: return r.artist;
    case AlbumRole: return r.album;
    case DurationRole: return r.duration;
    case CoverRole: return r.cover;
    case ModifiedRole: return r.modifiedMs;
    default: return {};
    }
}

QHash<int, QByteArray> LocalLibraryModel::roleNames() const
{
    return {
        { PathRole, "path" },
        { FileNameRole, "fileName" },
        { TitleRole, "title" },
        { ArtistRole, "artist" },
        { AlbumRole, "album" },
        { DurationRole, "duration" },
        { CoverRole, "cover" },
        { ModifiedRole, "modified" },
    };
}

void LocalLibraryModel::sort(int column, Qt::SortOrder order)
{
    if (column < 0) {
        // 详情表在离开时清空，新页面按自身行序展示。
        if (m_sortColumn != -1) {
            m_sortColumn = -1;
            emit sortChanged();
        }
        return;
    }
    m_sortColumn = column;
    m_sortOrder = order;
    const auto keyLess = [order](const QString &a, const QString &b) {
        return order == Qt::AscendingOrder
            ? a.compare(b, Qt::CaseInsensitive) < 0
            : a.compare(b, Qt::CaseInsensitive) > 0;
    };
    emit layoutAboutToBeChanged();
    switch (column) {
    case 0:   // 标题
        std::stable_sort(m_rows.begin(), m_rows.end(),
                         [keyLess](const TrackRow &a, const TrackRow &b) {
                             return keyLess(a.displayTitle(), b.displayTitle());
                         });
        break;
    case 1:   // 歌手
        std::stable_sort(m_rows.begin(), m_rows.end(),
                         [keyLess](const TrackRow &a, const TrackRow &b) {
                             return keyLess(a.artist, b.artist);
                         });
        break;
    case 2:   // 专辑
        std::stable_sort(m_rows.begin(), m_rows.end(),
                         [keyLess](const TrackRow &a, const TrackRow &b) {
                             return keyLess(a.album, b.album);
                         });
        break;
    case 3:   // 时长
        std::stable_sort(m_rows.begin(), m_rows.end(),
                         [order](const TrackRow &a, const TrackRow &b) {
                             return order == Qt::AscendingOrder
                                 ? a.duration < b.duration : a.duration > b.duration;
                         });
        break;
    default:
        break;
    }
    emit layoutChanged();
    emit sortChanged();
}

void LocalLibraryModel::setRows(QVector<TrackRow> rows)
{
    beginResetModel();
    m_rows = std::move(rows);
    endResetModel();
    emit countChanged();
    if (m_sortColumn >= 0)
        sort(m_sortColumn, m_sortOrder);   // 新行集落定后维持表头排序语义
}

QVariantMap LocalLibraryModel::rowAt(int index) const
{
    if (index < 0 || index >= m_rows.size())
        return {};
    const TrackRow &r = m_rows.at(index);
    return {
        { "path", r.path },
        { "fileName", r.fileName },
        { "title", r.title },
        { "artist", r.artist },
        { "album", r.album },
        { "duration", r.duration },
        { "cover", r.cover },
        { "modified", r.modifiedMs },
    };
}

TrackRow LocalLibraryModel::trackAt(int index) const
{
    return index >= 0 && index < m_rows.size() ? m_rows.at(index) : TrackRow {};
}

// ──────────────────────────── GroupListModel ────────────────────────────

GroupListModel::GroupListModel(const QString &kind, QObject *parent)
    : QAbstractListModel(parent)
    , m_kind(kind)
{
}

int GroupListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_cards.size();
}

QVariant GroupListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_cards.size())
        return {};
    const GroupCard &c = m_cards.at(index.row());
    switch (role) {
    case NameRole: return c.name;
    case ArtistRole: return c.artist;
    case CoverRole: return c.cover;
    case CountRole: return c.count;
    case KindRole: return m_kind;
    default: return {};
    }
}

QHash<int, QByteArray> GroupListModel::roleNames() const
{
    return {
        { NameRole, "name" },
        { ArtistRole, "artist" },
        { CoverRole, "cover" },
        { CountRole, "count" },
        { KindRole, "kind" },
    };
}

void GroupListModel::setGroups(QVector<GroupCard> groups)
{
    beginResetModel();
    m_cards = groups;
    endResetModel();
    emit countChanged();
}

QVariantMap GroupListModel::cardAt(int index) const
{
    if (index < 0 || index >= m_cards.size())
        return {};
    const GroupCard &c = m_cards.at(index);
    return {
        { "name", c.name },
        { "folderId", c.folderId },
        { "artist", c.artist },
        { "cover", c.cover },
        { "count", c.count },
        { "kind", m_kind },
    };
}

// ─────────────────────────── LibraryAggregator ───────────────────────────

LibraryAggregator::LibraryAggregator(QObject *parent)
    : QObject(parent)
{
    m_allModel = new LocalLibraryModel(this);
    m_albumsModel = new GroupListModel(QStringLiteral("album"), this);
    m_artistsModel = new GroupListModel(QStringLiteral("artist"), this);
    m_likedModel = new LocalLibraryModel(this);

    // 用零延迟定时器合并同一轮事件中的多次重建请求。
    m_rebuildCoalescer.setInterval(0);
    m_rebuildCoalescer.setSingleShot(true);
    connect(&m_rebuildCoalescer, &QTimer::timeout, this, &LibraryAggregator::rebuildNow);

    connect(LocalFavoritesStore::instance(), &LocalFavoritesStore::localLikesChanged,
            this, &LibraryAggregator::rebuildLikes);
}

void LibraryAggregator::bindFolders(FolderModel *folderModel)
{
    m_folders = folderModel;
    m_downloadCoalescer.setSingleShot(true);
    m_downloadCoalescer.setInterval(150);
    connect(&m_downloadCoalescer, &QTimer::timeout, this, &LibraryAggregator::syncDownloads);
    if (auto *api = MusicApiService::instance()) {
        auto *tasks = api->downloader();
        connect(tasks, &DownloadManager::completedCountChanged, this, [this] { m_downloadCoalescer.start(); });
        connect(tasks, &DownloadManager::downloadedFilesChanged, this, [this] { m_downloadCoalescer.start(); });
    }
    syncDownloads();
    connect(folderModel, &QAbstractItemModel::rowsInserted,
            this, &LibraryAggregator::syncScanners, Qt::QueuedConnection);
    connect(folderModel, &QAbstractItemModel::rowsRemoved,
            this, &LibraryAggregator::syncScanners, Qt::QueuedConnection);
    connect(folderModel, &QAbstractItemModel::modelReset,
            this, &LibraryAggregator::syncScanners, Qt::QueuedConnection);
    syncScanners();
}

void LibraryAggregator::syncScanners()
{
    if (!m_folders)
        return;
    // 登记文件夹行集（folderId/name/path），与现有扫描器集合对齐
    QHash<QString, QPair<QString, QString>> wanted;   // path → (name, path)
    const int n = m_folders->rowCount();
    for (int i = 0; i < n; ++i) {
        const QModelIndex idx = m_folders->index(i, 0);
        const QString name = m_folders->data(idx, FolderModel::NameRole).toString();
        QString path = m_folders->data(idx, FolderModel::PathRole).toString();
        if (path.startsWith(QLatin1String("file://")))
            path = QUrl(path).toLocalFile();
        if (!path.isEmpty())
            wanted.insert(path, { name, path });
    }
    for (const QString &folderPath : m_scanners.keys()) {
        if (!wanted.contains(folderPath)) {
            LocalMusicScanner *scanner = m_scanners.take(folderPath);
            m_rowsByFolder.remove(folderPath);
            scanner->disconnect(this);
            if (scanner->scanning()) {
                --m_scanningCount;
                emit scanningChanged();
            }
            scanner->deleteLater();   // 析构内部停线程（generation 门禁）
        }
    }
    for (auto it = wanted.cbegin(); it != wanted.cend(); ++it) {
        const QString folderPath = it.key();
        if (m_scanners.contains(folderPath))
            continue;
        auto *scanner = new LocalMusicScanner(this);
        scanner->setObjectName(QStringLiteral("LocalScanner/") + it.value().first);
        // 注册时读取递归设置，设置目录后立即开始扫描。
        scanner->setRecursive(Config::instance()->recursive());
        scanner->setShowDirs(false);
        scanner->setNameFilters(audioNameFilters());
        connect(scanner, &LocalMusicScanner::scanFinished, this,
                [this, scanner] { onScannerChanged(scanner); });
        connect(scanner, &LocalMusicScanner::dataChanged, this,
                [this, scanner](const QModelIndex &first, const QModelIndex &last) {
                    onScannerChanged(scanner, first.row(), last.row());
                });
        connect(scanner, &LocalMusicScanner::metadataReady, this, &LibraryAggregator::scheduleRebuild);
        connect(scanner, &LocalMusicScanner::scanningChanged, this,
                [this, scanner] {
                    if (scanner->scanning()) {
                        ++m_scanningCount;
                    } else if (m_scanningCount > 0) {
                        --m_scanningCount;
                    }
                    emit scanningChanged();
                });
        connect(scanner, &LocalMusicScanner::deleteProgress,
                this, &LibraryAggregator::deleteProgress);
        connect(scanner, &LocalMusicScanner::deleteFinished, this,
                [this, scanner](int removed, int failedCount) {
                    emit deleteFinished(removed, failedCount);
                    onScannerChanged(scanner);
                });
        m_scanners.insert(folderPath, scanner);
        // setFolder 会同步发出首次 scanningChanged，必须先完成接线。
        scanner->setFolder(QUrl::fromLocalFile(folderPath));
    }
    scheduleRebuild();
}

void LibraryAggregator::onScannerChanged(LocalMusicScanner *scanner, int first, int last)
{
    auto &rows = m_rowsByFolder[scanner->folder().toLocalFile()];
    const bool partial = last >= 0 && rows.size() == scanner->rowCount();
    if (!partial) {
        rows.resize(scanner->rowCount());
        first = 0;
        last = rows.size() - 1;
    }
    for (int i = first; i <= last; ++i) {
        const QModelIndex idx = scanner->index(i, 0);
        TrackRow r;
        r.path = scanner->data(idx, LocalMusicScanner::FileUrlRole).toString();
        r.fileName = scanner->data(idx, LocalMusicScanner::FileNameRole).toString();
        r.title = scanner->data(idx, LocalMusicScanner::TitleRole).toString();
        r.artist = scanner->data(idx, LocalMusicScanner::ArtistRole).toString();
        r.album = scanner->data(idx, LocalMusicScanner::AlbumRole).toString();
        r.duration = scanner->data(idx, LocalMusicScanner::DurationRole).toInt();
        r.cover = scanner->data(idx, LocalMusicScanner::CoverUrlRole).toString();
        const QDateTime modified = scanner->data(idx, LocalMusicScanner::FileModifiedRole)
                                       .toDateTime();
        r.modifiedMs = modified.isValid() ? modified.toMSecsSinceEpoch() : 0;
        rows[i] = std::move(r);
    }
    // 大目录扫描中只更新变动区间，分组和排序最多每 300ms 合并刷新一次。
    if (!partial)
        scheduleRebuild();
    else if (!m_rebuildCoalescer.isActive())
        m_rebuildCoalescer.start(300);
}

// A save-as destination may contain unrelated files. Only merge tracks explicitly
// marked for import and keep the folder scanner as the authority for overlaps.
void LibraryAggregator::syncDownloads()
{
    if (m_readingDownloads) {
        m_refreshDownloads = true;
        return;
    }
    m_readingDownloads = true;
    auto *watcher = new QFutureWatcher<QVector<TrackRow>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        watcher->deleteLater();
        m_readingDownloads = false;
        auto rows = watcher->result();
        if (!rows.isEmpty() || !m_downloads.isEmpty()) {
            m_downloads = std::move(rows);
            scheduleRebuild();
        }
        if (std::exchange(m_refreshDownloads, false)) m_downloadCoalescer.start();
    });
    watcher->setFuture(QtConcurrent::run([previous = m_downloads] {
        const auto songs = DownloadFiles::importedSongs();
        QHash<QString, int> byPath;
        for (int i = 0; i < previous.size(); ++i) byPath.insert(previous[i].path, i);
        QVector<TrackRow> rows;
        LocalTrackReader reader;
        for (auto it = songs.cbegin(); it != songs.cend(); ++it) {
            const QFileInfo file(it.key());
            const auto &meta = it.value();
            TrackRow row;
            row.path = QUrl::fromLocalFile(it.key()).toString();
            row.modifiedMs = file.lastModified().toMSecsSinceEpoch();
            const int old = byPath.value(row.path, -1);
            if (old >= 0 && previous[old].modifiedMs == row.modifiedMs) {
                rows.append(previous[old]);
                continue;
            }
            row.fileName = file.fileName();
            row.title = meta.value("title").toString();
            row.artist = meta.value("artist").toString();
            row.album = meta.value("album").toString();
            row.duration = meta.value("duration").toInt() / 1000;
            row.cover = meta.value("cover").toString();
            bool failed = false;
            const auto tags = reader.read(it.key(), DbService::cacheDir(), failed);
            if (!failed) {
                if (row.title.isEmpty()) row.title = tags.title;
                if (row.artist.isEmpty()) row.artist = tags.artist;
                if (row.album.isEmpty()) row.album = tags.album;
                if (tags.duration > 0) row.duration = tags.duration;
                if (!tags.cover.isEmpty()) row.cover = tags.cover;
            }
            rows.append(row);
        }
        return rows;
    }));
}

void LibraryAggregator::scheduleRebuild()
{
    m_rebuildCoalescer.start(0);
}

void LibraryAggregator::rebuildNow()
{
    QVector<TrackRow> all;
    for (const QVector<TrackRow> &part : m_rowsByFolder)
        all += part;
    if (!m_downloads.isEmpty()) {
        QSet<QString> paths;
        for (const auto &row : std::as_const(all)) paths.insert(row.path);
        for (const auto &row : std::as_const(m_downloads))
            if (!paths.contains(row.path)) all.append(row);
    }
    m_allModel->setRows(all);

    // 曲库重建后同步更新收藏回填索引。
    m_trackIndex.clear();
    m_trackIndex.reserve(all.size());
    for (const TrackRow &row : all) {
        if (!row.path.isEmpty())
            m_trackIndex.insert(
                LocalFavoritesStore::instance()->trackIdForPath(row.path), row);
    }

    rebuildLikes();

    QVector<GroupCard> albums, artists;
    groupTracks(all, albums, artists);
    m_albumsModel->setGroups(std::move(albums));
    m_artistsModel->setGroups(std::move(artists));
    emit libraryChanged();
}

void LibraryAggregator::rebuildLikes()
{
    const auto likes = LocalFavoritesStore::instance()->localLikes();
    QVector<TrackRow> rows;
    rows.reserve(likes.size());
    for (const auto &entry : likes) {
        const auto snapshot = entry.toMap();
        const auto path = snapshot.value("path").toString();
        // 优先使用本次扫描的标签，未登记的文件仍可凭喜欢快照展示和播放。
        TrackRow row = m_trackIndex.value(snapshot.value("trackId").toString());
        if (row.path.isEmpty()) {
            row.path = QUrl::fromLocalFile(path).toString();
            row.fileName = QFileInfo(path).fileName();
        }
        if (row.title.isEmpty())
            row.title = snapshot.value("title").toString();
        if (row.artist.isEmpty())
            row.artist = snapshot.value("artist").toString();
        if (row.album.isEmpty())
            row.album = snapshot.value("album").toString();
        if (row.cover.isEmpty())
            row.cover = snapshot.value("cover").toString();
        if (row.duration <= 0)
            row.duration = int(snapshot.value("duration").toLongLong() / 1000);
        rows.append(std::move(row));
    }
    m_likedModel->setRows(std::move(rows));
}

QVector<TrackRow> LibraryAggregator::recentTracks() const
{
    // 只保留前 12 首，修改时间相同的条目维持原顺序。
    QVector<TrackRow> rows;
    rows.reserve(kHomeRows + 1);
    for (const auto &track : m_allModel->rows()) {
        if (rows.size() == kHomeRows && track.modifiedMs <= rows.last().modifiedMs)
            continue;
        const auto pos = std::upper_bound(rows.cbegin(), rows.cend(), track.modifiedMs,
            [](qint64 time, const TrackRow &row) { return time > row.modifiedMs; });
        rows.insert(pos, track);
        if (rows.size() > kHomeRows)
            rows.removeLast();
    }
    return rows;
}

QVector<TrackRow> LibraryAggregator::recentlyPlayed(const PlaybackHistory *history, int limit) const
{
    QVector<TrackRow> rows;
    QSet<QString> seen;
    for (int i = 0; i < history->rowCount() && (!limit || rows.size() < limit); ++i) {
        const auto entry = history->index(i);
        if (entry.data(PlaybackHistory::SourceRole).toInt() != MediaIdentity::Local)
            continue;
        const QString path = entry.data(PlaybackHistory::PathRole).toString();
        const QString id = LocalFavoritesStore::instance()->trackIdForPath(path);
        auto it = m_trackIndex.constFind(id);
        if (it == m_trackIndex.cend() || seen.contains(id))
            continue;
        seen.insert(id);
        // 封面与标签取扫描结果，播放路径保留历史原值以复用队列条目。
        rows.append(*it);
        rows.last().path = path;
    }
    return rows;
}

bool LibraryAggregator::matchesQuery(const QString &text, const QStringList &words)
{
    return std::all_of(words.begin(), words.end(), [&](const QString &word) {
        return text.contains(word, Qt::CaseInsensitive);
    });
}

bool LibraryAggregator::matchesQuery(const TrackRow &track, const QStringList &words)
{
    return std::all_of(words.begin(), words.end(), [&](const QString &word) {
        return track.displayTitle().contains(word, Qt::CaseInsensitive)
            || track.artist.contains(word, Qt::CaseInsensitive)
            || track.album.contains(word, Qt::CaseInsensitive)
            || track.fileName.contains(word, Qt::CaseInsensitive);
    });
}

QVector<TrackRow> LibraryAggregator::searchTracks(const QStringList &words) const
{
    QVector<TrackRow> results;
    for (const auto &track : m_allModel->rows()) {
        if (matchesQuery(track, words))
            results.append(track);
    }
    return results;
}

void LibraryAggregator::rescanAll()
{
    syncDownloads();
    for (LocalMusicScanner *scanner : m_scanners)
        scanner->rescan();
}

bool LibraryAggregator::deleteTrack(const QString &path)
{
    for (auto it = m_scanners.cbegin(); it != m_scanners.cend(); ++it) {
        LocalMusicScanner *scanner = it.value();
        for (int i = 0; i < scanner->rowCount(); ++i) {
            if (scanner->data(scanner->index(i, 0),
                              LocalMusicScanner::FileUrlRole).toString() == path) {
                connect(scanner, &LocalMusicScanner::deleteFinished, this, [this, path](int removed, int) {
                    if (!removed) return;
                    auto *watcher = new QFutureWatcher<void>(this);
                    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
                        watcher->deleteLater();
                        syncDownloads();
                    });
                    watcher->setFuture(QtConcurrent::run([path] {
                        const auto local = QUrl(path).toLocalFile();
                        if (!local.isEmpty() && !QFileInfo::exists(local)) DownloadFiles::forget(local);
                    }));
                }, Qt::SingleShotConnection);
                scanner->deleteFiles({ path });
                return true;
            }
        }
    }
    for (const auto &row : std::as_const(m_downloads)) {
        if (row.path != path) continue;
        auto *watcher = new QFutureWatcher<bool>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
            watcher->deleteLater();
            const bool ok = watcher->result();
            emit deleteFinished(int(ok), int(!ok));
            if (ok) syncDownloads();
        });
        watcher->setFuture(QtConcurrent::run([path] {
            const QString local = QUrl(path).toLocalFile();
            if (local.isEmpty() || (QFileInfo::exists(local) && !QFile::moveToTrash(local))) return false;
            DownloadFiles::forget(local);
            return true;
        }));
        return true;
    }
    return false;
}

QVariantMap LibraryAggregator::libraryRowByTrackId(const QString &trackId) const
{
    const auto it = m_trackIndex.constFind(trackId);
    return it == m_trackIndex.cend() ? QVariantMap {} : QVariantMap {
        { "path", it->path },
        { "fileName", it->fileName },
        { "title", it->title },
        { "artist", it->artist },
        { "album", it->album },
        { "duration", it->duration },
        { "cover", it->cover },
    };
}
