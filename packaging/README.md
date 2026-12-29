# WanMusic 桌面打包

## 单独构建

在 GitHub 的 **Actions** 页面选择下表中的工作流，点击 **Run workflow**，选好分支后运行。macOS、AppImage 和 Arch Linux 的 `arch` 默认选 `all`，也可以只选一个架构。每个架构单独上传一个 Artifact，内含软件包和 `SHA256SUMS`，保留 7 天。

| 独立工作流 | 架构 | 产物 |
| --- | --- | --- |
| [Build Windows x64 (EXE)](../.github/workflows/build-windows.yml) | x64 | Inno Setup 安装程序 |
| [Build macOS (DMG)](../.github/workflows/build-macos.yml) | arm64、x86_64 | Apple 芯片和 Intel Mac 各一份 DMG |
| [Build Linux x64 (DEB)](../.github/workflows/build-linux.yml) | amd64 | Ubuntu 24.04 DEB |
| [Build Linux AppImage](../.github/workflows/build-linux-appimage.yml) | x86_64、aarch64 | 每个架构一份 AppImage |
| [Build Linux x64 (tar.xz)](../.github/workflows/build-linux-tar.yml) | x86_64 | 便携压缩包 |
| [Build Arch Linux](../.github/workflows/build-arch.yml) | x86_64、aarch64 | 每个架构一份 `.pkg.tar.zst` |

下载 AppImage 后执行 `chmod +x 文件名.AppImage` 再启动。便携包解压后进入目录执行 `./run.sh`。两者均内置 Qt、FFmpeg 和音乐源宿主，基于 Ubuntu 24.04 构建，仍需系统提供 OpenSSL 3、zlib 和桌面图形运行库。

## 三平台验证

向 `main` 提交拉取请求、推送到 `main` 或手动运行 [WanMusic desktop verification](../.github/workflows/ci.yml) 时，只并行验证 Windows x64、macOS arm64 和 Linux amd64 DEB。此入口传入 `verify_only: true`，不上传软件包。

| 触发场景 | 检查范围 |
| --- | --- |
| 普通拉取请求 | `--quick` 模式。各平台只编译一次桌面程序，运行宿主测试、图标校验、启动、IPC 重连和单实例转发检查，跳过打包与安装验收 |
| 涉及打包、工作流、CMake、Windows 图标模板或许可材料的拉取请求，以及无法确认变更范围的拉取请求 | 构建、启动和 IPC 检查、打包、SHA-256 校验，跳过安装验收 |
| 推送到 `main`、手动验证 | 打包并校验三个目标，跳过安装验收 |
| 单独运行 Build | 打包、校验并上传所选产物，跳过安装验收 |
| 一键发布（含草稿和预发布） | 构建并校验 9 个包，Windows EXE 和 Linux DEB 还要通过安装验收才能发布 |

Windows 在一次性 GitHub 托管环境中检查用户目录和注册表后，再启动应用验证 IPC。快速模式从构建目录启动，日常打包从暂存目录启动，一键发布从安装目录启动。macOS 和 Ubuntu 通过带自检功能的构建验证启动与 IPC。AppImage、便携包和 Arch 包还会解压后检查宿主与主程序启动。

Windows、macOS 和 Ubuntu 共用[桌面构建步骤](../.github/workflows/desktop.yml)。Arch Linux 在对应架构的容器中使用 [PKGBUILD](arch/PKGBUILD) 和系统 Qt 构建。各构建任务的仓库权限只读，检出不保留凭证。单独构建和三平台验证都不会创建 Release、打标签或调用外部签名服务。

## 一键发布

1. 在 GitHub 的 **Actions** 页面选择 [Release（一键发布）](../.github/workflows/release.yml)，点击 **Run workflow**，选择要发布的分支。
2. 填写与根目录 `CMakeLists.txt` 版本一致的标签，例如 `v0.1.0`。支持 `v0.1.0-rc.1` 等后缀，预发布请同时勾选 `prerelease`。标题留空时使用标签，说明留空时由 GitHub 自动生成。
3. 默认勾选 `draft`，运行完成后在 **Releases** 检查草稿并手动发布。取消勾选会在验收通过后直接发布。可选的 `download_proxy` 仅在运行摘要中生成额外的下载链接。

