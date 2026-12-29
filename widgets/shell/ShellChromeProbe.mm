// SPDX-License-Identifier: Apache-2.0

#import <AppKit/AppKit.h>

#include "ShellChromeProbe.h"
#include <QtMath>

bool macSidebarMaterial(unsigned long long winId, int width, bool dark)
{
    NSView *view = (__bridge NSView *)(reinterpret_cast<void *>(winId));
    NSView *host = view.superview;
    if (!host || !view.window || width <= 0)
        return false;

    // 与内容视图同级，位于它下方。只合成左侧一条，随窗口高度自动伸缩。
    NSVisualEffectView *sidebar = nil;
    for (NSView *child in host.subviews) {
        if ([child.identifier isEqualToString:@"WanMusicSidebar"]
            && [child isKindOfClass:NSVisualEffectView.class]) {
            sidebar = (NSVisualEffectView *)child;
            break;
        }
    }
    if (!sidebar) {
        sidebar = [[NSVisualEffectView alloc] initWithFrame:NSMakeRect(0, 0, width, NSHeight(host.bounds))];
        sidebar.identifier = @"WanMusicSidebar";
        sidebar.autoresizingMask = NSViewHeightSizable | NSViewMaxXMargin;
        sidebar.material = NSVisualEffectMaterialSidebar;
        sidebar.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    }
    // Qt 可在歌词渲染后端切换时替换内容视图，或只重置窗口/图层的不透明标志。
    view.window.opaque = NO;
    view.window.backgroundColor = NSColor.clearColor;
    view.wantsLayer = YES;
    view.layer.opaque = NO;
    sidebar.frame = NSMakeRect(0, 0, width, NSHeight(host.bounds));
    if (!sidebar.superview || [host.subviews indexOfObject:sidebar] > [host.subviews indexOfObject:view]) {
        [sidebar removeFromSuperview];
        [host addSubview:sidebar positioned:NSWindowBelow relativeTo:view];
    }
    sidebar.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    return true;
}

QSize macTrafficLightsSize(unsigned long long winId)
{
    NSView *view = (__bridge NSView *)(reinterpret_cast<void *>(winId));
    NSWindow *window = view.window;
    NSButton *close = [window standardWindowButton:NSWindowCloseButton];
    NSButton *zoom = [window standardWindowButton:NSWindowZoomButton];
    if (!close || !zoom)
        return {54, 14}; // 原生窗口重建中，按常规三键尺寸预留。
    const NSRect bounds = NSUnionRect(close.frame, zoom.frame);
    return {qRound(NSWidth(bounds)), qCeil(NSHeight(bounds))};
}

QRect macTrafficLightsArea(QSize lights, int titleHeight, int nativeHeight)
{
    // 旧系统的原生栏可能较矮，按钮须留在可点击区域。QWK 取 QRect::center()，
    // 明确移动中心，避免偶数高度默认落在中线上方 1 点。
    const int halfHeight = (lights.height() + 1) / 2;
    const int centerY = qBound(halfHeight, titleHeight / 2, qMax(halfHeight, nativeHeight - halfHeight));
    QRect area(QPoint(), lights);
    area.moveCenter({16 + lights.width() / 2, centerY});
    return area;
}

