// SPDX-License-Identifier: Apache-2.0

// 本地库聚合目录、歌曲、专辑、歌手、喜欢和歌单视图。
// Esc 优先退出专辑、歌手、播放记录或歌单详情，再返回上一页。
#ifndef WANMUSIC_LOCAL_LOCALLIBRARYPAGES_H
#define WANMUSIC_LOCAL_LOCALLIBRARYPAGES_H

#include <QWidget>
#include <QPointer>
#include <QVariantMap>
#include <QVector>

#include "LocalLibraryModel.h"
#include "TrackViews.h"

class QStackedWidget;
class QLabel;
class QPushButton;
class QWButton;
class QVBoxLayout;
class QHBoxLayout;
class QWEmptyState;
class FolderModel;
class SongModel;
class DailyFeatureCard;
class LocalHomeCards;
class QWIconWidget;
namespace LocalDialogs { class TrashProgressDialog; }

// 六视图 + 详情层容器（页面注册表里的本地域页面本体）
class LocalLibraryContainer final : public QWidget
{
    Q_OBJECT
public:
    explicit LocalLibraryContainer(QWidget *parent = nullptr);

    void search(const QString &query, const QString &kind);
    QStringList searchSuggestions(const QString &query) const;
    static constexpr int SearchView = 9;
    static constexpr int FolderView = 8; // Stack slots 6 and 7 are detail pages.
    QString detailKind() const { return m_detailKind; }
    QString detailKey() const { return m_detailKey; }
    QString detailName() const { return m_detailName; }
    void restoreDetail(const QString &kind, const QString &key, const QString &name);
    bool isDetailOpen() const { return !m_detailKind.isEmpty(); }
    // Esc 分层协议：详情开着 → 关详情返回 true（消耗 Esc），否则 false
    bool handleBack();
    // currentView 保留详情的来源页，详情自身通过 kind/key 标识。
    void showView(int index);
    int currentView() const;
    bool isScanning() const { return m_agg->scanning(); }

    LibraryAggregator *aggregator() const { return m_agg; }
    int registeredFolderCount() const;
    // 驱动夹具登记（幂等：按路径去重；file:// URL 形式与 FolderDialog 同构）
    void registerFolders(const QStringList &dirs);
    void openGroupDetail(const QString &kind, const QString &name);
    void playFirstFiltered();
    // 驱动夹具：建「司机测试歌单」并导入前 3 首曲库行（一次性）；
    // 随后可 openPlaylistFixtureDetail 打开详情
    void preparePlaylistFixture();
    void openPlaylistFixtureDetail();
    QVector<TrackRow> currentDetailRows() const { return m_detailRows; }

signals:
    // Home links are routed by ShellWindow so they share its back/forward history.
    void homeViewRequested(int index);
    void searchKindRequested(const QString &kind);
    void viewChanged(int index);
    void detailOpening();
    void scanningChanged(bool scanning);
    void detailChanged(bool open);
    void statsChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildPages();
    QWidget *buildHomePage();
    QWidget *buildFoldersPage();
    QWidget *buildSongsPage();
    TrackTableWidget *makeLibraryTable(QWidget *parent, LocalLibraryModel *model);
    class SearchResults;
    SearchResults *m_searchResults = nullptr;
    QWidget *buildGridPage(bool artist);
    QWidget *buildLikedPage();
    QWidget *buildPlaylistsPage();
    QWidget *buildGroupDetailPage();
    QWidget *buildPlaylistDetailPage();

    // 页头包括图标、标题和条目数。
    QWidget *makePageHeader(const QString &lucideName, const QString &title,
                            QLabel **subtitleOut, QWidget *parent);

    // 首页动态块
    void refreshHome();
    void refreshHomeStats();
    void refreshRecentlyPlayed();
    void loadPlaylistPreviews();
    void refreshHomePlaylists();
    void rebuildFolderRows();
    void addFolderFromDialog();
    LocalDialogs::TrashProgressDialog *openTrashProgress();

    // 歌单列表
    void rebuildPlaylistRows();

