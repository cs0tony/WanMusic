// SPDX-License-Identifier: Apache-2.0

// 收藏页按当前收藏夹过滤。默认夹不可删除，删除自建夹后曲目回到默认夹。
#ifndef WANMUSIC_LOCAL_FAVORITESPAGE_H
#define WANMUSIC_LOCAL_FAVORITESPAGE_H

#include <QPushButton>
#include <QVariantMap>
#include <QWidget>

#include "../controls/QWWidgets.h"

class QLabel;
class QPushButton;
class QWEmptyState;
class QWListItem;
class QScrollArea;
class QVBoxLayout;

// 收藏夹按钮支持选中和右键管理菜单。
class FolderChip final : public QWChipButton
{
    Q_OBJECT
public:
    FolderChip(const QVariantMap &folder, QWidget *parent = nullptr);

signals:
    void manageRequested(const QVariantMap &folder, const QPoint &globalPos);

protected:
    void contextMenuEvent(QContextMenuEvent *event) override;
    // 默认夹受保护：无右键管理动作
    bool event(QEvent *event) override;

private:
    QVariantMap m_folder;
};

// 收藏行的内容由 QWListItem 绘制，外层处理右滑移除。
class SwipeRowWidget final : public QWidget
{
    Q_OBJECT
    Q_PROPERTY(qreal dragX READ dragX WRITE setDragX)
public:
    SwipeRowWidget(const QVariantMap &row, int index, QWidget *parent = nullptr);

    qreal dragX() const { return m_dragX; }
    void setDragX(qreal x);
    QWListItem *item() const { return m_item; }

signals:
    void playRequested(const QVariantMap &row);
    void nextRequested(const QVariantMap &row);
    void enqueueRequested(const QVariantMap &row);
    void removeRequested(const QVariantMap &row);
    void contextRequested(const QVariantMap &row, const QPoint &globalPos);

protected:
    void paintEvent(QPaintEvent *event) override;   // 右滑揭示层（行本体外区域）
    bool eventFilter(QObject *watched, QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QString sourceBadge() const;   // 本地 / 音源名（源卸载退回原始 id）
    void applyRowToItem();

    QVariantMap m_row;
    QWListItem *m_item = nullptr;
    qreal m_dragX = 0;
    int m_pressX = 0;
    qreal m_dragStart = 0;
    bool m_moved = false;
    bool m_dragging = false;
};

// 收藏页本体
class FavoritesPage final : public QWidget
{
    Q_OBJECT
public:
    explicit FavoritesPage(QWidget *parent = nullptr);

    // 驱动/路由钩子
    QString currentFolderId() const { return m_currentFolderId; }
    void openFolder(const QString &folderId);
    void createFolderNamed(const QString &name);      // 驱动入口（同 UI 建夹路径）
    void renameCurrentFolder(const QString &name);
    QList<SwipeRowWidget *> favoriteRows() const;

signals:
    void folderCountChanged(int folders, int songsInCurrent);

private:
    void buildUi();
    bool eventFilter(QObject *watched, QEvent *event) override;
    void rebuildChips();
    void rebuildRows();
    void playRow(const QVariantMap &row);
    void enqueueRow(const QVariantMap &row, bool next);
    void removeRow(const QVariantMap &row);
    QString sourceBadge(const QVariantMap &row) const;
    QString currentFolderName() const;
    void refreshHeader();

    QString m_currentFolderId;
    QLabel *m_subTitle = nullptr;
    QPushButton *m_newFolderBtn = nullptr;
    QPushButton *m_clearBtn = nullptr;
    QWidget *m_chipHost = nullptr;
    QWidget *m_rowsHost = nullptr;
    QScrollArea *m_scroll = nullptr;
    QWEmptyState *m_empty = nullptr;
    QVBoxLayout *m_rowsLayout = nullptr;
};

#endif // WANMUSIC_LOCAL_FAVORITESPAGE_H
