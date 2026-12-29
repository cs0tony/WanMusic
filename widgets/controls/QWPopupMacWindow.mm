// SPDX-License-Identifier: Apache-2.0

#import <AppKit/AppKit.h>

#include <dlfcn.h>
#include <QString>

#include "QWPopupMacWindow.h"

void qwMacGroupChildAbove(unsigned long long childWinId,
                          unsigned long long parentWinId)
{
    NSView *childView = (__bridge NSView *)(reinterpret_cast<void *>(childWinId));
    NSView *parentView
        = parentWinId ? (__bridge NSView *)(reinterpret_cast<void *>(parentWinId)) : nil;
    if (!childView || !childView.window || !parentView || !parentView.window)
        return;   // 无原生窗口（offscreen 合成 winId）——分组不可用，静默跳过
    NSWindow *child = childView.window;
    NSWindow *parent = parentView.window;
    if (child == parent)
        return;
    // 幂等：已注册则只刷新「直接位于父窗之上」的相对顺序；否则挂入 AppKit
    // 官方分组注册表（NSWindowAbove = 子窗恒叠父窗 + 随父窗移动）
    if ([parent.childWindows containsObject:child]) {
        [parent removeChildWindow:child];
    }
    [parent addChildWindow:child ordered:NSWindowAbove];
}

bool qwMacCaptureWindowOnScreen(unsigned long long referenceWinId,
                                const QString &path)
{
    NSView *refView = (__bridge NSView *)(reinterpret_cast<void *>(referenceWinId));
    if (!refView || !refView.window)
        return false;
    CGWindowID refId = (CGWindowID)[refView.window windowNumber];
    // macOS 15 SDK 已禁用 CGWindowListCreateImage 声明。诊断时按名称查找
    // 运行时仍提供的符号，找不到则跳过捕获。
    using CreateImageProc = CGImageRef (*)(CGRect, CGWindowListOption,
                                           CGWindowID, CGWindowImageOption);
    static CreateImageProc createImage = reinterpret_cast<CreateImageProc>(
        dlsym(RTLD_DEFAULT, "CGWindowListCreateImage"));
    if (!createImage)
        return false;
    CGImageRef img = createImage(
        CGRectNull,
        kCGWindowListOptionOnScreenBelowWindow | kCGWindowListOptionIncludingWindow,
        refId, kCGWindowImageBoundsIgnoreFraming);
    if (!img)
        return false;
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
    NSData *data = [rep representationUsingType:NSBitmapImageFileTypePNG
                                     properties:@{}];
    const BOOL ok = [data writeToFile:path.toNSString() atomically:YES];
    return ok == YES;
}
