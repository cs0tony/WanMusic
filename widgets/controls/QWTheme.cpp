// SPDX-License-Identifier: Apache-2.0

#include "QWTheme.h"
#include "QWStageColors.h"

#include <QApplication>
#include <QWidget>
#include <QFile>
#include <QHash>
#include <QFontDatabase>
#include <QPalette>
#include <QPainterPath>
#include <QTransform>

QWTheme *QWTheme::instance()
{
    static QWTheme *s = nullptr;
    if (!s)
        s = new QWTheme(QCoreApplication::instance());
    return s;
}

QWTheme::QWTheme(QObject *parent)
    : QObject(parent)
{
    fillColors(true);
    applyPalette();
}

void QWTheme::applyPalette()
{
    // 调色板与样式表同步，未命中 QSS 的标签也能继承适合背景的文字颜色。
    QPalette pal;
    const QColor ink = color(Role::Ink);
    const QColor ink2 = color(Role::Ink2);
    pal.setColor(QPalette::Window, color(Role::WindowBg));
    pal.setColor(QPalette::WindowText, ink);
    pal.setColor(QPalette::Base, color(Role::WindowBg));
    pal.setColor(QPalette::AlternateBase, color(Role::SideBg));
    pal.setColor(QPalette::Text, ink);
    pal.setColor(QPalette::PlaceholderText, ink2);
    pal.setColor(QPalette::Button, color(Role::Raised));
    pal.setColor(QPalette::ButtonText, ink);
    pal.setColor(QPalette::BrightText, Qt::white);
    pal.setColor(QPalette::Highlight, color(Role::Accent));
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::Link, color(Role::Accent));
    pal.setColor(QPalette::ToolTipBase, color(Role::BubbleBg));
    pal.setColor(QPalette::ToolTipText, color(Role::BubbleInk));
    pal.setColor(QPalette::Light, color(Role::SideBg));
    pal.setColor(QPalette::Midlight, color(Role::SideBg));
    pal.setColor(QPalette::Mid, color(Role::Line));
    pal.setColor(QPalette::Dark, color(Role::BubbleBorder));
    pal.setColor(QPalette::Shadow, ink);
    const QColor dim(ink2.red(), ink2.green(), ink2.blue(), 130);
    QPalette::ColorGroup dis = QPalette::Disabled;
    pal.setBrush(dis, QPalette::WindowText, dim);
    pal.setBrush(dis, QPalette::Text, dim);
    pal.setBrush(dis, QPalette::ButtonText, dim);
    pal.setBrush(dis, QPalette::Highlight, color(Role::ChipBg));
    qApp->setPalette(pal);
}

