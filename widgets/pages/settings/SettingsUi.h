// SPDX-License-Identifier: Apache-2.0

// 设置页公用布局与双向绑定助手。写入 Config 后经 IPC 同步，
// 回显 optionChanged 时使用 QSignalBlocker 阻止循环更新。
#ifndef WANMUSIC_PAGES_SETTINGS_SETTINGSUI_H
#define WANMUSIC_PAGES_SETTINGS_SETTINGSUI_H

#include "../../controls/QWTheme.h"

#include <QFrame>
#include <QLabel>
#include <functional>

class QAbstractButton;
class QComboBox;
class QSlider;
class QVBoxLayout;

namespace SettingsUi
{
QLabel *heading(const QString &text, QWidget *parent = nullptr);
// 页面大标题（QSS QLabel#pageTitle 段）
QLabel *pageTitle(const QString &text, QWidget *parent = nullptr);

// 创建时应用主题颜色，主题切换时重新设置样式表。
QLabel *themedLabel(const QString &text, QWTheme::Role role,
                    const QString &extraStyle, QWidget *parent = nullptr);
// 已有 QLabel 的主题色绑定（styleTemplate 形如 "color: %1; font-size: 12px;"，
// %1 = 主题色名）；立即应用一次并在主题切换时重写。
void bindThemeStyle(QLabel *l, QWTheme::Role role, const QString &styleTemplate);

// 分组卡容器（ChipBg 垫 + Line 描边自绘圆角，零 QSS 依赖）
class Card : public QWidget
{
    Q_OBJECT
public:
    explicit Card(QWidget *parent = nullptr);
    QVBoxLayout *body() const { return m_body; }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QVBoxLayout *m_body = nullptr;
};

// 设置行根据说明文字换行调整高度，右侧控件始终垂直居中。
class Row : public QWidget
{
    Q_OBJECT
public:
    Row(const QString &label, const QString &tip, QWidget *right,
        QWidget *parent = nullptr);
    // 末行关掉分隔线
    void setNoLine(bool on) { m_noLine = on; }
    // 动态 tip（如档位说明随选择变化）
    void setTip(const QString &tip);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QString m_label;
    QString m_tip;
    QLabel *m_tipLabel = nullptr;
    bool m_noLine = false;
};

// 行工厂：建行并追加到卡（last=true 关掉末行分隔线）
void addRow(Card *card, const QString &label, const QString &tip, QWidget *right,
            bool last = false);

// —— Config 双向绑定助手（key = Config optionChanged 广播键）——
void bindSwitch(QAbstractButton *sw, const char *key,
                std::function<bool()> read, std::function<void(bool)> write);
void bindCombo(QComboBox *cb, const char *key,
               std::function<int()> readIndex, std::function<void(int)> writeIndex);
void bindSlider(QSlider *slider, const char *key,
                std::function<int()> read, std::function<void(int)> write);

} // namespace SettingsUi

#endif // WANMUSIC_PAGES_SETTINGS_SETTINGSUI_H