工作流并行调用上述 6 个独立构建，按[发布清单](release.py)核对全部 9 个包的文件名、版本、架构和 SHA-256。缺包、多包或校验失败都会停止发布。Release 包含这 9 个软件包和一份合并的 `SHA256SUMS`。只有发布任务具有仓库写权限。新标签以本次运行的提交为目标。已有标签指向其他提交，或同名 Release 或草稿已存在时，工作流会停止，保留原有附件。公开发布前请核对[第三方说明](../THIRD_PARTY_NOTICES.md)和各平台的签名情况。

## 构建与验证

版本从主工程 `CMakeLists.txt` 读取。主程序和音乐源宿主的构建基线为 Qt 6.12.1、C++20。工作流安装 Qt Multimedia、Shader Tools、Qt 5 Compatibility 和平台依赖。Qt 必须包含与其配套的 FFmpeg。主程序与宿主测试均链接 OpenSSL Crypto。工作流构建宿主，运行 CTest、图标校验、主程序构建和打包。可为 `packaging/ci.py` 加上 `--components` 一并构建并测试应用 API、歌词界面扩展和音乐源。测试使用独立的临时目录和 `WANMUSIC_TEST_MODE=1`，不需要真实帐号、密钥或音乐服务。

| 系统 | 输出 | 标识和依赖 |
| --- | --- | --- |
| macOS arm64、x86_64 | DMG | `com.wanmusicproject.wanmusic`，macOS 14.4 部署目标，按架构从固定源码构建 OpenSSL 3.5.10 静态库 |
| Windows x64 | Inno Setup EXE | `WanMusicProject.WanMusic`，Qt LLVM-MinGW、MSYS2 CLANG64 OpenSSL 和 zlib |
| Ubuntu 24.04 amd64、arm64 | DEB、AppImage、tar.xz | `io.github.WanMusicProject.WanMusic`，系统 OpenSSL 3、zlib，arm64 仅构建 AppImage |
| Arch Linux、Arch Linux ARM | pkg.tar.zst | 使用发行版提供的 Qt、FFmpeg 和 OpenSSL，依赖见 PKGBUILD |

Linux 上 `packaging/ci.py` 和 `packaging/package.py` 默认生成 DEB。传入 `--package-format appimage` 使用 `squashfs-tools` 和 `desktop-file-utils` 打包，并下载校验固定版本的 AppImage 运行时。传入 `--package-format tar` 使用 `xz-utils` 生成便携包。Arch 本地构建请先准备 PKGBUILD 依赖和 Python，再以普通用户运行 `bash packaging/arch/ci-build.sh`。

在具备工作流依赖的干净检出中可运行 `python3 packaging/ci.py --qt-root "$HOME/Qt"`。Qt 根目录必须包含唯一匹配的 `6.12.1/<kit>`。macOS 需指定 `WAN_OPENSSL` 为独立 OpenSSL 安装前缀，Windows 需指定 `WAN_WINDOWS_DEPS` 为 CLANG64 前缀，并使用与 Qt 6.12.1 运行库匹配的 `Tools/llvm-mingw-20260602-ucrt-x86_64`。工作流会核对该 Windows 编译器归档的 SHA-256。在 macOS 上生成 Windows 便携预览的步骤见[交叉构建说明](../docs/WINDOWS_VALIDATION.md)。输出在 `build/dist`，重复打包请使用新输出目录。组件检查见[验证说明](../docs/VALIDATION.md)。

如已有干净的 Release 构建，可单独执行打包。以下示例使用 macOS 路径，主工程的 `build/local` 应已生成主程序和宿主，且 `BUILD_TESTING=OFF`、`WANMUSIC_ENABLE_UI_TESTS=OFF`。请为每次打包选择独立、空的暂存前缀和输出目录。

```sh
QT="$HOME/Qt/6.12.1/macos"
python3 packaging/package.py --build build/local --qt "$QT" \
    --output build/dist
(cd build/dist && shasum -a 256 -c SHA256SUMS)
```

独立发布前需通过可信渠道校验摘要。摘要本身无法证明发布者身份。

## 安装边界