    // 详情导航
    void openDetail(const QString &kind, const QString &key, const QString &name);
    void openPlaylistDetail(int folderId, const QString &name);
    void closeDetail();
    void rebuildDetailRows();
    void rebuildPlaylistSongs();

    // 播放/收藏/文件动作（行上下文共用）
    QString coverForPath(const QString &path) const;
    void playLocal(const QString &path, const QString &title, const QString &artist);
    void enqueueLocal(const QString &path, const QString &title, const QString &artist);
    void playNextLocal(const QString &path, const QString &title, const QString &artist);
    void playRows(const QVector<QVariantMap> &rows, bool play);
    void favoriteRow(const QVariantMap &row);
    void openSongFolder(const QString &path);
    void showRowMenu(const QVariantMap &row, const QString &context,
                     const QPoint &globalPos);
    void trackMenuAction(int choice, const QVariantMap &row, const QString &context);
    void deleteFromScanner(const QVariantMap &row);

    QStackedWidget *m_stack = nullptr;
    LibraryAggregator *m_agg = nullptr;
    FolderModel *m_localFolders = nullptr;   // filter "local"（登记文件夹）
    FolderModel *m_myFolders = nullptr;      // filter "my"（我的歌单）
    SongModel *m_songs = nullptr;            // 歌单详情歌曲（SQL 搜索同模型）

    // 首页动态控件
    QWEmptyState *m_homeEmpty = nullptr;
    QLabel *m_homeTitle = nullptr;
    DailyFeatureCard *m_homeHero = nullptr;
    QVariantList m_recentlyPlayed;
    QHBoxLayout *m_homeChips = nullptr;
    LocalHomeCards *m_homeAlbums = nullptr;
    LocalHomeCards *m_homePlaylists = nullptr;
    struct PlaylistPreview {
        int count = 0;
        QString path;
        QString cover;
    };
    QHash<int, PlaylistPreview> m_playlistPreviews;
    quint64 m_previewGeneration = 0;
    QWidget *m_addedSection = nullptr;
    TrackTableWidget *m_addedTable = nullptr;
    LocalLibraryModel *m_addedModel = nullptr;

    QVBoxLayout *m_folderRowsLayout = nullptr;
    QLabel *m_foldersSubtitle = nullptr;
    QWButton *m_rescan = nullptr;

    // 各视图头/副标题
    QLabel *m_songsSubtitle = nullptr;
    QLabel *m_albumsSubtitle = nullptr;
    QLabel *m_artistsSubtitle = nullptr;
    QLabel *m_likedSubtitle = nullptr;
    QLabel *m_playlistsSubtitle = nullptr;
    TrackTableWidget *m_songsTable = nullptr;
    CardGridView *m_albumsGrid = nullptr;
    CardGridView *m_artistsGrid = nullptr;
    TrackTableWidget *m_likedTable = nullptr;
    QVBoxLayout *m_playlistRowsLayout = nullptr;
    QWidget *m_playlistsEmpty = nullptr;

    // 详情层
    QWidget *m_groupDetailPage = nullptr;
    QLabel *m_groupDetailTitle = nullptr;
    QWIconWidget *m_groupDetailIcon = nullptr;
    QLabel *m_groupDetailSubtitle = nullptr;
    TrackTableWidget *m_groupDetailTable = nullptr;
    QWidget *m_playlistDetailPage = nullptr;
    QLabel *m_playlistDetailTitle = nullptr;
    QLabel *m_playlistDetailSubtitle = nullptr;
    TrackTableWidget *m_playlistDetailTable = nullptr;
    QWButton *m_importBtn = nullptr;
    QWEmptyState *m_playlistSongsEmpty = nullptr;

    QString m_detailKind;   // "" 无 / "album" / "artist" / "recent" / "playlist"
    QString m_detailKey;
    QString m_detailName;
    LocalLibraryModel *m_detailModel = nullptr;
    QVector<TrackRow> m_detailRows;
    bool m_playlistSearching = false;
    int m_currentView = 0;
    QPointer<LocalDialogs::TrashProgressDialog> m_trashProgress;
    bool m_playlistFixtureDone = false;
};

#endif // WANMUSIC_LOCAL_LOCALLIBRARYPAGES_H
