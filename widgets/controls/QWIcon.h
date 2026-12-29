// SPDX-License-Identifier: Apache-2.0

// 图标使用 lucide.ttf。resources/icons/lucide-mapping.json 维护名称与码点，
// tools/fetch-lucide-font.py 校验 C++ 映射表。字体族名由 QFontDatabase 提供。
// 布局内使用 QWIconWidget，原生图标槽使用 glyphIcon。委托自绘时应显式
// 设置 fontFamily()，避免文字字体渲染私有区码点。
#ifndef WANMUSIC_CONTROLS_QWICON_H
#define WANMUSIC_CONTROLS_QWICON_H

#include "QWTheme.h"

#include <QColor>
#include <QIcon>
#include <QPainterPath>
#include <QString>
#include <QWidget>

namespace QWIcon
{
// 幂等注册资源字体。
void ensureLoaded();
// 图标字体 family（字体内嵌 family 名）
QString fontFamily();
// 名 → 字形字符串（未知名返回空串并留 qWarning）
QString glyph(const QString &name);

// 播放控制图标的实心字形。以字框中心为原点、1 em 为单位，其他图标返回空路径。
QPainterPath solidPlaybackGlyph(const QString &name);

// 返回适配设备像素比的位图图标。排序箭头可通过 rotate180 翻转。
QIcon glyphIcon(const QString &name, const QColor &color, int size,
                bool rotate180 = false);
// 纯色播放三角形，供混排文字的播放按钮使用（lucide 的 play 仅提供轮廓）。
QIcon filledPlayIcon(const QColor &color, int size = 16);
QIcon iconPixmap(const QString &name, const QColor &color, int pixelSize = 16);

} // namespace QWIcon

//
//   - setIconName/setIconSize/setRole：token 墨色，主题切换自动重绘；
//   - setBadge：可选圆角底垫——drawRoundedFrame 填充法
//     AA 圆角面 + 居中字形，页面层不再手写 QSS border-radius 图标盒；
//   - sizeHint = 字形方盒（badge 时加内边距），布局可直接放。
class QWIconWidget final : public QWidget
{
    Q_OBJECT
public:
    explicit QWIconWidget(const QString &lucideName = QString(),
                          QWidget *parent = nullptr);

    void setIconName(const QString &lucideName);
    QString iconName() const { return m_name; }
    void setIconSize(int px);                // 字形像素高（默认 16）
    void setRole(QWTheme::Role role);        // 字形墨色 token（默认 Ink2）
    // 底垫：ChipBg 圆角面 + 居中字形；radius ≤ 半边自动钳制
    void setBadge(QWTheme::Role bgRole, qreal radius);
    void clearBadge();
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QString m_name;
    int m_px = 16;
    QWTheme::Role m_role = QWTheme::Role::Ink2;
    bool m_badge = false;
    QWTheme::Role m_badgeRole = QWTheme::Role::ChipBg;
    qreal m_badgeRadius = 10.0;
};

#endif // WANMUSIC_CONTROLS_QWICON_H