void QWTheme::fillColors(bool dark)
{
    const auto set = [this](int i, const QColor &c) { m_colors[i] = c; };
    const auto rgba = [](int r, int g, int b, double a) {
        return QColor(r, g, b, int(a * 255));
    };
    // 推荐卡片渐变
    set(int(Role::DailyStart),   QColor(0x26, 0x2b, 0x3a));
    set(int(Role::DailyEnd),     QColor(0x45, 0x35, 0x5c));
    set(int(Role::DailyPlayInk), QColor(0x1d, 0x1d, 0x1f));
    set(int(Role::RadioStart), QColor(0x83, 0x20, 0x36));
    set(int(Role::RadioEnd), QColor(0x36, 0x1f, 0x5b));
    if (dark) {
        set(int(Role::WindowBg),      QColor(0x14, 0x14, 0x16));
        set(int(Role::SideBg),        QColor(0x1c, 0x1c, 0x1f));
        set(int(Role::Ink),           QColor(0xf5, 0xf5, 0xf7));
        set(int(Role::Ink2),          rgba(235, 235, 245, 0.62));
        set(int(Role::Line),          rgba(255, 255, 255, 0.08));
        set(int(Role::Hover),         rgba(255, 255, 255, 0.06));
        // 侧栏选中项使用半透明中性底色。
        set(int(Role::Press),         rgba(255, 255, 255, 0.10));
        set(int(Role::Accent),        QColor(0xe0, 0x4a, 0x3f));
        set(int(Role::AccentSoft),    rgba(224, 74, 63, 0.16));
        set(int(Role::Raised),        QColor(0x20, 0x1d, 0x20));
        set(int(Role::ChipBg),        rgba(255, 255, 255, 0.05));
        set(int(Role::Danger),        QColor(0xe5, 0x4d, 0x42));
        set(int(Role::Success),       QColor(0x4c, 0xaf, 0x7e));
        set(int(Role::Warn),          QColor(0xd9, 0x9a, 0x3d));
        set(int(Role::BubbleBg),      QColor(0x2a, 0x2a, 0x2e));
        set(int(Role::BubbleBorder),  rgba(255, 255, 255, 0.14));
        set(int(Role::MenuBg),        QColor(0x2a, 0x2a, 0x2e));
        set(int(Role::MenuBorder),    rgba(255, 255, 255, 0.10));
        set(int(Role::BubbleInk),     QColor(0xf0, 0xf0, 0xf4));
        set(int(Role::ScrollBar),     rgba(255, 255, 255, 0.16));
        set(int(Role::ScrollBarHover),rgba(255, 255, 255, 0.30));
        // 歌词覆盖层上的播放条使用半透明底色。
        set(int(Role::LyricBarOverlay), QWStageColors::surface);
        set(int(Role::CardShadow),    rgba(0, 0, 0, 0.45));
    } else {
        set(int(Role::WindowBg),      QColor(0xff, 0xff, 0xff));
        set(int(Role::SideBg),        QColor(0xf4, 0xf4, 0xf6));
        set(int(Role::Ink),           QColor(0x1d, 0x1d, 0x1f));
        set(int(Role::Ink2),          rgba(60, 60, 67, 0.66));
        set(int(Role::Line),          rgba(0, 0, 0, 0.08));
        set(int(Role::Hover),         rgba(0, 0, 0, 0.05));
        set(int(Role::Press),         rgba(0, 0, 0, 0.08));
        set(int(Role::Accent),        QColor(0xc9, 0x40, 0x3a));
        set(int(Role::AccentSoft),    rgba(201, 64, 58, 0.10));
        set(int(Role::Raised),        QColor(0xff, 0xff, 0xff));
        set(int(Role::ChipBg),        rgba(0, 0, 0, 0.04));
        set(int(Role::Danger),        QColor(0xc9, 0x40, 0x3a));
        set(int(Role::Success),       QColor(0x2e, 0x8b, 0x62));
        set(int(Role::Warn),          QColor(0xb8, 0x7a, 0x2a));
        set(int(Role::BubbleBg),      QColor(0xfc, 0xfd, 0xff));
        set(int(Role::BubbleBorder),  rgba(0, 0, 0, 0.14));
        set(int(Role::MenuBg),        QColor(0xf7, 0xf7, 0xf8));
        set(int(Role::MenuBorder),    rgba(0, 0, 0, 0.08));
        set(int(Role::BubbleInk),     QColor(0x44, 0x45, 0x47));
        set(int(Role::ScrollBar),     rgba(0, 0, 0, 0.18));
        set(int(Role::ScrollBarHover),rgba(0, 0, 0, 0.34));
        // 歌词覆盖层上的播放条使用半透明底色。
        set(int(Role::LyricBarOverlay), QWStageColors::surface);
        set(int(Role::CardShadow),    rgba(0, 0, 0, 0.16));
    }
}

QString QWTheme::colorName(Role role) const
{
    const QColor c = color(role);
    if (c.alpha() == 255)
        return c.name();
    return QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green())
        .arg(c.blue()).arg(c.alphaF(), 0, 'f', 3);
}

QString QWTheme::rgba(Role role) const
{
    return colorName(role);
}

void QWTheme::setDark(bool dark)
{
    if (m_dark == dark)
        return;
    m_dark = dark;
    fillColors(dark);
    applyPalette();
    installQss();   // 窗口样式表随 token 刷新
    emit changed();
}

QString QWTheme::iconGlyph(const QString &hex)
{
    bool ok = false;
    const uint cp = hex.toUInt(&ok, 16);
    return ok ? QString(QChar(cp)) : QString();
}

