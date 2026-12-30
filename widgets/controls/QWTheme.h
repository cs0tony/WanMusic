// SPDX-License-Identifier: Apache-2.0

// 全局主题管理颜色、调色板和样式表。自绘控件订阅 changed 信号更新。
#ifndef WANMUSIC_CONTROLS_QWTHEME_H
#define WANMUSIC_CONTROLS_QWTHEME_H

#include <QColor>
#include <QObject>
#include <QPainter>
#include <QString>

class QWidget;

class QWTheme final : public QObject
{
    Q_OBJECT
public:
    // 语义色角色：控件自绘只允许用这些角色取色
    enum class Role {
        WindowBg,     // --app-bg 主窗口/页面底
        SideBg,       // --app-side 侧栏/播放条底
        Ink,          // --ink 主文字
        Ink2,         // --ink-2 次级文字
        Line,         // --app-line 描边
        Hover,        // --hover 悬停垫
        Press,        // 按下和选中时的半透明底色
        Accent,       // --accent 主强调（红）
        AccentSoft,   // --accent-soft 强调垫（胶囊选中）
        Raised,       // --raised 抬升面（输入框/下拉）
        ChipBg,       // 状态 chip 垫
        Danger,       // 破坏性操作
        Success,      // 成功态
        Warn,         // 警示态
        BubbleBg,     // 气泡/浮窗底（音量浮窗、Tooltip、进度气泡）
        BubbleBorder, // 气泡描边
        BubbleInk,    // 气泡文字
        MenuBg,       // 右键菜单和选择器下拉列表的背景
        MenuBorder,   // 右键菜单和选择器下拉列表的描边
        ScrollBar,    // 滚动条常态
        ScrollBarHover,// 滚动条悬停
        LyricBarOverlay, // 歌词页播放条背景
        CardShadow,    // 封面卡阴影
        DailyStart,    // 首页渐变卡（双主题共用）
        DailyEnd,
        DailyPlayInk,  // 白色播放按钮上的文字和实心图标
        RadioStart,    // 电台无封面时的深色渐变
        RadioEnd,
        Count
    };

    static QWTheme *instance();
    static bool isDark() { return instance()->m_dark; }

    QColor color(Role role) const { return m_colors[int(role)]; }
    QString rgba(Role role) const;                 // QSS 用的 rgba() 字符串
    QString colorName(Role role) const;            // QSS 用的 #rrggbb / rgba 字符串

    void setDark(bool dark);                       // 切主题并刷新窗口样式表
    bool dark() const { return m_dark; }

    // 每棵独立控件树只绑定一次。子窗口由所属主窗继承样式。
    void bindWindow(QWidget *root);

    // 便捷静态：图标字形换算（hex 码点 → QChar，官方 lucide PUA）字号无关取用
    static QString iconGlyph(const QString &hex);

    // 先填充外框再填充内层，两者都对齐设备像素，避免圆角描边宽度不均。
    static void drawRoundedFrame(QPainter *p, const QRectF &box, qreal radius,
                                 const QColor &bg, const QColor &borderColor,
                                 qreal borderWidth);

signals:
    void sheetChanged(const QString &sheet);
    void changed();   // 主题切换后自绘控件重绘的统一通知

private:
    explicit QWTheme(QObject *parent);
    void fillColors(bool dark);
    void installQss();
    QString m_sheet;
    void applyPalette();   // token → 全局 QPalette（未命中 QSS 控件的兜底墨色）

    bool m_dark = true;
    // 数组必须覆盖所有颜色角色，避免 fillColors 越界写入。
    QColor m_colors[int(Role::Count)];
};

#endif // WANMUSIC_CONTROLS_QWTHEME_H
