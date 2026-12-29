#!/usr/bin/env bash
# Modified for WanMusic.
# Run as an unprivileged user inside a prepared Arch build container.
set -euo pipefail
if (( EUID == 0 )); then
    echo 'Run makepkg as an unprivileged user with the dependencies from PKGBUILD installed.' >&2
    exit 1
fi
cd "$(dirname "$0")"
source ./PKGBUILD
if [[ $# -gt 0 ]]; then
    dest=$(realpath "$1")
else
    mkdir -p "$_repo_root/build"
    dest=$(mktemp -d "$_repo_root/build/arch.XXXXXX")
fi

# Keep all makepkg writes outside the checkout and use zstd on both architectures.
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
export BUILDDIR="$work" SRCDEST="$work" SRCPKGDEST="$work" LOGDEST="$work" PKGDEST="$dest"
PKGEXT=.pkg.tar.zst makepkg --cleanbuild --clean --noconfirm

machine=$(uname -m)
package="$pkgname-$pkgver-$pkgrel-$machine.pkg.tar.zst"
tree="$work/unpacked"
mkdir "$tree"
bsdtar -xf "$dest/$package" -C "$tree"
for field in "pkgname = $pkgname" "pkgver = $pkgver-$pkgrel" "arch = $machine"; do
    grep -Fx "$field" "$tree/.PKGINFO" || { echo "Expected metadata: $field" >&2; exit 1; }
done
for binary in "$tree"/usr/bin/{WanMusic,WanMusicPluginHost}; do
    elf=$(LC_ALL=C readelf -h "$binary" | awk -F: '/Machine:/ { sub(/^[[:space:]]+/, "", $2); print $2 }')
    case "$machine:$elf" in
        x86_64:"Advanced Micro Devices X86-64"|aarch64:AArch64) ;;
        *) echo "Unexpected architecture for $binary: $elf" >&2; exit 1 ;;
    esac
done
id=io.github.WanMusicProject.WanMusic
for name in "applications/$id.desktop" "metainfo/$id.metainfo.xml" \
    icons/hicolor/{16x16,24x24,32x32,48x48,64x64,128x128,256x256,512x512}/apps/"$id.png" \
    licenses/wanmusic/{LICENSE,NOTICE,THIRD_PARTY_NOTICES.md}; do
    [[ -s "$tree/usr/share/$name" ]] || { echo "Missing package file: $name" >&2; exit 1; }
done

python3 -I - "$tree" <<'PY'
from pathlib import Path
import runpy
import sys

package = runpy.run_path('../package.py')
tree = Path(sys.argv[1])
package['audit'](tree)
package['smoke'](tree / 'usr/bin')
PY

cd "$dest"
if command -v namcap >/dev/null; then
    namcap "$package"
fi
sha256sum "$package" | tee SHA256SUMS
echo "$dest/$package"
