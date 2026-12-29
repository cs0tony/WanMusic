// SPDX-License-Identifier: Apache-2.0

// 本地曲目行和专辑卡片使用虚拟列表委托绘制。
#ifndef WANMUSIC_LOCAL_TRACKVIEWS_H
#define WANMUSIC_LOCAL_TRACKVIEWS_H

class QAbstractButton;

#include <QListView>
#include <QStyledItemDelegate>
#include <QWidget>

#include "LocalLibraryModel.h"
#include "QWLists.h"

class QLabel;
// ─────────────────────────────── TrackTableView ───────────────────────────────

class TrackTableView final : public QWListView
{
    Q_OBJECT
public:
    explicit TrackTableView(QWidget *parent = nullptr);

    int hoverIndex() const { return m_hoverIndex; }
    int hoverAction() const { return m_hoverAction; }

    // 悬停动作区命中（委托与视图共享同一套几何）
    static constexpr int kRowHeight = 56;
    static QRect columnRect(int column, const QRect &rowRect);
    static QRect actionRect(int action, const QRect &rowRect);

signals:
    void playRequested(const TrackRow &row);
    void contextRequested(const TrackRow &row, const QPoint &globalPos);
    void starClicked(const TrackRow &row);
    void enqueueClicked(const TrackRow &row);
    void folderClicked(const TrackRow &row);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    TrackRow rowAtPos(const QPoint &pos, int *actionOut = nullptr) const;
    void refreshHover(const QPoint &pos);

    int m_hoverIndex = -1;
    int m_hoverAction = -1;
};

// ─────────────────────────────── TrackTableWidget ───────────────────────────────

// 表头 + 行列表组合：表头列点击排序（LocalLibraryModel 内建 sort），
// 箭头指示当前排序列/方向。headerLabels = {标题, 歌手, 专辑, 时长}。
class TrackTableWidget final : public QWidget
{
    Q_OBJECT
public:
    explicit TrackTableWidget(QWidget *parent = nullptr);

    TrackTableView *view() const { return m_view; }
    void setModel(QAbstractItemModel *model);   // 接 sortChanged 刷新箭头
    void setSortable(bool on);
    void setEmptyState(QWEmptyState *empty) { m_view->setEmptyState(empty); }
    void refreshHeaderMarks();

signals:
    void playRequested(const TrackRow &row);
    void contextRequested(const TrackRow &row, const QPoint &globalPos);
    void starClicked(const TrackRow &row);
    void enqueueClicked(const TrackRow &row);
    void folderClicked(const TrackRow &row);

private:
    void paintEvent(QPaintEvent *) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    TrackTableView *m_view = nullptr;
    QWidget *m_header = nullptr;
    QList<QAbstractButton *> m_headerCells;
};

// ─────────────────────────────── CardGridView ───────────────────────────────

// 专辑/歌手聚合卡 delegate（circle=false 专辑方卡 / true 歌手圆卡）
QStyledItemDelegate *makeGroupCardDelegate(bool circle);

// 专辑/歌手聚合卡网格：IconMode + 纯 paint delegate，自适应列宽
//（resize 重算 gridSize，虚拟化不因卡尺寸失效）。
class CardGridView final : public QListView
{
    Q_OBJECT
public:
    explicit CardGridView(QWidget *parent = nullptr);

    void setEmptyState(QWEmptyState *empty);
    // 兜底重排：QStackedLayout 只几何化当前页（隐藏页停在默认 100x30），
    // 切页/首显后需主动触发（showEvent 兜底 + 容器 showView 直调）
    void refreshLayout();

protected:
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

signals:
    void cardActivated(const QVariantMap &card);

private:
    void recomputeGrid();
    QWEmptyState *m_empty = nullptr;
};

// TrackRow ↔ 行上下文 map（右键菜单/收藏选择器入参形状）
QVariantMap TrackRowToMap(const TrackRow &row);
void toggleTrackLike(const QVariantMap &row);
QVector<QVariantMap> TrackRowsToMaps(const QVector<TrackRow> &rows);

#endif // WANMUSIC_LOCAL_TRACKVIEWS_H
