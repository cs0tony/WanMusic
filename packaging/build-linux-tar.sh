#!/usr/bin/env bash
# Modified for WanMusic.
# ============================================================
# WanMusic - Linux tar 便携包 一键打包（本地用）
#
# 本地手动打包。
#   1) 用 Qt 6.12.1（aqt，自带 FFmpeg 9.0.2）配置并构建全部目标
#   2) 组装主程序、音乐源宿主、运行库、许可文本与启动脚本
#   3) 把构建机绝对 RPATH 规整成 $ORIGIN，打成 tar.xz
#
# 用法:  bash packaging/build-linux-tar.sh
# 产物:  WanMusic-linux-<架构>.tar.xz
#        解压后进目录 ./run.sh 即可运行（目标机器需 Qt 6.12+）
# ============================================================
set -euo pipefail

QT_VERSION="${QT_VERSION:-6.12.1}"
QT_DIR="${QT_DIR:-${HOME}/Qt}"
QT_PREFIX="${QT_DIR}/${QT_VERSION}/gcc_64"
BUILD_DIR="${BUILD_DIR:-build}"
ARCH="$(uname -m)"
NAME="WanMusic-linux-${ARCH}"
PACKAGE="${NAME}.tar.xz"

echo "============================================="
echo " WanMusic Linux tar 便携包"
echo " Qt: ${QT_VERSION}  架构: ${ARCH}"
echo "============================================="

# ---------- 0. 环境检查 ----------
MISSING=""
for c in cmake patchelf tar file; do
    command -v "$c" >/dev/null 2>&1 || MISSING="$MISSING $c"
done
if [ -n "$MISSING" ]; then
    echo "!! 缺少命令:${MISSING}"
    echo "   Arch:  sudo pacman -S --needed openssl zlib cmake ninja patchelf tar file"
    echo "   Debian: sudo apt install libssl-dev zlib1g-dev cmake ninja-build patchelf tar file"
    exit 1
fi
[ -e "${QT_PREFIX}/lib/libavcodec.so.63" ] || {
    echo "!! 没在 ${QT_PREFIX} 找到 Qt 自带的 FFmpeg（libavcodec.so.63）"
    echo "   这个包要求 Qt 6.12+ 且带 FFmpeg 9.0.2；用 aqt 装一个："
    echo "     python3 -m aqt install-qt linux desktop ${QT_VERSION} linux_gcc_64 \\"
    echo "       -O ${QT_DIR} -m qtmultimedia qtshadertools qt5compat"
    exit 1
}

# ---------- 1. 配置 + 构建 ----------
echo "==> [1/4] 构建（全部目标）..."
# -DWANMUSIC_FFMPEG_USE_QT=ON 让产物绑到 Qt 自带的 FFmpeg（libavcodec.so.63 = 9.0.2），
# 音频后端与 Qt 套件保持一致。
# 不加这个开关时会退回系统 ffmpeg（要求就变成系统那个版本了）。
cmake -B "${BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE=Release -DWANMUSIC_ENABLE_UI_TESTS=OFF \
    -DCMAKE_PREFIX_PATH="${QT_PREFIX}" \
    -DWANMUSIC_FFMPEG_USE_QT=ON
cmake --build "${BUILD_DIR}" -j"$(nproc)"

# ---------- 2. 组装 ----------
echo "==> [2/4] 组装 ${NAME}/ ..."
mkdir "${NAME}"
mkdir -p "${NAME}/bin" "${NAME}/licenses"
cp "${BUILD_DIR}/bin/WanMusic" "${BUILD_DIR}/bin/WanMusicPluginHost" "${NAME}/bin/"
cmake "-DWANMUSIC_LICENSE_DIR=$PWD/${NAME}/licenses" -P cmake/InstallLicenses.cmake

# Qt 自带的 FFmpeg 运行库 + 它们依赖的 Qt FFmpeg stub（libQt6FFmpegStub-*）必须随包带。
# 用 -DWANMUSIC_FFMPEG_USE_QT=ON 时主程序直接链 libavcodec.so.63；少了 stub 会在用户机器上报
#   libQt6FFmpegStub-va.so.2: cannot open shared object file
QT_LIBDIR="${QT_PREFIX}/lib"
for f in "${QT_LIBDIR}"/libav*.so.* "${QT_LIBDIR}"/libsw*.so.* "${QT_LIBDIR}"/libQt6FFmpegStub-*.so*; do
    [ -e "$f" ] || continue
    cp -a "$f" "${NAME}/bin/"
done

cp packaging/run.sh "${NAME}/run.sh"
chmod +x "${NAME}/run.sh"
cp packaging/使用注意事项.txt "${NAME}/使用注意事项.txt"

# ---------- 3. 清掉构建机绝对路径 ----------
echo "==> [3/4] 规整 RPATH → \$ORIGIN ..."
PATCHED=0
while IFS= read -r f; do
    [ -f "$f" ] || continue
    if file -b "$f" 2>/dev/null | grep -q '^ELF'; then
        patchelf --set-rpath '$ORIGIN' "$f" 2>/dev/null && PATCHED=$((PATCHED + 1)) || true
    fi
done < <(find "${NAME}" -type f \( -name '*.so' -o -name '*.so.*' -o -name 'WanMusic*' \) 2>/dev/null)
echo "    已处理 ${PATCHED} 个 ELF"

# ---------- 4. 打包 ----------
echo "==> [4/4] 打 tar.xz ..."
# Core removes LD_LIBRARY_PATH before launching helpers. Keep the host's Qt
# network and core libraries resolvable in the package as well.
for lib in libQt6Core.so.6 libQt6Network.so.6; do
    cp -L "${QT_LIBDIR}/${lib}" "${NAME}/bin/"
    patchelf --set-rpath '$ORIGIN' "${NAME}/bin/${lib}"
done
for lib in "${QT_LIBDIR}"/libicu*.so.*; do
    [ -e "$lib" ] || continue
    cp -a "$lib" "${NAME}/bin/"
done
tar -cJf "${PACKAGE}" "${NAME}"
ls -lh "${PACKAGE}"
du -sh "${NAME}"

echo "============================================="
echo " ✅ 完成: ${PACKAGE}"
echo "    试运行: tar -xf ${PACKAGE} && cd ${NAME} && ./run.sh"
echo "============================================="
