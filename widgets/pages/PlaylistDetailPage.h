// SPDX-License-Identifier: Apache-2.0

// 歌单和节目详情页共用页头及服务持有的 playlistSong 曲目模型。
#ifndef WANMUSIC_PAGES_PLAYLISTDETAILPAGE_H
#define WANMUSIC_PAGES_PLAYLISTDETAILPAGE_H

#include "Browse.h"

#include "CachedPage.h"

class QLabel;
class QWCoverBox;
class QScrollArea;
class OnlineListModel;
class SongListView;
class QWButton;
class QWChipButton;

class PlaylistDetailPage final : public CachedPage
{
    Q_OBJECT
public:
    explicit PlaylistDetailPage(QWidget *parent = nullptr);

    enum Mode { Playlist, Artist, Rank, BrowseDetail };

    void openPlaylist(const QString &id, const QString &title, const QString &cover,
                      bool mine, bool saved);
    void openArtist(const QString &id, const QString &title, const QString &cover);
    void openRank(const QString &id, const QString &title, const QString &cover);
    void openBrowseDetail(const QString &kind, const QString &id, const QString &title,
                          const QString &cover);
    // 重开当前详情（云歌单 CRUD 后刷新）。
    void reload();
    // 清空（换源 resetOnlineView 用）。
    void reset();

signals:
    // 歌手链接交给主窗口路由。
    void artistOpenRequested(const QString &artistId, const QString &name);   // id 可空=转搜索
    // 云歌单管理入口（改名/删除完成后的刷新由本页自理）。
    void countChanged(int songs);

private:
    QWidget *setupHeader();
    bool isShow() const { return m_mode == BrowseDetail && m_kind == "show"; }
    void loadShow(PageCache::Mode mode);
    void maybeMoreEpisodes();
    void updateCount();
    void rebuildHeader(const QString &title, const QString &cover, const QString &meta,
                       const QString &description);
    void fetchPage(int page);
    void wireList();
    void clearModel();
    void moveTrack(int from, int to);
    void refreshFavoriteState();

    Mode m_mode = Playlist;
    QString m_kind;      // BrowseDetail: playlist/album/artist/show
    QString m_kindLabel; // 页头类别
    QString m_id;
    QString m_title;
    QString m_cover;
    QString m_sourceId;
    bool m_mine = false;
    bool m_saved = false;
    int m_page = 1;
    bool m_hasMore = true;
    quint64 m_showFirstPage = 0;
    QScrollArea *m_scroll = nullptr;
    QWButton *m_retry = nullptr;

    QWCoverBox *m_coverLabel = nullptr;
    QLabel *m_eyebrowLabel = nullptr;     // 歌单类型标签
    QLabel *m_titleLabel = nullptr;
    QLabel *m_metaLabel = nullptr;
    class Description;
    Description *m_descLabel = nullptr;
    QStringList m_episodeArtists;  // 至多两个名字，第二个表示需要恢复歌手列
    QWButton *m_playAllBtn = nullptr;
    QWButton *m_enqueueBtn = nullptr;
    QWChipButton *m_favBtn = nullptr;
    QVariantList m_missingSongs;
    QWButton *m_renameBtn = nullptr;
    QWButton *m_deleteBtn = nullptr;
    OnlineListModel *m_model = nullptr;
    OnlineListModel *m_libraryModel = nullptr;   // 服务共享的 playlistSong 模型
    OnlineListModel *m_showModel = nullptr;      // 不接收旧歌单迟到的分页结果
    SongListView *m_list = nullptr;
    QWidget *m_empty = nullptr;
};

#endif // WANMUSIC_PAGES_PLAYLISTDETAILPAGE_H
