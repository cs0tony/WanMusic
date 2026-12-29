# Linux 构建与检查

准备开发工具与运行库，包括编译器、CMake、Ninja、Qt Base、Declarative、Multimedia、Shader Tools、Qt 5 Compatibility、Qt Test、Qt SQLite、FFmpeg、X11、zlib 和 OpenSSL。选择匹配目标发行版的 Qt 平台插件和音频服务。离屏检查需要本机回环、共享内存和当前用户独占的 `XDG_RUNTIME_DIR`。

按[构建步骤](../README.md)编译应用并运行[组件及生命周期测试](VALIDATION.md)。Ubuntu 的 DEB 生成与隔离安装见[打包说明](../packaging/README.md)。

## Alpine arm64 预览

在具备匹配运行库的 Alpine arm64 环境中执行，输出目录应尚不存在。使用支持 tar 解压过滤器的 Python 版本。

```sh
cmake --install build/local --prefix "$PWD/build/alpine-stage"
python3 packaging/linux/preview.py --prefix build/alpine-stage --output build/alpine-preview
```

[预览说明](../packaging/linux/PREVIEW.md)随包附带。测试脚本 `tests/linux_preview.py` 会检查摘要、目录结构和离屏启动。真机还需验证音频、窗口、托盘、快捷键与本地文件关联。不同架构、musl 与 glibc 的结果需分别记录。