#ifdef WANMUSIC_ENABLE_UI_TESTS
Tb2ChromeProbe tb2ProbeChrome(unsigned long long winId)
{
    Tb2ChromeProbe p;
    // ARC 下整型→对象指针必须走 __bridge（Qt WId 是非拥有引用，桥接不转移所有权）
    NSView *nsview = (__bridge NSView *)(reinterpret_cast<void *>(winId));
    if (!nsview) {
        return p;
    }
    NSWindow *nswindow = nsview.window;
    if (!nswindow) {
        return p;
    }
    p.hasNativeWindow = true;

    const NSRect frame = nswindow.frame;
    p.frameX = frame.origin.x;
    p.frameY = frame.origin.y;
    p.frameW = frame.size.width;
    p.frameH = frame.size.height;

    // contentView = Qt 的 QNSView。窗口坐标系（左下原点）：origin.y 是距窗口
    // 底边距离；fullSizeContentView 生效 ⇔ origin.y==0 且高度覆盖整个窗口。
    if (NSView *content = nswindow.contentView) {
        const NSRect cf = content.frame;
        p.contentViewY = cf.origin.y;
        p.contentViewW = cf.size.width;
        p.contentViewH = cf.size.height;
    }

    const NSRect crff = [nswindow contentRectForFrameRect:frame];
    p.contentRectForFrameH = crff.size.height;

    const NSRect clr = nswindow.contentLayoutRect;
    p.contentLayoutH = clr.size.height;

    if (NSButton *closeBtn = [nswindow standardWindowButton:NSWindowCloseButton]) {
        if (NSView *bar = closeBtn.superview) {
            p.hasTrafficLights = true;
            p.titlebarH = bar.frame.size.height;
            NSButton *mini = [nswindow standardWindowButton:NSWindowMiniaturizeButton];
            NSButton *zoom = [nswindow standardWindowButton:NSWindowZoomButton];
            if (mini && zoom && !closeBtn.hidden && !mini.hidden && !zoom.hidden) {
                const NSRect r = [bar convertRect:NSUnionRect(closeBtn.frame, zoom.frame) toView:nil];
                p.trafficLights = QRectF(NSMinX(r), p.frameH - NSMaxY(r), NSWidth(r), NSHeight(r));
            }
        }
    }

    const NSWindowStyleMask mask = nswindow.styleMask;
    p.styleTitled = (mask & NSWindowStyleMaskTitled) != 0;
    p.styleFullSizeContent = (mask & NSWindowStyleMaskFullSizeContentView) != 0;
    p.titlebarTransparent = nswindow.titlebarAppearsTransparent;
    return p;
}

QString Tb2ChromeProbe::toString() const
{
    if (!hasNativeWindow) {
        return QStringLiteral("no-native-window");
    }
    return QStringLiteral(
        "frame=(%1,%2 %3x%4) contentView(win,y=%5 h=%6 w=%7) contentRectForFrameH=%8 "
        "contentLayoutH=%9 titlebarH=%10 lights=%11 styleTitled=%12 fullSize=%13 transparent=%14")
        .arg(frameX, 0, 'f', 1)
        .arg(frameY, 0, 'f', 1)
        .arg(frameW, 0, 'f', 1)
        .arg(frameH, 0, 'f', 1)
        .arg(contentViewY, 0, 'f', 1)
        .arg(contentViewH, 0, 'f', 1)
        .arg(contentViewW, 0, 'f', 1)
        .arg(contentRectForFrameH, 0, 'f', 1)
        .arg(contentLayoutH, 0, 'f', 1)
        .arg(titlebarH, 0, 'f', 1)
        .arg(hasTrafficLights ? 1 : 0)
        .arg(styleTitled ? 1 : 0)
        .arg(styleFullSizeContent ? 1 : 0)
        .arg(titlebarTransparent ? 1 : 0);
}

Fw14WindowProbe fw14ProbeWindowGroup(unsigned long long childWinId,
                                     unsigned long long parentWinId)
{
    Fw14WindowProbe p;
    NSView *childView = (__bridge NSView *)(reinterpret_cast<void *>(childWinId));
    NSView *parentView
        = parentWinId ? (__bridge NSView *)(reinterpret_cast<void *>(parentWinId)) : nil;
    if (!childView || !childView.window || !parentView || !parentView.window) {
        return p;   // 无原生窗口（offscreen 合成 winId）——调用方按 SKIP 口径处理
    }
    NSWindow *child = childView.window;
    NSWindow *parent = parentView.window;
    p.hasNativeWindow = true;
    p.childVisible = child.isVisible;
    p.childLevel = child.level;
    p.parentLevel = parent.level;
    // AppKit 官方分组注册表：QWindow::setTransientParent → addChildWindow:
    // NSWindowAbove 后 childWindows 必含 child
    for (NSWindow *c in parent.childWindows) {
        if (c == child) {
            p.isChildWindow = true;
            break;
        }
    }
    return p;
}
#endif
