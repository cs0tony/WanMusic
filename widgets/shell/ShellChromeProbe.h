// SPDX-License-Identifier: Apache-2.0

// 窗口探针按逻辑点记录窗口、内容和原生标题栏的几何关系。
// Cocoa 窗口内坐标以左下角为原点，Qt 控件坐标以左上角为原点。
#ifndef WANMUSIC_SHELL_SHELLCHROMEPROBE_H
#define WANMUSIC_SHELL_SHELLCHROMEPROBE_H

#include <QRect>
#include <QString>

// Cocoa 原生三键的外接尺寸（点），用于 QWK 的 system button area。
bool macSidebarMaterial(unsigned long long winId, int width, bool dark);
QSize macTrafficLightsSize(unsigned long long winId);
QRect macTrafficLightsArea(QSize lights, int titleHeight, int nativeHeight);

#ifdef WANMUSIC_ENABLE_UI_TESTS
struct Tb2ChromeProbe {
    bool hasNativeWindow = false;
    // NSWindow frame（屏幕坐标系，左下原点）
    double frameX = 0, frameY = 0, frameW = 0, frameH = 0;
    // contentView（= Qt 的 QNSView）frame 在窗口坐标系内的落位（左下原点）：
    // originContentViewY 是它距窗口底边的距离
    double contentViewY = 0, contentViewW = 0, contentViewH = 0;
    // AppKit 官方 frame→content 换算结果（若 fullSize 未生效，高 < frameH）
    double contentRectForFrameH = 0;
    // contentLayoutRect 高度（左下原点；fullSize 生效时 = frameH）
    double contentLayoutH = 0;
    // 原生 title 栏容器（红绿灯按钮的父视图）高度；不可用时为 -1
    double titlebarH = -1;
    bool hasTrafficLights = false;
    QRectF trafficLights;   // 三个可见原生按钮的外接矩形，窗口左上角为原点
    // 检查内容区是否覆盖完整窗口。
    bool styleTitled = false;
    bool styleFullSizeContent = false;
    bool titlebarTransparent = false;

    QString toString() const;
};

// winId = Qt effectiveWinId()（macOS 上是 NSView*）；无原生窗口时
// hasNativeWindow=false，其余字段保持默认。
Tb2ChromeProbe tb2ProbeChrome(unsigned long long winId);

// 检查 Cocoa 的窗口从属关系及层级。
struct Fw14WindowProbe {
    bool hasNativeWindow = false;
    bool isChildWindow = false;     // parent.childWindows 含 child（分组注册表在场）
    bool childVisible = false;
    double childLevel = -1;         // NSWindow level（层序参考）
    double parentLevel = -1;
};

Fw14WindowProbe fw14ProbeWindowGroup(unsigned long long childWinId,
                                     unsigned long long parentWinId);
#endif

#endif // WANMUSIC_SHELL_SHELLCHROMEPROBE_H
