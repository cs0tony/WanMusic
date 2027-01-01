// SPDX-License-Identifier: Apache-2.0

// QWMenu 将列表行与分隔线组合为菜单。方向键及 Home/End 移动高亮，
// Enter/Return 选中，Esc 由外层弹窗处理。
#ifndef WANMUSIC_CONTROLS_QWMENU_H
#define WANMUSIC_CONTROLS_QWMENU_H

#include <QWidget>

class QWListItem;
class QWPopup;

class QWMenu : public QWidget
{
    Q_OBJECT
public:
    enum class Variant { Default, DropDown };
    explicit QWMenu(QWidget *parent = nullptr, Variant variant = Variant::Default);

    static QWMenu *createDropDown(QWPopup *popup);

    // 追加条目（返回行可继续注入副文本/图标/尾注/操作钮；所有权归菜单）
    QWListItem *addItem(const QString &title, const QString &subtitle = QString());
    QWListItem *item(int row) const;
    int count() const { return m_rows.size(); }
    void addSeparator();
    void clear();

    void setCurrentRow(int row);   // -1 = 无高亮
    int currentRow() const { return m_current; }

    // 气泡内容宽下限（QWComboBox 弹层 = 闭合态同宽）
    void setMinimumContentWidth(int w);
    int minimumContentWidth() const { return m_minWidth; }

    // 一次性长菜单在所有选项添加完后限制高度。
    void limitHeight(int height);
    QSize sizeHint() const override;

signals:
    void rowSelected(int row);          // 点击 / Enter 选中
    void currentRowChanged(int row);    // 高亮移动（含点击移动）

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    const Variant m_variant;
    QList<QWListItem *> m_rows;
    int m_current = -1;
    int m_minWidth = 0;
};

#endif // WANMUSIC_CONTROLS_QWMENU_H
