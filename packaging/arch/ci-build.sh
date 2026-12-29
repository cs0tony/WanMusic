#!/usr/bin/env bash
# Modified for WanMusic.
# Run as an unprivileged user inside a prepared Arch build container.
set -euo pipefail
if (( EUID == 0 )); then
    echo 'Run makepkg as an unprivileged user with the dependencies from PKGBUILD installed.' >&2
    exit 1
fi
cd "$(dirname "$0")"
mkdir -p ../../build
PKGDEST="$(mktemp -d "$PWD/../../build/arch.XXXXXX")"
export PKGDEST
makepkg --cleanbuild --clean --noconfirm
shopt -s nullglob
packages=("$PKGDEST"/wanmusic-*.pkg.tar.*)
[[ ${#packages[@]} == 1 ]]
package=${packages[0]}
files=$(bsdtar -tf "$package")
for name in usr/bin/WanMusic usr/bin/WanMusicPluginHost \
    usr/share/applications/io.github.WanMusicProject.WanMusic.desktop \
    usr/share/metainfo/io.github.WanMusicProject.WanMusic.metainfo.xml \
    usr/share/icons/hicolor/512x512/apps/io.github.WanMusicProject.WanMusic.png \
    usr/share/licenses/wanmusic/LICENSE; do
    grep -Fxq "$name" <<<"$files"
done
if command -v namcap >/dev/null; then
    namcap "$package"
fi
sha256sum "$package"
