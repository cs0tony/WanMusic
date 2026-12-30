# 验证入口

## 组件

从仓库根目录执行。使用同一套 Qt 工具和编译器，音乐源会话测试需要独立宿主。以下示例面向 macOS 与 Linux 的 Ninja 构建。

```sh
set -e
for component in plugin-host api cpp/extensions cpp/sources tests/local-metadata; do
    dir="build/check/$component"
    qt-cmake -S "$component" -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build "$dir" --parallel 4
    ctest --test-dir "$dir" --output-on-failure --no-tests=error
done
```

## 桌面应用

[默认构建](../README.md)关闭 `WANMUSIC_ENABLE_UI_TESTS`。在一次性用户环境执行下列命令，将 `BIN` 设为对应平台的可执行文件路径。脚本使用临时数据目录、独立 IPC 名称和 Qt 离屏平台插件，验证两次窗口创建、守护进程握手和单实例转发。

```sh
python3 tests/lifecycle.py "$BIN"
```

需要内置 API、IPC 自检或界面验收驱动时，请单独配置构建目录。将 `TEST_BIN` 设为下列构建生成的可执行文件路径。

```sh
qt-cmake -S . -B build/ui-tests -G Ninja -DCMAKE_BUILD_TYPE=Release -DWANMUSIC_ENABLE_UI_TESTS=ON
cmake --build build/ui-tests --parallel 4
python3 tests/lifecycle.py "$TEST_BIN" --self-tests
```

`tests/api-selfcheck.sh "$TEST_BIN"` 可单独执行 API 自检。`tests/smoke-stderr.sh "$BIN"` 只使用外部检查，默认每个窗口多观察 12 秒。打包始终使用关闭验收驱动的构建目录。

POSIX 环境可选用 `python3 tests/zero_platform.py "$BIN"` 验证本地播放、回环 WebDAV、队列持久化与重连。此项需 Python 的 `cbor2`、可用音频输出及本地回环网络。

## 随包许可

从仓库根目录生成许可材料，使用新的输出目录。核对实际安装目录中每份文件的名称和内容。独立宿主只安装自己相关的子集。

```sh
cmake -DWANMUSIC_LICENSE_DIR="$PWD/build/license-check" -P cmake/InstallLicenses.cmake
```

安装工作流见[打包说明](../packaging/README.md)。文件存在性检查不能替代授权核对，各组件的条款、来源与发布检查见[第三方组件与来源](../THIRD_PARTY_NOTICES.md)。

## 手工复核

- 在实际桌面检查标题栏、窗口关闭与唤回、歌词滚动与进度跳转、前台和系统快捷键。
- 使用测试账户按音源能力验证登录、搜索、播放和下载。单独检查歌词界面安装、切换及卸载。
- 分发前在目标系统检查安装、卸载、用户数据保留、运行库、音频输出和系统签名。

另见[打包验收](../packaging/README.md)、[Linux](LINUX_VALIDATION.md) 与 [Windows](WINDOWS_VALIDATION.md)。