- `WanMusicPluginHost` 必须与主程序同目录。macOS 放在 `WanMusic.app/Contents/MacOS`，Windows 放在每用户安装目录，DEB 放在 `/opt/wanmusic/bin`，Arch 放在 `/usr/bin`。AppImage 和便携包分别使用包内的 `usr/bin` 和 `bin`。宿主清理父进程环境，运行库必须能够通过系统路径、安装目录或相对 RPATH 解析。
- 安装包包含许可文件、桌面程序与宿主。打包前检查测试文件、音源清单、数据库、日志、证书私钥等是否误入构建树。
- Windows Inno 使用独立的 `D8F6E518-0B23-4F1F-9177-4417EC56D06D`。升级保持此 GUID，卸载清理安装文件、快捷方式及本应用创建的 AppUserModelId 值。卸载程序保留用户数据。macOS 使用 Applications 拖放安装，DEB 和 Arch 包使用系统包管理器安装。移除应用前如需清理帐号和插件数据，应在应用内退出帐号并卸载插件。
- 打包脚本检查主程序是否含验收驱动，并从暂存目录运行宿主帮助命令。macOS 和 Linux 的 CI 使用独立测试构建执行 API、IPC 自检。正式包仅通过外部脚本启动隔离的后台进程，检查两次 UI 重连和单实例转发。macOS 图形测试临时提供 Qt 离屏驱动，安装包仅保留 Cocoa。打包脚本不会挂载 DMG 或启动安装器。Windows 的应用启动检查见下节。
- AUR、Flatpak 和 MSIX 保留为手动备选方案。AUR 模板需先确认并指定 `WANMUSIC_SOURCE_URL`。旧的本地 `packaging/build-linux*.sh` 脚本仍可独立使用，其中 `build-linux.sh` 需要预先准备 linuxdeploy 和 linuxdeploy-plugin-qt。

## Windows 安装器验收

本地 `packaging/ci.py` 和 `packaging/package.py` 在 Windows 上只构建安装包、检查文件和运行宿主帮助命令。开发机不会因打包启动桌面应用或执行安装、卸载。可单独执行 `python packaging/windows/test_installer_gate.py`，它用临时文件和模拟调用测试拒绝条件与执行顺序。

仅一键发布工作流传入 `verify_install: true`，在 Windows 打包完成后运行[安装器验收](windows/installer_gate.py)。脚本要求 [GitHub 托管运行器](https://docs.github.com/en/actions/reference/workflows-and-actions/variables)、当前作业编号、尝试次数和工作区匹配，拒绝 Wine 和自托管运行器。发现已有注册项、安装目录、数据目录、快捷方式、运行进程或路径重定向时中止。只接受当前工作区中唯一且摘要匹配的 Inno 安装包。

1. 在运行器临时目录中，用同一 Inno 配方和本次生成的两个可执行文件构造精简的 0.0.0 测试基线。该基线模拟旧版安装记录，不代表测试过真实历史版本。
2. 升级到本次完整安装包，再同版重装。每次核对版本、安装位置、唯一卸载程序、开始菜单和桌面快捷方式、AppUserModelId 与图标路径。使用一次性用户配置目录中的随机标记核对数据保留。
3. 从已安装目录核对主程序不含验收驱动，运行宿主帮助并通过 Qt 离屏窗口验证进程间通信和单实例转发。随后只运行本次安装目录下已核对的卸载程序，确认文件、快捷方式和安装注册项消失且用户标记仍在。禁止重启或自动关闭其他应用。异常时交由一次性运行器回收环境，不执行来源不明的卸载命令。

## Linux DEB 安装验收

仅一键发布工作流在 Linux 打包后运行 [DEB 验收](linux/deb_gate.py)。该入口拒绝 root，只接受当前检出生成的唯一 `wanmusic_<版本>_amd64.deb`。先核对 SHA256SUMS、包名、版本、架构和归档成员，再交给 dpkg。控制归档只能含 control。维护脚本、触发器、路径越界、特殊设备和不安全链接都会使任务失败。

安装、同版重装和移除都由普通用户执行。[dpkg 的 --root、--admindir、--log 参数](https://manpages.debian.org/bookworm/dpkg/dpkg.1.en.html) 将文件、数据库和日志指向同一个新建临时目录。空数据库使用 `--force-not-root`、`--force-depends` 和 `--no-triggers`，只验收离线文件事务，不安装依赖、不更新系统桌面缓存。脚本检查两个 ELF 程序的架构、内容和可执行权限，核对桌面命令、图标和包状态。重装前删除测试根内的宿主文件，重装后检查它已恢复。移除后核对包内文件全部消失。用户资料、另一应用和其他桌面入口的标记应在三个步骤中始终保留。

本地执行 `python3 packaging/linux/test_deb_gate.py` 只测试内存归档和调用参数。

## 验证范围

DMG 使用临时 ad-hoc 签名。Homebrew OpenSSL 动态库可能要求比项目部署目标更高的 macOS，请在最低目标系统复测。打包检查不涵盖 Developer ID、公证、Authenticode、商店签名和实际音频输出。原生桌面的复核项见[验证说明](../docs/VALIDATION.md)。
