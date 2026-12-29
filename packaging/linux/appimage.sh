#!/usr/bin/env bash
# Assemble a type 2 AppImage from the already verified Linux runtime.
set -euo pipefail

stage=${1:?Expected the Linux staging directory}
output=${2:?Expected the output AppImage path}
arch=$(uname -m)
case "$arch" in
    x86_64)  sha=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d ;;
    aarch64) sha=00cbdfcf917cc6c0ff6d3347d59e0ca1f7f45a6df1a428a0d6d8a78664d87444 ;;
    *) echo "Unsupported architecture: $arch" >&2; exit 1 ;;
esac
[[ "$output" == *-linux-"$arch".AppImage ]] || { echo "Unexpected AppImage name: $output" >&2; exit 1; }

repo=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
appdir="$work/AppDir"
id=io.github.WanMusicProject.WanMusic

# Keep bin, lib, plugins and qml together so the existing rpaths and qt.conf still apply.
mkdir "$appdir"
cp -a "$stage/opt/wanmusic" "$appdir/usr"
cp -a "$stage/usr/share" "$appdir/usr/"
ln -s "usr/share/applications/$id.desktop" "$appdir/$id.desktop"
ln -s "usr/share/icons/hicolor/256x256/apps/$id.png" "$appdir/$id.png"
ln -s "$id.png" "$appdir/.DirIcon"
desktop-file-validate "$appdir/$id.desktop"
cat > "$appdir/AppRun" <<'SH'
#!/bin/sh
set -eu
here=$(dirname "$(readlink -f "$0")")
export XDG_DATA_DIRS="$here/usr/share:${XDG_DATA_DIRS:-/usr/local/share:/usr/share}"
unset QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH QML_IMPORT_PATH QML2_IMPORT_PATH
exec "$here/usr/bin/WanMusic" "$@"
SH
chmod 755 "$appdir/AppRun"

fetch() {
    curl --fail --silent --show-error --location --retry 3 --retry-all-errors \
        --proto '=https' --connect-timeout 15 --max-time 120 "$1" -o "$2"
    printf '%s  %s\n' "$3" "$2" | sha256sum --check -
}

tag=20251108
fetch "https://github.com/AppImage/type2-runtime/releases/download/$tag/runtime-$arch" "$work/runtime" "$sha"
fetch "https://raw.githubusercontent.com/AppImage/type2-runtime/$tag/LICENSE" \
    "$appdir/usr/licenses/AppImage-runtime.txt" aa154fc9070614bbe7921f89db11efd1dba7a1f3a41685958110e2230f9c0ca1

mksquashfs "$appdir" "$work/image.squashfs" -noappend -all-root -comp zstd -no-progress -processors 2
cat "$work/runtime" "$work/image.squashfs" > "$work/WanMusic.AppImage"
chmod 755 "$work/WanMusic.AppImage"

# Exercise the embedded runtime, launcher and plugin host without mounting FUSE.
(
    cd "$work"
    ./WanMusic.AppImage --appimage-extract > /dev/null
    app="$work/squashfs-root"
    for file in .DirIcon "$id.desktop" usr/bin/qt.conf usr/licenses/{LICENSE,NOTICE,THIRD_PARTY_NOTICES.md}; do
        [[ -s "$app/$file" ]] || { echo "Missing AppImage file: $file" >&2; exit 1; }
    done
    unset LD_LIBRARY_PATH QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH QML_IMPORT_PATH QML2_IMPORT_PATH
    timeout 15 "$app/usr/bin/WanMusicPluginHost" --help >/dev/null
    timeout 120 python3 "$repo/tests/lifecycle.py" "$app/AppRun"
)
mv "$work/WanMusic.AppImage" "$output"
