// SPDX-License-Identifier: Apache-2.0

// 播放队列面板可向左展开管理列。预览保存的列表时，点击曲目先加载列表，
// 收到加载完成事件后再播放暂存的行号。实际队列与预览模型彼此独立。
#ifndef WANMUSIC_SHELL_PLAYQUEUEPANEL_H
#define WANMUSIC_SHELL_PLAYQUEUEPANEL_H

#include "../controls/QWPopup.h"

#include <QHash>
#include <QList>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVariant>

class QLabel;
class QVariantAnimation;
class QScrollArea;
class QTimer;
class QWButton;
class QWListItem;
class QWidget;
class Playback;
class QueueModel;
struct QueueTrack;

class PlayQueuePanel final : public QWPopup
{
    Q_OBJECT
public:
    explicit PlayQueuePanel(QWidget *anchor, QWidget *parent = nullptr);

    // QWPopup::popup 非虚，此入口同时完成定位与滑入。
    void popup();
    void reposition() override;

    QWidget *mainPane() const { return m_mainPane; }
    QWidget *editPane() const { return m_editPane; }
    QScrollArea *queueScroll() const { return m_queueScroll; }
    QList<QWListItem *> queueRows() const { return m_rows; }      // 主列表行（现态）
    QList<QWListItem *> savedRows() const { return m_savedRows; } // 编辑面已存列表行
    QLabel *titleLabel() const { return m_title; }
    QLabel *countPill() const { return m_countPill; }
    bool editMode() const { return m_edit; }
    bool isPreviewing() const { return m_previewId >= 0; }

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    void buildUi();
    QWidget *buildMainPane();
    QWidget *buildEditPane();
    void scheduleRefresh();
    void refreshRows();
    void syncCurrentRow();
    void rebuildQueueRows();
    void bindTrack(QWListItem *row, int index, const QueueTrack &track);
    void rebuildSavedRows();
    void refreshHeader();
    void refreshTheme();
    void locateCurrent();
    void setEdit(bool on);
    void setBatchMode(bool on);
    void updateSelection();
    void restoreRowHover();
    void addLocalHeart(QWListItem *row, QWidget *zone, int index);
    void enterPreview(int playlistId, const QString &name);
    void exitPreview();
    void loadSaved(int playlistId);
    void playRowNext(int row);
    void removeRow(int row);
    void favoriteRow(const QueueTrack &track);
    // 通过收藏快照补充时长，缺失时留空。
    QString queueDurationText(int source, const QString &path) const;
    void onRowClicked(int row, const QString &path, int source);
    // 平台喜欢请求需要先将音源句柄映射为插件 ID。
    QString pluginIdOfSource(int source) const;
    QString platformLikeSource(int source) const;
    using LikeKey = QPair<QString, QString>; // 音源 ID、曲目 ID
    struct RowHeart {
        QWButton *button;
        quint64 query = 0;
        bool known = false;
    };
    void askRowLike(const LikeKey &key);
    void toggleRowLike(const LikeKey &key, bool next);
    void setRowLike(const LikeKey &key, bool liked);
    void syncLikeAccounts();
    void refreshPaneHeights();
    void slide(bool out);
    Playback *pb() const;
    QueueModel *queue() const;

    // —— 主列表 ——
    QWidget *m_mainPane = nullptr;
    QLabel *m_title = nullptr;
    QLabel *m_countPill = nullptr;
    QWButton *m_refreshBtn = nullptr;
    QWButton *m_editBtn = nullptr;
    QWButton *m_batchBtn = nullptr;
    QWButton *m_selectAllBtn = nullptr;
    QWButton *m_removeBtn = nullptr;
    QWButton *m_cancelBtn = nullptr;
    bool m_batch = false;
    QSet<int> m_selected;
    QMetaObject::Connection m_hoverLikeConnection;
    QScrollArea *m_queueScroll = nullptr;
    QWidget *m_rowsHost = nullptr;
    QList<QWListItem *> m_rows;
    // —— 编辑面 ——
    QWidget *m_editPane = nullptr;
    QWidget *m_editInner = nullptr;
    QLabel *m_editTitle = nullptr;
    QLabel *m_savedLabel = nullptr;
    QWButton *m_saveBtn = nullptr;
    QWButton *m_clearBtn = nullptr;
    QWidget *m_curListChip = nullptr;       // 「当前播放列表」chip（预览态可点）
    QScrollArea *m_savedScroll = nullptr;
    QWidget *m_savedHost = nullptr;
    QList<QWListItem *> m_savedRows;
    QLabel *m_savedEmpty = nullptr;

    QPointer<QVariantAnimation> m_slide;
    qreal m_slideProgress = 0;   // 0 = 锚点，1 = 完全滑出宿主
    QPointer<QVariantAnimation> m_editSlide;
    bool m_edit = false;
    int m_previewId = -1;
    QString m_previewName;
    int m_pendingPlayIndex = -1;
    bool m_exitSlid = false;   // 出场滑出已跑过（防 close 重入死循环）
    QTimer *m_rebuildTick = nullptr;   // 信号驱动重建的合并器（0ms 单发）
    bool m_queueDirty = true;
    bool m_savedDirty = true;
    int m_currentRow = -1;

    // 只保留本列实际存在的爱心。行被替换或账户变更时旧请求失效。
    QHash<LikeKey, RowHeart> m_hearts;
    QHash<QString, QVariantList> m_likeAccounts;
    quint64 m_likeSerial = 0;
    QHash<QString, bool> m_likeUnsupportedTold;   // unsupported 每源只提示一次
};

#endif // WANMUSIC_SHELL_PLAYQUEUEPANEL_H
