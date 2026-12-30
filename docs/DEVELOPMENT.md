# 开发与插件

按[构建说明](../README.md)生成桌面程序。需要排查问题时先确定功能在哪个进程执行。

| 功能 | 源码入口 | 调试要点 |
| --- | --- | --- |
| 主窗口与设置 | `widgets/App.cpp`、`widgets/shell/`、`widgets/pages/` | 启动时连接后台并接收状态，页面通过 API 提交操作 |
| 后台与播放 | `main.cpp`、`cpp/daemon/`、`cpp/ipc/`、`api/` | 后台持有播放会话，窗口重新连接后应能恢复状态 |
| 音乐源 | `cpp/sources/`、`plugin-host/` | 检查清单、入口解析、宿主启动和会话消息 |
| 歌词界面 | `cpp/extensions/`、`widgets/shell/LyricShellPage.qml`、`layout/MainLyric.qml`、`lyricsui/` | 检查界面选择、上下文、时间同步和配置项 |

## 音乐源插件

按 [mygo-music](https://github.com/egoist/mygo-music) 的插件约定组织音乐源。`cpp/sources/SourceManifest.cpp` 读取 `plugin.json` 并解析插件 ID、版本、能力与入口。未指定 `main` 时入口为 `index.js`。安装与更新由 `SourceInstaller` 管理，`SourceSession` 通过本机通道连接 `WanMusicPluginHost`。宿主使用 QuickJS-NG 运行插件。运行时支持的接口以 [宿主源码](../plugin-host/) 和相应测试为准。

排查插件时先确认宿主与主程序位于同一目录，再分别检查清单解析和真实宿主会话。测试时使用临时目录和离线夹具，避免在仓库中保存账号、令牌、缓存或用户配置。

## 歌词界面插件

第三方歌词界面使用 QueMusic 约定的 `info.json`，类型为 `lyrics`，`entry` 指向 QML 页面。它会在界面进程加载，应逐一核实来源。`cpp/extensions/tst_extensions.cpp` 包含清单解析、文件路径和压缩包布局样例。内置界面从资源加载，修改后需重新构建桌面程序。

内置目录在 [BuiltinLyrics.h](../cpp/extensions/BuiltinLyrics.h) 中注册。「默认」通过 [MainLyric.qml](../layout/MainLyric.qml) 处理时间轴和滚动选句，自定义项由 [DefaultLyricConfig.qml](../lyricsui/DefaultLyricConfig.qml) 保存。检查修改时，应同时验证「3D(Beta)」和已安装的第三方界面能独立读取设置。

[组件测试和应用验证](VALIDATION.md)分别覆盖接口行为与进程间交互。实际音频设备、操作系统快捷键及桌面外观需在目标平台验证。
