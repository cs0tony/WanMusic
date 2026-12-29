#!/usr/bin/env bash
# Prepare a disposable native Arch container with the checkout mounted read-only.
set -euo pipefail
cd /workspace/packaging/arch
[[ $(uname -m) == "${EXPECTED_ARCH:?}" ]] || { echo "Expected a native $EXPECTED_ARCH runner" >&2; exit 1; }
case "$EXPECTED_ARCH" in
    x86_64) keyring=archlinux ;;
    aarch64) keyring=archlinuxarm ;;
    *) exit 1 ;;
esac

# Resolve dependency names from the same recipe makepkg will use, as the build user.
id builder &>/dev/null || useradd -m builder
deps=$(runuser -u builder -- bash -euc '
    source ./PKGBUILD
    printf "%s\n" "${depends[@]%%[<>=]*}" "${makedepends[@]%%[<>=]*}"
')
mapfile -t packages <<<"$deps"
pacman-key --init
pacman-key --populate "$keyring"

# Some container kernels block Landlock or seccomp. Retry only the affected
# download restrictions for this container, keeping package signatures required.
sandbox=()
if ! LC_ALL=C pacman -Sy --needed --noconfirm "$keyring-keyring" 2>&1 | tee /tmp/pacman-sync.log; then
    grep -qi 'Landlock' /tmp/pacman-sync.log && sandbox+=(--disable-sandbox-filesystem)
    grep -qi 'seccomp' /tmp/pacman-sync.log && sandbox+=(--disable-sandbox-syscalls)
    (( ${#sandbox[@]} )) || exit 1
    pacman -Sy --needed --noconfirm "${sandbox[@]}" "$keyring-keyring"
fi
pacman -Su --needed --noconfirm "${sandbox[@]}" python "${packages[@]}"

chown builder /out
exec runuser -u builder -- bash ci-build.sh /out
