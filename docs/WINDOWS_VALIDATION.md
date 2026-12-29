# Windows 构建与检查

原生 Inno Setup 安装包及其一次性用户验收见[打包说明](../packaging/README.md)。交叉构建只检查二进制与 PE 导入，仍需在 Windows 上复验。

## 交叉构建 x64 预览

将 `CROSS` 设为绝对路径，准备 `llvm/bin`、`Qt/6.12.1/llvm-mingw_64`、`zlib` 和 `openssl`。OpenSSL Crypto 和 zlib 应为对应 Windows 工具链的静态库。`QT_HOST_PATH` 指向构建机同版本的 Qt。

构建 OpenSSL 时先将 `$CROSS/llvm/bin` 加到 PATH 首位，在独立目录运行以下命令。将源目录和构建目录的 `include/openssl` 合并到 `$CROSS/openssl/include/openssl`，将 `libcrypto.a` 放入 `$CROSS/openssl/lib/`。

```sh
CC=clang "$OPENSSL_SRC/Configure" mingw64 no-shared no-tests no-asm \
  --cross-compile-prefix=x86_64-w64-mingw32- --prefix=C:/openssl --libdir=lib
make -j4 build_libs
```

回到应用仓库根目录，使用新构建和输出目录。

```sh
cmake -S . -B build/win -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/windows-llvm-mingw.cmake" \
  -DWANMUSIC_CROSS_ROOT="$CROSS" -DQT_HOST_PATH="$HOME/Qt/6.12.1/macos" \
  -DOPENSSL_CRYPTO_LIBRARY="$CROSS/openssl/lib/libcrypto.a" \
  -DOPENSSL_INCLUDE_DIR="$CROSS/openssl/include" \
  -DZLIB_LIBRARY="$CROSS/zlib/lib/libzlibstatic.a" -DZLIB_INCLUDE_DIR="$CROSS/zlib/include" \
  -DBUILD_TESTING=OFF -DWANMUSIC_ENABLE_LTO=OFF -DWANMUSIC_SLIM_RUNTIME=OFF
cmake --build build/win --parallel 4
python3 packaging/windows/cross_preview.py --build build/win --output build/windows-preview \
  --qt "$CROSS/Qt/6.12.1/llvm-mingw_64" --llvm "$CROSS/llvm"
```

预览 ZIP 内的 `WanMusic.exe` 和 `WanMusicPluginHost.exe` 应在同一目录。原生 Windows 环境需检查音频、歌词界面、系统快捷键、窗口重连及插件加载。签名和安装程序验收单独记录。
