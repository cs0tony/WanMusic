# WanMusic @VERSION@ · Alpine Linux arm64 离线预览

本地验收版。归档含 Widgets 播放器和音乐源宿主。只加载受信的音乐源与歌词界面。

## 运行条件

Alpine Linux aarch64、musl 1.2.6、系统 Qt 6.12.1、FFmpeg 9.1 和 OpenSSL 3.5.10。参考环境采用 Alpine 3.23.8 根文件系统和匹配的 edge 软件包。归档不含 Qt 或 FFmpeg，不适用于 x86_64 或常规 glibc 发行版。请在已有匹配依赖的一次性桌面环境使用，避免为试验混用系统软件源。

运行时需 Qt Base、Qt Declarative、Qt Multimedia 及 FFmpeg 后端、Qt SQLite、Qt TLS、FFmpeg 共享库、zlib、OpenSSL、字体及与桌面匹配的 Qt 平台插件。播放需要可用的音频服务。

## 启动与安装

先在预览目录核对清单并解压。SHA256SUMS 用于检查传输完整性，来源真实性需另行核实。

```sh
sha256sum -c SHA256SUMS
tar -xzf WanMusic-@VERSION@-alpine-arm64.tar.gz
./WanMusic/bin/WanMusic
```

保留 `WanMusic/bin/WanMusicPluginHost` 与主程序的相对位置。可直接使用本地音乐和 WebDAV，在插件中心按需添加音乐源和歌词界面。

## 验收边界

离线检查包括归档摘要、Widgets 离屏启动、后台重连与单实例转发。实际桌面、声卡、在线账户和公网服务需另行验证。
