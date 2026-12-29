// SPDX-License-Identifier: Apache-2.0

// 在线歌曲列表支持分列和双行布局、按需加载、行内操作及歌手跳转。
#ifndef WANMUSIC_PAGES_SONGLISTVIEW_H
#define WANMUSIC_PAGES_SONGLISTVIEW_H

#include "../controls/QWLists.h"

#include <QHash>
#include <QModelIndex>
#include <QSet>
#include <QString>
#include <QVariantMap>

class OnlineListModel;
class QPainter;
class QStyleOptionViewItem;
class QTimer;

class SongListView final : public QWListView
{
    Q_OBJECT
public:
    explicit SongListView(QWidget *parent = nullptr);

    void setModel(QAbstractItemModel *model) override;

    // 目标源（like/isLiked 与云端歌单 CRUD 的透传源）；空 = 目录当前源。
    void setSourceContext(const QString &sourceId);
    QString sourceContext() const { return m_sourceId; }

    // 收藏喜欢页语义：行爱心天然实心；取消成功 → refreshRequested()。
    void setLikedMode(bool on) { m_likedMode = on; }

    // 云歌单详情语义：行右键多出「从歌单移出 / 上移 / 下移」。
    void setCloudPlaylist(const QString &playlistId) { m_cloudPlaylistId = playlistId; }
    // 行菜单追加「加入云歌单」。
    void setCloudAddEnabled(bool on) { m_cloudAdd = on; }

    // 音源浏览页使用双行布局，常规列表使用分列布局。
    void setStackedLayout(bool on) { m_stacked = on; }

    // 分集保留普通行的操作区，日期作副标题，重复的主播只在页头显示。
    enum class EpisodeLayout { Off, TitleOnly, WithArtist };
    void setEpisodeLayout(EpisodeLayout layout);

    void setPageSize(int n) { m_pageSize = n; }
    void setHasMore(bool on) { m_hasMore = on; }

    void scrollToTop();

    // delegate 复用的整行取值。
    QVariantMap rowAt(const QModelIndex &idx) const;

    QModelIndex hoveredIndex() const { return m_hover; }

signals:
    void playRequested(const QVariantMap &row);
    // 行号用于回查当前歌手链接所属的曲目数据。
    void artistClicked(const QString &name, int row);
    // 触底翻页落点。
    void loadMore();
    // liked 模式下取消喜欢成功（页面重拉列表）。
    void refreshRequested();
    // 云歌单详情：行菜单「上移/下移」(from → to)。
    void cloudMoveRequested(int from, int to);
    // 歌手和专辑详情入口按音源能力启用。
    void artistActivated(const QString &id, const QString &name);
    void albumActivated(const QString &albumId, const QString &album);

protected:
    bool viewportEvent(QEvent *event) override;
    void showEvent(QShowEvent *e) override;
    void leaveEvent(QEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

    // delegate 调用的行绘制。
    void paintRow(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &idx) const;
    friend class SongListDelegate;

private:
    enum Zone { None, Artist, Album, Star, Heart, More, Add, Play, Badge };
    struct RowLayout;

    struct RowHit
    {
        QModelIndex index;
        Zone zone = None;
        QString name;
        QString id;
    };

    int rowHeight() const { return m_stacked ? 54 : 60; }
    void updateHover(const QPoint &vpPos);
    void clearHover();
    void refreshHover();
    RowHit hitTest(const QPoint &vpPos) const;
    void openRowMenu(const QModelIndex &idx, const QPoint &globalPos);
    void toggleHeart(const QVariantMap &row);
    void enqueueRow(const QVariantMap &row);
    void lazyQueryHeart(const QString &trackId);
    void onAtEnd(bool atEnd);
    void maybeShowRowTip();

    QHash<QString, QByteArray> m_roles;   // 列名 → role id（模型角色表缓存）
    OnlineListModel *m_online = nullptr;  // OnlineListModel（get() 整行取值）
    QString m_sourceId;
    QString m_cloudPlaylistId;
    bool m_cloudAdd = false;
    bool m_likedMode = false;
    bool m_stacked = false;           // true 为双行布局，false 为分列布局
    EpisodeLayout m_episodeLayout = EpisodeLayout::Off;
    bool m_hasMore = true;
    bool m_loadMoreArmed = true;
    int m_pageSize = 20;

    QPoint m_pointerGlobal;
    bool m_tracking = false;
    QModelIndex m_hover;
    Zone m_hoverZone = None;
    QTimer *m_tipTimer = nullptr;

    // trackId 对应 0 未赞、1 已赞、-2 查询中。缺失表示未知。
    QHash<QString, int> m_heart;
    QSet<QString> m_heartBusy;
    QString m_unsupportedTipSource;   // unsupported 每源只提示一次
};

#endif // WANMUSIC_PAGES_SONGLISTVIEW_H
