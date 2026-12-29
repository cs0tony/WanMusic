#!/usr/bin/env bash
# Modified for WanMusic.
# Build a local AppImage from a verified Qt kit and linuxdeploy binaries.
set -euo pipefail
cd "$(dirname "$0")/.."
case "$(uname -m)" in
    x86_64) arch=x86_64; kit=gcc_64 ;;
    aarch64|arm64) arch=aarch64; kit=gcc_arm64 ;;
    *) echo 'Unsupported Linux CPU' >&2; exit 1 ;;
esac
qt="${QT_PREFIX:-$HOME/Qt/6.12.1/$kit}"
tools="${LINUXDEPLOY_DIR:-$PWD/packaging/tools}"
deploy="$tools/linuxdeploy-$arch.AppImage"
export QMAKE="$qt/bin/qmake"
for exe in "$QMAKE" "$deploy" "$tools/linuxdeploy-plugin-qt-$arch.AppImage"; do
    if [[ ! -x "$exe" ]]; then
        echo "Required executable missing: $exe" >&2
        exit 1
    fi
done
mkdir -p build
work=$(mktemp -d "$PWD/build/appimage-$arch.XXXXXX")
appdir="$work/AppDir"
id=io.github.WanMusicProject.WanMusic
cmake -S . -B "$work/build" -G Ninja -DCMAKE_PREFIX_PATH="$qt" \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DWANMUSIC_ENABLE_UI_TESTS=OFF -DWANMUSIC_FFMPEG_USE_QT=ON \
    -DWANMUSIC_ENABLE_LTO=OFF -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "$work/build"
DESTDIR="$appdir" cmake --install "$work/build"
# Keep build output and user data out of the QML module scan.
mkdir "$work/scan"
cp -R components layout lyricsui "$work/scan/"
cp widgets/shell/LyricShellPage.qml "$work/scan/"
export QML_SOURCES_PATHS="$work/scan"
export EXTRA_QT_MODULES="multimedia;sql;shadertools;concurrent"
export QT_QPA_PLATFORM=minimal
export OUTPUT="$work/WanMusic-$arch.AppImage"
for folder in platforms xcbglintegrations egldeviceintegrations platforminputcontexts; do
    if [[ -d "$qt/plugins/$folder" ]]; then
        mkdir -p "$appdir/usr/plugins"
        cp -a "$qt/plugins/$folder" "$appdir/usr/plugins/"
    fi
done
if [[ -n "${FCITX5_QT_PLUGIN:-}" ]]; then
    mkdir -p "$appdir/usr/plugins/platforminputcontexts"
    cp "$FCITX5_QT_PLUGIN" "$appdir/usr/plugins/platforminputcontexts/"
fi
"$deploy" --appdir "$appdir" \
    --executable "$work/build/bin/WanMusic" \
    --executable "$work/build/bin/WanMusicPluginHost" \
    --desktop-file "$appdir/usr/share/applications/$id.desktop" \
    --icon-file "$appdir/usr/share/icons/hicolor/256x256/apps/$id.png" \
    --plugin qt --output appimage
sha256sum "$OUTPUT"
