// SPDX-License-Identifier: Apache-2.0

// 以文件 URL 作为播放与收藏键，聚合各目录的扫描快照并按歌手和专辑分组。
#ifndef WANMUSIC_LOCAL_LOCALLIBRARYMODEL_H
#define WANMUSIC_LOCAL_LOCALLIBRARYMODEL_H

#include <QAbstractListModel>
#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVector>

class LocalMusicScanner;
class PlaybackHistory;
class FolderModel;

// ─────────────────────────────── TrackRow ───────────────────────────────

struct TrackRow
{
    QString path;       // 播放与收藏使用 file:// URL
    QString fileName;
    QString title;
    QString artist;
    QString album;
    int duration = 0;   // 秒（扫描器单位；收藏快照毫秒在入口换算）
    QString cover;
    qint64 modifiedMs = 0;

    QString displayTitle() const
    {
        return title.isEmpty() ? fileName : title;
    }
    QString groupAlbum() const
    {
        const QString t = album.trimmed();
        return t.isEmpty() ? QStringLiteral("未知专辑") : t;
    }
    QStringList artistNames() const;
    QString groupArtist() const
    {
        const QString t = artist.trimmed();
        return t.isEmpty() ? QStringLiteral("未知歌手") : t;
    }
};

// ──────────────────────────── 曲库平铺模型 ────────────────────────────

// 行模型：聚合器写整表（reset），视图虚拟化直供。排序由模型自身实现
// （列排序：标题/歌手/专辑/时长/文件名），保持单一事实源。
class LocalLibraryModel final : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged FINAL)

public:
    enum Roles {
        PathRole = Qt::UserRole + 1,
        FileNameRole,
        TitleRole,
        ArtistRole,
        AlbumRole,
        DurationRole,
        CoverRole,
        ModifiedRole,
    };
    Q_ENUM(Roles)

    explicit LocalLibraryModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    void sort(int column, Qt::SortOrder order) override;

    // 聚合器整表写入（路径不变时保留排序语义由调用方决定）
    void setRows(QVector<TrackRow> rows);
    const QVector<TrackRow> &rows() const { return m_rows; }
    Q_INVOKABLE QVariantMap rowAt(int index) const;
    // C++ 侧取行（越界返回空行）
    TrackRow trackAt(int index) const;

    // 当前排序状态（表头指示用）
    int sortColumn() const { return m_sortColumn; }
    Qt::SortOrder sortOrder() const { return m_sortOrder; }

signals:
    void countChanged();
    void sortChanged();

private:
    QVector<TrackRow> m_rows;
    int m_sortColumn = -1;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
};

// ──────────────────────────── 聚合卡模型 ────────────────────────────

struct GroupCard
{
    QString name;
    QString artist;
    QString cover;
    int count = 0;
    int folderId = -1;
};

// 专辑与歌手按名称排序，缺失封面时显示占位图。
class GroupListModel final : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged FINAL)

public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        ArtistRole,
        CoverRole,
        CountRole,
        KindRole,
    };
    Q_ENUM(Roles)

    explicit GroupListModel(const QString &kind, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setGroups(QVector<GroupCard> groups);
    const QVector<GroupCard> &groups() const { return m_cards; }
    Q_INVOKABLE QVariantMap cardAt(int index) const;

signals:
    void countChanged();

private:
    QString m_kind;   // "album" / "artist"
    QVector<GroupCard> m_cards;
};

// ─────────────────────────── 聚合器 ───────────────────────────

// 每个登记目录使用独立扫描器。扫描、补充元数据或删除完成后合并更新，
// 由模型负责排序和汇总扫描状态。
class LibraryAggregator final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged FINAL)
    Q_PROPERTY(int scanningCount READ scanningCount NOTIFY scanningChanged FINAL)

public:
    explicit LibraryAggregator(QObject *parent = nullptr);

    // 绑定登记文件夹模型（LocalFolders 语义：filterType "local"）；
    // 行增删/重置 → 同步扫描器集合（folderId/name/path 角色）。
    void bindFolders(FolderModel *folderModel);

    LocalLibraryModel *allModel() const { return m_allModel; }
    GroupListModel *albumsModel() const { return m_albumsModel; }
    GroupListModel *artistsModel() const { return m_artistsModel; }
    LocalLibraryModel *likedModel() const { return m_likedModel; }

    bool scanning() const { return m_scanningCount > 0; }
    int scanningCount() const { return m_scanningCount; }

    // 全量统计（首页标题卡/chips，不受搜索影响）
    int totalCount() const { return m_allModel->rowCount(); }
    int albumCount() const { return m_albumsModel->rowCount(); }
    int artistCount() const { return m_artistsModel->rowCount(); }
    int likedCount() const { return m_likedModel->rowCount(); }

    // 首页最近播放、专辑、最近添加区块共用的项目上限。
    static constexpr int kHomeRows = 12;
    // 最近添加（按文件修改时间降序，仅在没有播放历史时展示）
    QVector<TrackRow> recentTracks() const;
    // 仅返回曲库中仍存在的本地歌曲，按历史顺序去重。首页限量，详情不限。
    QVector<TrackRow> recentlyPlayed(const PlaybackHistory *history, int limit = 0) const;

    // 搜索结果独立于歌曲和分组页，按空白分词，每个词需命中。
    static bool matchesQuery(const QString &text, const QStringList &words);
    static bool matchesQuery(const TrackRow &track, const QStringList &words);
    QVector<TrackRow> searchTracks(const QStringList &words) const;

    Q_INVOKABLE void rescanAll();
    // 按行路径找到持有它的扫描器并移入回收站（工作线程执行，进度经信号回）
    bool deleteTrack(const QString &path);

    // trackId（归一路径哈希）→ 曲库行（收藏条目回填）
    QVariantMap libraryRowByTrackId(const QString &trackId) const;

signals:
    void scanningChanged();
    void libraryChanged();          // 曲库行集换代（含收藏回填索引）
    void deleteProgress(int processed, int total);
    void deleteFinished(int removed, int failedCount);

private:
    void syncScanners();
    void syncDownloads();
    void onScannerChanged(LocalMusicScanner *scanner, int first = 0, int last = -1);
    void scheduleRebuild();
    void rebuildNow();
    void rebuildLikes();

    FolderModel *m_folders = nullptr;
    // 按目录保存扫描器及最近一次快照。
    QHash<QString, LocalMusicScanner *> m_scanners;
    QHash<QString, QVector<TrackRow>> m_rowsByFolder;

    QVector<TrackRow> m_downloads;
    QTimer m_downloadCoalescer;
    bool m_readingDownloads = false;
    bool m_refreshDownloads = false;
    QTimer m_rebuildCoalescer;
    int m_scanningCount = 0;

    LocalLibraryModel *m_allModel = nullptr;
    GroupListModel *m_albumsModel = nullptr;
    GroupListModel *m_artistsModel = nullptr;
    LocalLibraryModel *m_likedModel = nullptr;

    QHash<QString, TrackRow> m_trackIndex;   // trackId → 行
};

#endif // WANMUSIC_LOCAL_LOCALLIBRARYMODEL_H
