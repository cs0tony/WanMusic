#!/usr/bin/env bash
# Assemble the portable archive from the verified Linux runtime.
set -euo pipefail

stage=${1:?Expected the Linux staging directory}
output=${2:?Expected the output tar.xz path}
name=$(basename "$output" .tar.xz)
[[ "$name" == WanMusic-*-linux-"$(uname -m)" ]] || { echo "Unexpected archive name: $name" >&2; exit 1; }
repo=$(cd "$(dirname "$0")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT

root="$work/$name"
cp -a "$stage/opt/wanmusic" "$root"
cp "$stage/usr/share/icons/hicolor/512x512/apps/io.github.WanMusicProject.WanMusic.png" "$root/WanMusic.png"
cat > "$root/run.sh" <<'SH'
#!/bin/sh
set -eu
here=$(dirname "$(readlink -f "$0")")
unset QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH QML_IMPORT_PATH QML2_IMPORT_PATH
exec "$here/bin/WanMusic" "$@"
SH
chmod 755 "$root/run.sh"
cat > "$root/使用注意事项.txt" <<'TXT'
解压后进入目录运行 ./run.sh。移动便携包时请保留整个目录。
包内包含 Qt、FFmpeg 和音乐源宿主。系统需提供 OpenSSL 3、zlib 和桌面图形运行库。
音乐源插件需另行安装。
TXT

tar --sort=name --owner=0 --group=0 --numeric-owner -C "$work" -cf - "$name" | xz -T2 > "$work/archive.tar.xz"

# Launch the extracted copy from a different directory, without the build kit.
mkdir "$work/extracted"
tar -xJf "$work/archive.tar.xz" -C "$work/extracted"
app="$work/extracted/$name"
for file in WanMusic.png bin/qt.conf licenses/LICENSE licenses/NOTICE licenses/THIRD_PARTY_NOTICES.md; do
    [[ -s "$app/$file" ]] || { echo "Missing archive file: $file" >&2; exit 1; }
done
(
    cd "$work"
    unset LD_LIBRARY_PATH QT_PLUGIN_PATH QT_QPA_PLATFORM_PLUGIN_PATH QML_IMPORT_PATH QML2_IMPORT_PATH
    timeout 15 "$app/bin/WanMusicPluginHost" --help >/dev/null
    timeout 120 python3 "$repo/tests/lifecycle.py" "$app/run.sh"
)
mv "$work/archive.tar.xz" "$output"