void QWTheme::drawRoundedFrame(QPainter *p, const QRectF &box, qreal radius,
                               const QColor &bg, const QColor &borderColor,
                               qreal borderWidth)
{
    if (box.width() <= 0 || box.height() <= 0 || !p->isActive())
        return;

    // —— 物理像素网格对齐 ——
    // widget 局部逻辑坐标 → 物理设备像素的完整映射 = worldTransform × DPR。
    // （raster 引擎把 paint device 的 DPR 折进内部映射，worldTransform() 报告
    // 的仍是逻辑坐标——所以这里显式乘 DPR；worldTransform 已带缩放的场景
    // 不重复乘，两形态都吸附到整数设备像素。）
    const QTransform &wt = p->worldTransform();
    const bool wtScaled = qAbs(wt.m11() - 1.0) > 1e-9 || qAbs(wt.m22() - 1.0) > 1e-9;
    const qreal dpr = p->device() ? p->device()->devicePixelRatioF() : 1.0;
    const QTransform toDev = wtScaled ? wt : wt * QTransform::fromScale(dpr, dpr);
    bool invertible = false;
    const QTransform inv = toDev.inverted(&invertible);
    const QTransform &toLogical = invertible ? inv : QTransform();

    // 外框四边吸附整数物理像素：4K/分数缩放下弧线段与直线段不再因分数坐标
    // 落点不同而宽度抖动
    const QRectF dev = toDev.mapRect(box);
    const QRectF snappedDev(QPointF(qRound(dev.left()), qRound(dev.top())),
                            QPointF(qRound(dev.right()), qRound(dev.bottom())));
    const QRectF outer = inv.mapRect(snappedDev);

    // 边宽吸附整数物理像素（≥1 物理像素），CSS 盒边框语义的前提
    const qreal bw = borderWidth > 0
        ? qMax<qreal>(1.0, qRound(borderWidth * dpr)) / dpr : 0;
    // radius 钳制到盒半宽/半高
    radius = qMin(radius, qMin(outer.width(), outer.height()) / 2.0);

    QPainterPath outerPath;
    outerPath.addRoundedRect(outer, radius, radius);

    const QRectF inner = outer.adjusted(bw, bw, -bw, -bw);
    QPainterPath innerPath;
    if (inner.width() > 0 && inner.height() > 0) {
        const qreal innerRadius = qMax<qreal>(0, radius - bw);
        innerPath.addRoundedRect(inner, innerRadius, innerRadius);
    }

    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    if (bw <= 0 || !borderColor.isValid()) {
        // 无边框：仅底色面
        if (bg.alpha() > 0)
            p->fillPath(outerPath, bg);
    } else if (bg.alpha() >= 255) {
        // 不透明底：填充法两遍式——外层填边框色，内缩 bw 填底色。内缘为硬边
        // （底色直接盖掉边环内侧 AA），零接缝、零叠色，宽度处处一致。
        p->fillPath(outerPath, borderColor);
        if (!innerPath.isEmpty())
            p->fillPath(innerPath, bg);
    } else {
        // 半透明底：先填底再填环（环 = 外框减内框），底色不与边框叠加
        if (bg.alpha() > 0)
            p->fillPath(innerPath, bg);
        if (!innerPath.isEmpty())
            p->fillPath(outerPath.subtracted(innerPath), borderColor);
        else
            p->fillPath(outerPath, borderColor);
    }
    p->restore();
}

void QWTheme::bindWindow(QWidget *root)
{
    // 在 QApplication 上重新安装会反复遍历嵌套的控件子树。只从根下发，
    // 让 Qt 处理继承，局部样式表仍保有优先级。窗口销毁会自动解除绑定。
    if (m_sheet.isEmpty())
        installQss();
    root->setStyleSheet(m_sheet);
    connect(this, &QWTheme::sheetChanged, root, &QWidget::setStyleSheet, Qt::UniqueConnection);
}

