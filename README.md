# WanMusic

WanMusic 是一款桌面音乐播放器，支持 macOS、Windows 和 Linux。你可以直接播放电脑和 WebDAV 服务器里的音乐，也可以通过插件接入在线音乐源。

**项目已发布正式版本，可前往 [GitHub Releases](https://github.com/cs0tony/WanMusic/releases) 下载最新安装包。** 想从源码构建，请按下方步骤操作。截图来自实际运行的应用，使用离线示例曲库。

![WanMusic 本地库首页，侧栏可切换歌曲、专辑、歌手、歌单和文件夹](docs/screenshots/library.png)

## 第一次使用

1. **导入本地音乐**。切换到本地库，打开侧栏的「文件夹」，添加音乐目录。扫描完成后，按专辑或歌手浏览，也可以在侧栏搜索曲名。
2. **整理歌曲**。在歌曲列表中点爱心加入本地「我喜欢的音乐」，或右键添加到自建歌单。播放列表支持勾选多首曲目一起移除。
3. **连接 WebDAV**。打开侧栏的「WebDAV」，点「新建服务器」，填写服务器地址和凭据。连接后可浏览目录、播放或下载音频。

## 跟着歌词听

点播放栏左侧的封面进入歌词界面。在「默认」界面滚动歌词，左侧会显示目标时间。点时间旁的播放图标即可跳到那一句。

| 滚动选句 | 封面模式与倒影 |
| --- | --- |
| ![滚动后出现播放按钮和目标时间](docs/screenshots/seek.png) | ![封面卡片下方的渐隐倒影](docs/screenshots/cover.png) |

打开「播放器样式」，可选择封面卡片或经典黑胶，调整歌词间隔、翻转角度、当前行大小、颜色和透明度。封面倒影默认关闭，在封面卡片模式下可开启。背景可选流体、图片、视频或星空。「3D(Beta)」有独立的界面和设置。

## 插件与在线音乐

在侧栏打开「插件」，选择要安装的类型。请只安装来源可信的插件。可用功能取决于插件、账号权限及服务本身。

- **音源**支持 mygo-music 的音乐源插件接口。安装后用侧栏顶部的选择器切换音乐源，按需登录。搜索建议和结果会随本地库或音乐源模式切换。
- **歌词界面**支持采用 QueMusic 约定的 QML 插件。它们在界面进程里运行，可以提供自己的布局和样式设置。

在「设置」中可分别指定播放音质与下载音质。下载默认选无损，也可跟随播放音质。右键歌曲选「另存为」可单独指定保存位置。设置中还可开启每次询问保存位置、下载歌词和封面、将它们内嵌到支持的音频文件，以及完成后加入本地库。

在线播放缓存的容量默认是 512 MB，可在 128 MB 至 10 GB 之间调整。下载只复用同音质的缓存。允许降低下载音质后，每次尝试下一档音质前都会先查该档缓存。

## 从源码构建

准备 C++20 编译器、CMake 3.22 或以上、Ninja 和 Qt 6.11 或以上。参考构建使用 Qt 6.12.1。除 Qt Base 和 Declarative 外，需要 Multimedia、Shader Tools 和 Qt 5 Compatibility。请确保工具链能找到 FFmpeg、zlib、OpenSSL Crypto，并将目标 Qt 的 `bin` 目录加入 PATH。各平台的安装步骤见[开发环境准备](docs/DEV_SETUP.md)。

```sh
qt-cmake -S . -B build/local -G Ninja -DCMAKE_BUILD_TYPE=Release -DWANMUSIC_ENABLE_LTO=OFF
cmake --build build/local --parallel 4
```

| 平台 | 本地启动路径 |
| --- | --- |
| macOS | `build/local/bin/WanMusic.app` |
| Windows | `build/local/bin/WanMusic.exe` |
| Linux | `build/local/bin/WanMusic` |

运行时保持主程序和 `WanMusicPluginHost` 位于同一可执行文件目录。平台依赖与分发步骤见 [Windows](docs/WINDOWS_VALIDATION.md)、[Linux](docs/LINUX_VALIDATION.md) 和[打包说明](packaging/README.md)。

## 程序如何运行

主窗口使用 Qt Widgets，歌词页按需加载 Qt Quick。后台进程管理播放、队列、音乐库和下载。每个在线音乐源在独立宿主进程里运行，界面通过本地通信接收状态。

[开发与插件接口](docs/DEVELOPMENT.md) · [运行测试](docs/VALIDATION.md) · [源码与依赖来源](docs/BASELINE.md)

## 许可与致谢

感谢 [QueMusic](https://github.com/cs0tony/QueMusic) 及其上游仓库 [QueMusic](https://github.com/BroNekoX/QueMusic) 提供项目基础，以及 Qt、QWindowKit、TagLib、FFmpeg、QuickJS-NG 和其他依赖的维护者。

仓库保留 [Apache License 2.0](LICENSE) 和[上游声明](NOTICE)。第三方代码、字体、图标等适用各自的许可，详见[第三方组件与来源](THIRD_PARTY_NOTICES.md)。
