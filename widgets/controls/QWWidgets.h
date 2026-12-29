// SPDX-License-Identifier: Apache-2.0

// 基础输入控件和按钮。
#ifndef WANMUSIC_CONTROLS_QWWIDGETS_H
#define WANMUSIC_CONTROLS_QWWIDGETS_H

#include "QWTheme.h"

#include <QColor>
#include <QComboBox>
#include <QLineEdit>
#include <QPixmap>
#include <QPushButton>
#include <QTabBar>
#include <QTimer>

// 胶囊主钮 / 幽灵钮 / 图标钮：variant 属性 + QSS 选中样式
class QWButton : public QPushButton
{
    Q_OBJECT
public:
    enum class Variant { Primary, Ghost, Icon };
    explicit QWButton(Variant variant, const QString &text, QWidget *parent = nullptr);

    void setVariant(Variant variant);
    // 主次动作默认按实际高度绘制胶囊。图标按钮显式启用后呈圆形。
    void setPill(bool on = true);
    bool isPill() const { return m_pill; }
    // 危险操作使用 Ghost 按钮并由主题提供警示色。
    void setDanger(bool on);
    bool isDanger() const { return m_danger; }
    // 图标钮便捷工厂：Lucide 图标名 + tooltip（字形自绘，颜色随主题 token）
    static QWButton *icon(const QString &lucideName, const QString &toolTip,
                          QWidget *parent = nullptr);
    // 运行时换图标（如 播放/暂停、音量/静音）
    void setIconName(const QString &lucideName);
    // 仅播放、暂停、上一首和下一首支持填实 Lucide 轮廓。
    void setSolidPlaybackGlyph(bool solid);
    static QWButton *primary(const QString &text, QWidget *parent = nullptr);
    static QWButton *ghost(const QString &text, QWidget *parent = nullptr);

protected:
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void applyVariant();
    void drawGlyph(QPainter &p);
    QColor glyphInk() const;

    Variant m_variant;
    bool m_danger = false;
    bool m_solidPlaybackGlyph = false;
    bool m_pill;
    // 图标通过专用字体绘制，避免样式表重置字体族。
    QString m_iconName;
};

// 单行输入（raised 面 + 聚焦描边）：clearEnabled 默认开（有字显叉叉语义）
class QWLineEdit : public QLineEdit
{
    Q_OBJECT
public:
    explicit QWLineEdit(QWidget *parent = nullptr);
};

// 搜索框。回车提交已确认的文本，Esc 清空搜索。
class QWSearchInput : public QLineEdit
{
    Q_OBJECT
public:
    explicit QWSearchInput(QWidget *parent = nullptr);
    bool composing() const { return m_composing; }
    void setHasResults(bool hasResults);
    // Clearing the search is explicit. Deleting the last character only edits the draft.
    void clear();

signals:
    void submitted(const QString &text);
    void clearRequested();

protected:
    void inputMethodEvent(QInputMethodEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QAbstractButton *m_clear = nullptr;
    bool m_hasResults = false;
    bool m_composing = false;
    qreal iconInkWidth() const;   // search 字形 ink 宽（文字起点 = ink 右缘 + 间隙）
};

// 下拉框自行绘制闭合状态，由 QWPopup 承载菜单。
class QWComboBox : public QComboBox
{
    Q_OBJECT
public:
    explicit QWComboBox(QWidget *parent = nullptr);
    ~QWComboBox() override;
    void addItem_(const QString &label, const QVariant &data);
    QString currentData_() const;
    bool selectData(const QVariant &data);
    void showPopup() override;
    void hidePopup() override;
    // 菜单由 QWPopup 承载，不能通过原生 view() 的可见性判断开合。
    bool isPopupOpen() const;
    QWidget *popupWindow() const;

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private:
    void rebuildMenu();

    bool m_hovered = false;
    class QWPopup *m_popup = nullptr;
    class QWMenu *m_menu = nullptr;     // 弹层条目容器
};

// 胶囊段选 Tab（文档模式 + QSS 段样式）
class QWTabBar : public QTabBar
{
    Q_OBJECT
public:
    explicit QWTabBar(QWidget *parent = nullptr);
    int addTab_(const QString &label);

protected:
    void paintEvent(QPaintEvent *event) override;
};

// 可勾选开关，状态变化时滑块平滑移动。
class QWSwitch : public QAbstractButton
{
    Q_OBJECT
public:
    explicit QWSwitch(QWidget *parent = nullptr);

    QSize sizeHint() const override { return { 44, 24 }; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    qreal m_pos = 0;   // 0..1 滑块位置（paintEvent 步进收敛）
    bool m_hovered = false;
};

// 胶囊按钮支持选中态、图标和自定义底色。
class QWChipButton : public QAbstractButton
{
    Q_OBJECT
public:
    explicit QWChipButton(const QString &text, QWidget *parent = nullptr);

    void setIconName(const QString &lucideName);   // 前置字形（空串=无）
    // 常态底垫（默认无底仅描边；统计 chip 用 ChipBg）
    void setBaseBackground(QWTheme::Role role);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QString m_iconName;
    bool m_hovered = false;
    bool m_hasBaseBg = false;
    QWTheme::Role m_baseBg = QWTheme::Role::ChipBg;
};

#endif // WANMUSIC_CONTROLS_QWWIDGETS_H
