// SPDX-License-Identifier: Apache-2.0

// 播放条连接 Playback。只有封面、歌名和歌手可切换歌词页。
// 收藏夹和平台喜欢相互独立，切歌后忽略上一曲的迟到回包。
#ifndef WANMUSIC_SHELL_PLAYBARWIDGET_H
#define WANMUSIC_SHELL_PLAYBARWIDGET_H

#include <QLabel>
#include <QImage>
#include <QWidget>

class QPushButton;
class QWButton;
class QWCoverBox;
class QWProgressSlider;
class QWVolumePopup;
class QWVolumeSlider;
class PlayerOptionsPopup;
class Playback;

class PlayBarWidget final : public QWidget
{
    Q_OBJECT
public:
    explicit PlayBarWidget(QWidget *parent = nullptr);
    void setScrollEdge(const QImage &edge) { m_scrollEdge = edge; update(); }

    QWVolumePopup *volumePopup() const { return m_volumePopup; }
    PlayerOptionsPopup *optionsPopup() const { return m_optionsPopup; }
    QWButton *optionsButton() const { return m_optionsBtn; }
    class PlayQueuePanel *queuePanel() const { return m_queuePanel; }
    QWButton *queueButton() const { return m_queueBtn; }
    QWButton *desktopButton() const { return m_desktopBtn; }
#ifdef WANMUSIC_ENABLE_UI_TESTS
    class QWPopup *desktopPopupProbe() const { return m_desktopPopup; }
    class QWMenu *desktopMenuProbe() const { return m_desktopMenu; }
    QWCoverBox *coverProbe() const { return m_cover; }
#endif
    // 根据歌词页状态切换展开和收起图标。
    void setLyricPageOpen(bool open);
    void openFavoritePicker();

signals:
    void toggleLyricsRequested();
    // 歌名和歌手的搜索请求交给主窗口路由。
    void searchRequested(const QString &text);
    void openDetailRequested();

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildUi();
    void bindPlayback();
    void onTrackChanged();
    void refreshCover();
    void applySeek(qint64 ms);
    void refreshCycle();
    void refreshVolumeUi();
    void showDesktopWidgetsMenu();   // 桌面部件钮菜单（Config 双开关直连）
    QVariantMap trackMetadata() const;
    void resetHeart();
    void refreshLocalHeart();
    void toggleLike();
    void lazyQueryPlatformLike();
    void metaContextMenu(const QPoint &globalPos);

    Playback *m_pb = nullptr;
    class QWCoverBox *m_cover = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_artist = nullptr;
    QImage m_scrollEdge;
    QWButton *m_moreBtn = nullptr;
    QWButton *m_heart = nullptr;
    QWButton *m_commentBtn = nullptr;
    QString m_coverUrl;
    int m_volumeWheelRemainder = 0;
    class QWButton *m_playToggle = nullptr;
    QWButton *m_cycle = nullptr;
    QWButton *m_prev = nullptr;
    QWButton *m_next = nullptr;
    QWButton *m_optionsBtn = nullptr;
    QWButton *m_desktopBtn = nullptr;   // 桌面部件
    QWProgressSlider *m_progress = nullptr;
    QLabel *m_timeElapsed = nullptr;
    QLabel *m_timeTotal = nullptr;
    QWButton *m_volumeBtn = nullptr;
    QWVolumePopup *m_volumePopup = nullptr;
    QWVolumeSlider *m_volumeSlider = nullptr;
    QWButton *m_queueBtn = nullptr;
    QWButton *m_detailBtn = nullptr;
    PlayerOptionsPopup *m_optionsPopup = nullptr;
    class PlayQueuePanel *m_queuePanel = nullptr;
    class QWPopup *m_desktopPopup = nullptr;
    class QWMenu *m_desktopMenu = nullptr;
    class QWListItem *m_desktopLyricsRow = nullptr;
    class QWListItem *m_desktopMiniRow = nullptr;

    // 以占位值避免重复查询，按当前曲目过滤迟到回包。
    int m_heartGen = 0;
    bool m_heartQueried = false;
    bool m_heartBusy = false;
    bool m_heartOn = false;
    QString m_heartUnsupportedTipSource;   // unsupported 每源只提示一次
    bool m_pendingLike = false;
};

#endif // WANMUSIC_SHELL_PLAYBARWIDGET_H
