# WanMusic 第三方组件与来源

WanMusic 基于 QueMusic 提交 `876c555b271c28167b17f6d2087168e46565638f`，修改了桌面界面、音乐源宿主和打包流程等。项目根目录保留 [Apache License 2.0](LICENSE) 和 [QueMusic 原始声明](NOTICE)。原声明中的组件清单、构建配置和提供目标文件的承诺仅涉及 QueMusic。以下列出 WanMusic 的依赖和待核实事项，第三方材料适用各自的条款。

## 需要单独核实的来源

- `LocalLibraryModel.cpp` 的歌手分隔与 `PluginCenterPage.cpp` 的插件选项去重和常见公开惯用法形态相近，分发前可结合实现再复核。音乐源接口按 mygo-music 插件协议对接。
- QueMusic 的 NOTICE 记载使用了 [Qt6_QWindowKit_QML_demo](https://github.com/qiuliw/Qt6_QWindowKit_QML_demo)，并注明作者未指定许可。需确认 WanMusic 中保留的相关实现、图标、图片和动画素材的来源与授权。QWindowKit 的许可仅说明该库本身的条款。

## 程序与运行库

表中列出随源码保存的材料。打包时将许可文本放在同一目录，重命名后的文件名见下表。独立安装音乐源宿主时只带宿主相关材料。

| 组件 | 用途及许可材料 |
|---|---|
| [Qt 6](https://download.qt.io/official_releases/qt/) | Widgets、Qt Quick 歌词、网络、多媒体和数据库等。保留 `licenses/LGPL-3.0-only.txt` 和 `licenses/GPL-3.0-only.txt`，需逐项核对实际部署的模块、插件和内嵌依赖 |
| LyricPvCore | 歌词动画运算。来自 QueMusic 的 `cpp/lyricpvcore`，源文件标注 MIT，随附 `licenses/LyricPvCore-MIT.txt`，未另行推断作者 |
| [QWindowKit](https://github.com/stdware/qwindowkit) | 窗口集成，Apache-2.0。随附 `ThirdParty/qwindowkit/LICENSE`（包内 `QWindowKit.txt`） |
| [QHotkey](https://github.com/Skycoder42/QHotkey) | macOS 快捷键映射，Felix Barz 的版权声明及 BSD 三条款见 `licenses/QHotkey.txt` |
| [TagLib](https://taglib.org/) 与 utfcpp | 静态链接的音频标签库。源码在 `ThirdParty/taglib/`，随附 `COPYING.LGPL`、`COPYING.MPL` 和 `3rdparty/utfcpp/LICENSE`（包内 `TagLib-LGPL.txt`、`TagLib-MPL.txt`、`utfcpp.txt`） |
| [FFmpeg](https://ffmpeg.org/releases/) | 动态链接 libavcodec、libavformat、libavutil 和 libswresample。`ffmpeg/LICENSE.txt`（包内 `FFmpeg-LGPL.txt`）为 LGPL 2.1 文本，实际许可取决于构建配置 |
| [OpenSSL](https://github.com/openssl/openssl/tree/openssl-3.5.10) | 加密与校验。macOS 工作流指定 3.5.10，保留 `licenses/OpenSSL-3.5.10.txt`。其他构建须核对实际库版本 |
| [zlib](https://zlib.net/) | 解压插件，见 `licenses/zlib.txt` |
| [QuickJS-NG 0.18.0](https://github.com/quickjs-ng/quickjs/tree/d7215b0ad3fc2c562e8317fd9bca058fd4863804) | 音乐源宿主的 JavaScript 引擎。源码归档与 MIT 许可 `quickjs-ng-LICENSE.txt` 位于 `plugin-host/vendor/` |
| [ts-blank-space](https://github.com/bloomberg/ts-blank-space) 与 [TypeScript 5.9.3](https://github.com/microsoft/TypeScript) | 宿主内嵌脚本，分别来自 Bloomberg Finance L.P. 和 Microsoft Corporation。`plugin-host/vendor/ts-blank-space/` 内含 Apache-2.0 许可 `LICENSE`（包内 `ts-blank-space-LICENSE.txt`）、`typescript-LICENSE.txt` 和 `typescript-ThirdPartyNoticeText.txt` |

## 字体、工具链与安装器

- [Figtree](https://github.com/erikdkennedy/figtree) 字体适用 SIL Open Font License 1.1，见 `licenses/Figtree-OFL.txt`。
- [Lucide](https://lucide.dev/license) 图标字体来自 `lucide-static@1.96.0`。随包原文 `licenses/Lucide.txt` 包含 ISC 许可、衍生自 Feather 的图标列表及其 MIT 许可。另保留 `licenses/Feather-MIT.txt`。
- Windows 交叉预览和使用指定 [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw) 套件的安装包从工具链目录复制 `LICENSE.TXT`（包内 `LLVM.txt`）。
- Windows 安装器使用 [Zhenghan Yang 维护的 Inno Setup 简体中文翻译](https://github.com/kira-96/Inno-Setup-Chinese-Simplified-Translation)，保留 `licenses/Inno-ChineseSimplified-MIT.txt`。

## 分发前检查

上述文件记录源码中已知的依赖，不能据此认定已取得公开分发授权。应按每个目标平台的实际产物核对运行库版本、构建参数、许可、版权声明、对应源码及获取方式，包括 Qt 插件、ICU、编译器运行库和安装器。对 FFmpeg 记录 `avutil_version()`、`avutil_configuration()` 与 `avutil_license()` 的结果，检查是否涉及 GPL 或不可再分发的组件。按实际采用的许可准备必要的重新链接材料和替换共享库的说明，特别核对静态链接的 TagLib。