void QWTheme::installQss()
{
    // QSS 语义占位：%1..%19 依序 = WindowBg/SideBg/Ink/Ink2/Line/Hover/Accent/
    // AccentSoft/Raised/ChipBg/Danger/Success/Warn/BubbleBg/BubbleBorder/
    // BubbleInk/ScrollBar/ScrollBarHover/LyricBarOverlay；
    // %21 = Press、%22 = CardShadow、%23 = DailyPlayInk、%24 = MenuBorder、%25 = MenuBg
        // QSS 语义 token（手写替换：QString::arg 的 %10+ 会被 %1 吞掉，不能用）
    const QHash<QString, QString> token = {
        { "%1",  colorName(Role::WindowBg) },
        { "%2",  colorName(Role::SideBg) },
        { "%3",  colorName(Role::Ink) },
        { "%4",  colorName(Role::Ink2) },
        { "%5",  colorName(Role::Line) },
        { "%6",  colorName(Role::Hover) },
        { "%7",  colorName(Role::Accent) },
        { "%8",  colorName(Role::AccentSoft) },
        { "%9",  colorName(Role::Raised) },
        { "%10", colorName(Role::ChipBg) },
        { "%11", colorName(Role::Danger) },
        { "%12", colorName(Role::Success) },
        { "%13", colorName(Role::Warn) },
        { "%14", colorName(Role::BubbleBg) },
        { "%15", colorName(Role::BubbleBorder) },
        { "%16", colorName(Role::BubbleInk) },
        { "%17", colorName(Role::ScrollBar) },
        { "%18", colorName(Role::ScrollBarHover) },
        { "%19", colorName(Role::LyricBarOverlay) },
        { "%21", colorName(Role::Press) },
        { "%22", colorName(Role::CardShadow) },
        { "%23", colorName(Role::DailyPlayInk) },
        { "%24", colorName(Role::MenuBorder) },
        { "%25", colorName(Role::MenuBg) },
    };
    QString qss = QStringLiteral(
        // 窗口背景
        "QMainWindow, QDialog, QWidget#centralArea { background: %1; } "
        // 滚动区内容透明，露出宿主底色。
        "QScrollArea { background: transparent; } "
        "QScrollArea > QWidget > QWidget { background: transparent; } "
        "QAbstractScrollArea > QWidget > QWidget { background: transparent; } "
        "QStackedWidget { background: transparent; } "
        "QWidget#sidebar { background: %2; border-right: 1px solid %5; } "
        "QStackedWidget#settingsBody { background: %1; } "
        // 仅侧栏和它背后的两层容器让出系统材质，内容区保持不透明。
        "QMainWindow[nativeSidebar=\"true\"], QWidget#centralArea[nativeSidebar=\"true\"], "
        "QWidget#sidebar[nativeSidebar=\"true\"] { background: transparent; } "
        // 播放条通过动态属性切换歌词覆盖层样式。
        "QWidget#playBar[lyricOverlay=\"true\"] { background: %19; border-top: none; } "
        "QWidget#topBar { background: transparent; border-bottom: 1px solid %5; } "
        // —— 文本角色（objectName 约定）——
        "QLabel#pageTitle { color: %3; font-size: 22px; font-weight: 700; } "
        "QLabel#pageTitleBig { color: %3; font-size: 30px; font-weight: 800; } "
        "QLabel#pageEyebrow { color: %7; font-size: 12px; font-weight: 600; } "
        "QLabel#pageHint { color: %4; font-size: 13px; } "
        "QLabel#breadcrumb { color: %3; font-size: 15px; font-weight: 600; } "
        "QLabel#brand { color: %3; font-size: 17px; font-weight: 700; padding: 2px 4px; } "
        "QLabel#nowPlaying { color: %3; font-size: 13px; font-weight: 600; } "
        "QLabel#nowPlayingSub { color: %4; font-size: 11px; } "
        "QLabel#statusChip { color: %4; font-size: 11px; background: %10; "
        "  border-radius: 9px; padding: 3px 8px; } "
        "QLabel[role=\"secondary\"] { color: %4; } "
        // —— 按钮：variant 动态属性（primary/ghost/icon）——
        // 常规主次动作由 QWButton 按实际短边自绘。QSS 负责字体、内边距和原生兜底。
        "QPushButton[variant=\"primary\"] { background: %7; color: #ffffff; border: none; "
        "  border-radius: 15px; padding: 7px 18px; font-size: 13px; font-weight: 600; } "
        "QPushButton[variant=\"primary\"]:hover { background: %7; } "
        "QPushButton[variant=\"primary\"]:disabled { background: %10; color: %4; } "
        // 首页深色渐变卡上的两个动作与主题无关，宽度由文字、图标和内边距决定。
        "QPushButton#dailyPlay { background: white; color: %23; border-radius: 19px; } "
        "QPushButton#dailyPlay:hover { background: #f2f2f4; } "
        "QPushButton#dailyPlay:pressed { background: #dfdfe2; } "
        "QPushButton#dailyLogin { background: rgba(255,255,255,41); color: white; border-radius: 19px; } "
        "QPushButton#dailyLogin:hover { background: rgba(255,255,255,61); } "
        "QPushButton#dailyLogin:pressed { background: rgba(255,255,255,81); } "
        // 电台控件在深色封面上，两种主题共用。
        "QPushButton#radioStart, QPushButton#radioToggle { background: white; color: %23; "
        "  border-radius: 19px; } "
        "QPushButton#radioToggle { padding: 0; border-radius: 28px; } "
        "QPushButton#radioStart:hover, QPushButton#radioToggle:hover { background: #f2f2f4; } "
        "QPushButton#radioStart:pressed, QPushButton#radioToggle:pressed { background: #dfdfe2; } "
        "QPushButton#radioLike, QPushButton#radioNext { border-radius: 20px; } "
        "QPushButton#radioLike:hover, QPushButton#radioNext:hover { background: rgba(255,255,255,32); } "
        "QLabel#radioStation { color: rgba(255,255,255,190); font-size: 12px; font-weight: 600; } "
        "QLabel#radioTitle { color: white; font-size: 30px; font-weight: 800; } "
        "QLabel#radioInfo { color: rgba(255,255,255,190); font-size: 14px; } "
        // 播放条播放钮：36px 定宽图标钮，primary 的 7x18 padding 会裁没字形；
        // radius 18px = 36px 半高（正圆，15px 是圆角方）
        "QPushButton#playToggle { padding: 0px; font-size: 16px; border-radius: 18px; } "
        "QPushButton[variant=\"ghost\"] { background: transparent; color: %3; "
        "  border: 1px solid %5; border-radius: 14px; padding: 6px 16px; font-size: 13px; } "
        "QPushButton[variant=\"ghost\"]:hover { background: %6; } "
        "QPushButton[variant=\"icon\"] { background: transparent; color: %3; border: none; "
        "  border-radius: 8px; padding: 2px; } "
        "QPushButton[variant=\"icon\"]:hover { background: %6; color: %7; } "
        "QPushButton[variant=\"icon\"]:checked { color: %7; } "
        "QPushButton[variant=\"icon\"]:disabled { color: %4; } "
        // 仅对设置 iconCircle 的按钮使用圆形背景。
        "QPushButton[variant=\"icon\"][iconCircle=\"true\"] { border-radius: 16px; } "
        "QPushButton#muteToggle { border-radius: 14px; } "
        // 不在这里声明最小宽度。样式表的内容宽度会叠加边距和边框，覆盖控件固定尺寸。
        "QPushButton#modeToggle { background: transparent; color: %3; border: 1px solid %5; "
        "  border-radius: 9px; font-size: 15px; } "
        "QPushButton#modeToggle:hover { background: %6; } "
        "QPushButton#modeToggle:disabled { color: %4; } "
        // 输入框和下拉框自绘圆角边框，样式表仅提供文字样式。
        "QLineEdit, QComboBox { background: %9; color: %3; border: 1px solid %5; "
        "  border-radius: 9px; padding: 4px 10px; min-height: 24px; font-size: 13px; } "
        "QLineEdit:focus { border-color: %7; } "
        "QLineEdit:disabled { color: %4; } "
        // 搜索框的文字起点由控件根据图标宽度设置，避免重复计算内边距。
        "QLineEdit[variant=\"search\"] { background: transparent; border: none; "
        "  padding: 0px; min-height: 30px; } "
        "QWComboBox { background: transparent; border: none; padding: 3px 10px; "
        "  min-height: 24px; } "
        "QComboBox::drop-down { border: none; width: 22px; } "
        "QComboBox::down-arrow { width: 0px; height: 0px; } "
        "#QComboBoxPrivateContainer { background: transparent; border: none; } "
        "QComboBox QAbstractItemView { background: transparent; color: %16; border: none; "
        "  padding: 5px; outline: none; } "
        "QComboBox QAbstractItemView::item { padding: 6px 12px; border-radius: 6px; } "
        // —— 列表 / 导航 ——
        "QListWidget#navList { background: transparent; border: none; outline: none; font-size: 13px; } "
        "QListWidget#navList::item { color: %3; padding: 7px 12px; margin: 2px 0px; "
        "  border-radius: 8px; } "
        "QListWidget#navList::item:hover { background: %6; color: %3; } "
        // 选中行仅突出图标，文字保持正常颜色。
        "QListWidget#navList::item:selected { background: %21; color: %3; } "
        // 仅带图标的导航行需要预留图标列。
        "QListWidget#navList[iconNav=\"true\"]::item { padding: 7px 12px 7px 40px; } "
        "QListView { background: transparent; color: %3; outline: none; } "
        // —— 滚动条：细条悬停加深（全局策略）——
        "QScrollBar:vertical { background: transparent; width: 8px; margin: 2px; } "
        "QScrollBar::handle:vertical { background: %17; border-radius: 4px; min-height: 30px; } "
        "QScrollBar::handle:vertical:hover { background: %18; } "
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; } "
        "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; } "
        "QScrollBar:horizontal { background: transparent; height: 8px; margin: 2px; } "
        "QScrollBar::handle:horizontal { background: %17; border-radius: 4px; min-width: 30px; } "
        "QScrollBar::handle:horizontal:hover { background: %18; } "
        "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; } "
        "QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; } "
        // —— 菜单 / 弹层 ——
        "QMenu { background: %14; color: %16; border: 1px solid %15; border-radius: 10px; "
        "  padding: 6px; font-size: 13px; } "
        // 包含 1px 描边共内缩 4px，首尾选项的 6px 圆角与外框同心。
        "QWContextMenu, QMenu#qt_edit_menu { background: %25; border-color: %24; padding: 3px; } "
        "QMenu::item { padding: 6px 24px 6px 12px; border-radius: 6px; } "
        "QMenu::item:selected { background: %8; color: %7; } "
        "QMenu::separator { height: 1px; background: %5; margin: 5px 8px; } "
        "QToolTip { background: %14; color: %16; border: 1px solid %15; "
        "  padding: 4px 8px; border-radius: 6px; font-size: 12px; } "
        // QWTabBar 按实际高度绘制选中和悬停的胶囊。
        "QTabBar { background: transparent; } "
        "QTabBar::tab { background: transparent; color: %4; padding: 6px 16px; "
        "  margin: 2px; font-size: 13px; } "
        "QTabBar::tab:hover { color: %3; } "
        "QTabBar::tab:selected { color: %7; font-weight: 600; } "
        // 原生滑杆的默认样式。
        "QSlider { background: transparent; } "
        "QSlider::groove:horizontal { background: %5; height: 4px; border-radius: 2px; } "
        "QSlider::sub-page:horizontal { background: %7; border-radius: 2px; } "
        "QSlider::handle:horizontal { background: %7; border: 3px solid %2; "
        "  width: 12px; height: 12px; margin: -4px 0; border-radius: 9px; } "
        "QSlider::groove:vertical { background: %5; width: 4px; border-radius: 2px; } "
        "QSlider::add-page:vertical { background: %5; border-radius: 2px; } "
        "QSlider::sub-page:vertical { background: %7; border-radius: 2px; } "
        "QSlider::handle:vertical { background: %7; border: 3px solid %2; "
        "  width: 12px; height: 12px; margin: 0px -4px; border-radius: 9px; } "
    );
    // 先替换两位编号，避免 %1 提前匹配 %10。直接拼接百分号以免 arg 多保留一个 %。
    const auto tokenKey = [](int i) {
        return QStringLiteral("%") + QString::number(i);
    };
    for (int i = 25; i >= 10; --i)
        qss.replace(tokenKey(i), token[tokenKey(i)]);
    for (int i = 1; i <= 9; ++i)
        qss.replace(tokenKey(i), token[tokenKey(i)]);
#ifdef WANMUSIC_ENABLE_UI_TESTS
    if (qEnvironmentVariableIsSet("QW_DUMP_QSS")) {
        QFile dump(qEnvironmentVariable("QW_DUMP_QSS"));
        if (dump.open(QIODevice::WriteOnly | QIODevice::Truncate))
            dump.write(qss.toUtf8());
    }
#endif
    m_sheet = qss;
    emit sheetChanged(m_sheet);
#ifdef WANMUSIC_ENABLE_UI_TESTS
    qInfo().noquote() << QStringLiteral("[qss] installed bytes=%1 dark=%2")
        .arg(QString::number(qss.size()), dark() ? QStringLiteral("1") : QStringLiteral("0"));
    if (qEnvironmentVariableIsSet("WANMUSIC_QSS_DUMP")) {
        QFile dump(QStringLiteral("/Users/Shared/wanmusic-b2-rig/installed.qss"));
        if (dump.open(QIODevice::WriteOnly | QIODevice::Truncate))
            dump.write(qss.toUtf8());
    }
#endif
}
