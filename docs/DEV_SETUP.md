# 开发环境准备

各平台从源码开发所需工具与依赖的安装指引。构建与启动命令见 [README](../README.md#从源码构建)，测试入口见[验证说明](VALIDATION.md)，本地复现 CI 打包见[打包说明](../packaging/README.md)。

## 通用要求

| 依赖 | 版本与说明 |
| --- | --- |
| C++20 编译器 | Windows 用 LLVM-MinGW（见下），macOS 用 Clang，Linux 用 GCC |
| CMake | 3.22 或以上 |
| Ninja | 全平台生成器 |
| Qt | 6.11 或以上，打包基线 6.12.1；除 Base 和 Declarative 外需 Multimedia、Shader Tools、Qt 5 Compatibility |
| OpenSSL Crypto | 1.1.1 或以上，主程序与宿主均链接 |
| zlib | 读取插件压缩包 |
| Python 3 | 运行测试与打包脚本 |

QWindowKit、TagLib 与 FFmpeg 开发文件已随仓库内嵌（来源见 [BASELINE](BASELINE.md)），正常构建无需联网拉取。

仓库自带 justfile：`just b` 构建、`just r` 运行、`just clean` 清理；`just` 本身可选，等效 cmake 命令见 README。

### 安装 Qt：pipx + aqtinstall（全平台一致，推荐）

Qt 本体推荐用 aqtinstall 命令行安装（CI 即如此），三平台只差 host 与 arch 两个参数（pipx 自身可用 winget/scoop/brew/apt 安装）：

```sh
pipx install aqtinstall
aqt install-qt windows desktop 6.12.1 win64_llvm_mingw -O C:/Qt -m qtmultimedia qtshadertools qt5compat
aqt install-qt mac     desktop 6.12.1 clang_64       -O ~/Qt -m qtmultimedia qtshadertools qt5compat
aqt install-qt linux   desktop 6.12.1 linux_gcc_64   -O ~/Qt -m qtmultimedia qtshadertools qt5compat
```

`-O` 是 Qt 根目录：Windows 建议 `C:/Qt`（与 CMakePresets.json 的路径一致），其余平台 `~/Qt`；套件分别落在 `C:/Qt/6.12.1/llvm-mingw_64`、`~/Qt/6.12.1/macos`、`~/Qt/6.12.1/gcc_64`。aqt 只装 Qt 套件本身，不含图形安装器的 Tools（Ninja、编译器），各平台章节单独说明。偏好图形界面也可改用[官方安装器](https://www.qt.io/download-qt-installer)，组件勾选相同。

## Windows

工具链与 CI 同源：LLVM-MinGW 编译器 + Qt 的 llvm-mingw_64 套件（Qt 库），MSYS2 CLANG64 提供 OpenSSL 与 zlib。

1. Qt 套件按上文 aqt 方式安装到 `C:/Qt`（host/arch：`windows` / `win64_llvm_mingw`）。
2. 补齐 aqt 不包含的 Tools：
   - Ninja：`pipx install ninja`；
   - LLVM-MinGW 编译器：从 [llvm-mingw releases](https://github.com/mstorsjo/llvm-mingw/releases) 下载 CI 锁定的 `llvm-mingw-20260602-ucrt-x86_64`，解压到 `C:/Qt/Tools/llvm-mingw1706_64`——保持该目录名，preset 里的 PATH 与编译器路径无需改动。已装图形安装器 Tools 的可直接沿用。
3. OpenSSL 三选一：

| 方案 | 安装方式 | 说明 |
| --- | --- | --- |
| A. MSYS2 CLANG64 包（推荐，CI 同款） | `pacman -S mingw-w64-clang-x86_64-openssl mingw-w64-clang-x86_64-zlib` | 动态链接；OpenSSL 3.x 随 pacman 持续更新 |
| B. 源码自编静态 | 见下节 | 与 macOS 打包基线一致的 3.5.10 静态库，一次构建长期使用 |
| C. Qt MinGW 工具链附带 | 安装器勾选 MinGW 13.1.0，用 `C:/Qt/Tools/mingw1310_64/opt` | OpenSSL 1.1.1k（2021，已停止维护），应急用 |

`win-llvm-mingw-release` preset 已内置方案 B 的静态路径（仓库维护者环境，`C:/Develop/openssl-mingw`），开箱即可 configure 成功。其他机器或改用其他方案时，用命令行 `-D` 覆盖 preset 里的同名值（命令行 `-D` 优先）：

```sh
# 方案 A（动态，zlib 同目录顺便指定，跳过 CMake 的其他查找）
cmake --preset win-llvm-mingw-release -DOPENSSL_ROOT_DIR=C:/msys64/clang64 -DZLIB_ROOT=C:/msys64/clang64
# 方案 C
cmake --preset win-llvm-mingw-release -DOPENSSL_ROOT_DIR=C:/Qt/Tools/mingw1310_64/opt
```

`-D` 覆盖值会写入 `build/win-llvm-mingw-release/CMakeCache.txt`，此后 `just b` 无需重复携带；`just clean` 删除缓存后，configure 回到 preset 内置的默认值。

方案 A 动态链接，运行时需要 `clang64/bin` 里的 `libcrypto-3-x64.dll`：开发期把该目录加入 PATH，或拷到可执行文件旁。CI 分别以 PATH（packaging/ci.py）和打包拷贝（packaging/package.py）处理同一件事。方案 B 静态链接，无运行时 DLL。

### 方案 B：源码自编 OpenSSL（一次性，约 10 分钟）

在 Git Bash 或 MSYS2 终端执行。perl 必须用 MSYS2 全量版（Git Bash 自带的精简版缺 OpenSSL Configure 所需模块）。版本与 CI 在 macOS 上构建的一致：

```sh
curl -LO https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz
# 与发布页 .sha256 比对（当前为 809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03）
sha256sum openssl-3.5.10.tar.gz
tar -xzf openssl-3.5.10.tar.gz && cd openssl-src
export PATH="/c/Qt/Tools/llvm-mingw1706_64/bin:/c/msys64/usr/bin:$PATH"
perl Configure mingw64 no-shared no-tests --prefix=C:/Develop/openssl-mingw --libdir=lib
make -j8 && make install_sw
```

若 `make` 在 `.rc` 资源目标报 `Unable to create temp file`，是 PATH 里其他 MinGW 发行版的 windres 抢先所致（本仓库开发时实际踩过）：用 LLVM-MinGW 自带的资源编译器补出对应 `.res.obj` 后继续 `make`，例如：

```sh
x86_64-w64-mingw32-windres -Iinclude -Iproviders/implementations/include -Iproviders/common/include \
  --target=pe-x86-64 -o providers/legacy-dso-legacy.res.obj providers/legacy.rc
# apps 下还有一份 openssl.rc（需 -Iapps/include），同法处理
```

同理，不要把独立安装的 MinGW 发行版加入 PATH 首位，避免 configure 或 make 选错编译器、资源编译器。

## macOS

1. Xcode Command Line Tools：`xcode-select --install`；
2. aqt 安装 Qt（host/arch：`mac` / `clang_64`，通用套件自带 FFmpeg 动态库），套件位于 `~/Qt/6.12.1/macos`；
3. OpenSSL：开发期 `brew install openssl@3` 即可；打包需要静态库时，按[打包说明](../packaging/README.md)从源码构建 3.5.10 并以 `WAN_OPENSSL` 指定（CI 在 macOS 上即采用此方式）。

```sh
cmake --preset mac-clang-release -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.1/macos"
# 若 brew 的 OpenSSL 未被找到，显式指定：
cmake --preset mac-clang-release -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.1/macos" \
  -DOPENSSL_ROOT_DIR="$(brew --prefix openssl)"
```

## Linux

发行版仓库的 Qt 通常低于 6.11（如 Ubuntu 24.04 只有 6.4.2），Qt 本体按上文 aqt 方式安装（host/arch：`linux` / `linux_gcc_64`，套件位于 `~/Qt/6.12.1/gcc_64`）；系统包只补编译器、FFmpeg 开发库与图形相关依赖。以 Ubuntu/Debian 为例（包名与 CI 一致）：

```sh
sudo apt-get install -y --no-install-recommends \
  build-essential cmake ninja-build pkg-config \
  libssl-dev zlib1g-dev \
  libavcodec-dev libavformat-dev libavutil-dev libswresample-dev \
  libxcb1-dev libxcb-icccm4-dev libxcb-keysyms1-dev libxcb-image0-dev \
  libxcb-shm0-dev libxcb-util-dev libxcb-cursor-dev libxcb-randr0-dev \
  libxcb-shape0-dev libxcb-xinerama0-dev libxcb-xkb-dev libxkbcommon-dev \
  libxkbcommon-x11-dev libgl1-mesa-dev libegl1-mesa-dev libpulse-dev
```

FFmpeg 走 pkg-config 使用系统开发包。构建时把 CMake 指向 Qt（或安装 qt-cmake 后按 README 使用）：

```sh
cmake -S . -B build/local -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$HOME/Qt/6.12.1/gcc_64" -DWANMUSIC_ENABLE_LTO=OFF
cmake --build build/local --parallel 4
```

打包相关的额外包（patchelf、dpkg-dev、xz-utils、squashfs-tools、desktop-file-utils、extra-cmake-modules、dbus）仅打包需要，见[打包说明](../packaging/README.md)。

## 构建后验证

确认依赖齐全的最快方式是跑一次离屏生命周期测试（双会话启动、单实例转发）。Windows 示例（插件路径换成自己的 Qt 套件；构建目录的精简部署不含 offscreen 插件）：

```sh
QT_QPA_PLATFORM_PLUGIN_PATH="C:/Qt/6.12.1/llvm-mingw_64/plugins/platforms" \
QT_PLUGIN_PATH="C:/Qt/6.12.1/llvm-mingw_64/plugins" \
QML_IMPORT_PATH="C:/Qt/6.12.1/llvm-mingw_64/qml" \
python tests/lifecycle.py build/win-llvm-mingw-release/bin/WanMusic.exe
# 期望输出：PASS: two Widgets sessions, single-instance forwarding
```

组件级测试、进程自检与各平台注意事项见[验证说明](VALIDATION.md)。日常双击启动构建目录里的 exe 若报「no Qt platform plugin could be initialized」，是精简部署的环境问题而非构建损坏，优先用 `just r` 或上述带插件路径的方式运行。
