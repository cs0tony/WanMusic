// SPDX-License-Identifier: Apache-2.0

// 在 Cocoa 下显式注册 NSWindow 子窗口，确保嵌套下拉菜单位于宿主之上并随宿主移动。
#ifndef WANMUSIC_CONTROLS_QWPOPUPMACWINDOW_H
#define WANMUSIC_CONTROLS_QWPOPUPMACWINDOW_H

#include <QString>

// child/parent = Qt WId（macOS 上是 NSView*；无原生窗口时静默跳过）。
// 幂等：已在父窗 childWindows 注册表时只刷新顺序不重挂。
void qwMacGroupChildAbove(unsigned long long childWinId,
                          unsigned long long parentWinId);

// 将参考窗及下层窗口的合成画面保存为 PNG。仅适用于原生屏幕。
bool qwMacCaptureWindowOnScreen(unsigned long long referenceWinId,
                                const QString &path);

#endif // WANMUSIC_CONTROLS_QWPOPUPMACWINDOW_H
