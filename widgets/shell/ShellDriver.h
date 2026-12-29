// SPDX-License-Identifier: Apache-2.0

// 仅在启用 WANMUSIC_SHELL_E2E 时挂载。涉及平台写操作的场景会新建并清理测试数据。
#ifndef WANMUSIC_SHELL_SHELLDRIVER_H
#define WANMUSIC_SHELL_SHELLDRIVER_H

class ShellWindow;

namespace ShellDriver {
// ShellWindow 构造尾部调用；未设环境变量时为 no-op。
void maybeAttach(ShellWindow *shell);
bool attachElidedLabelDriver(ShellWindow *shell);
bool attachSourceSettingsDriver(ShellWindow *shell);
bool attachLyricPluginsDriver(ShellWindow *shell);
bool attachPluginCenterDriver(ShellWindow *shell);
bool attachSourceLoginDriver(ShellWindow *shell);
}

#endif // WANMUSIC_SHELL_SHELLDRIVER_H
