// SPDX-License-Identifier: Apache-2.0

// 列表按像素滚动，等高行启用尺寸缓存。委托按需绘制可见行，
// 长列表分批布局，数据模型负责响应 atEndChanged 并加载下一页。
#ifndef WANMUSIC_CONTROLS_QWLISTS_H
#define WANMUSIC_CONTROLS_QWLISTS_H

#include <QListView>
#include <QListWidget>

class QWEmptyState;

// 通用列表：细滚动条 + 原生滚轮步进 + 空态占位 + 触底信号
class QWListView : public QListView
{
    Q_OBJECT
public:
    explicit QWListView(QWidget *parent = nullptr);

    // 空态占位（模型空时自动覆盖显示）；所有权归视图
    void setEmptyState(QWEmptyState *empty);
    void setPageMargins();

    void setModel(QAbstractItemModel *model) override;

signals:
    void atEndChanged(bool atEnd);   // 滚动触底（翻页落点，模型层接）

protected:
    bool viewportEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void refreshEmpty();

    QWEmptyState *m_empty = nullptr;
};

// 导航列表用 iconNav 控制文字缩进，图标由委托按主题绘制。
class QWNavList : public QListWidget
{
    Q_OBJECT
public:
    // 行图标名存储槽（委托按此键控经 QWIcon 映射表取字形；ShellWindow 动态
    // 行标题沿用 UserRole+1，互不相扰）
    static constexpr int NavIconRole = Qt::UserRole + 2;
    explicit QWNavList(QWidget *parent = nullptr, int sideMargin = 0);
    // 追加条目（userData = 页 id；iconName 非空 = 该行带 lucide 语义图标）
    void addNav(const QString &label, const QVariant &userData,
                const QString &iconName = QString());
    // 按 userData 选中（不发 currentRowChanged，防回环）
    bool selectNav(const QVariant &userData);
    // 主导航图标默认 17px，设置分区使用 15px。
    void setNavIconSize(int px);
    int navIconSize() const { return m_iconPx; }

private:
    int m_iconPx = 17;
};

#endif // WANMUSIC_CONTROLS_QWLISTS_H
