#!/usr/bin/env bash
# Modified for WanMusic.
set -euo pipefail
case "$(uname -m)" in
    aarch64|arm64) exec bash "$(dirname "$0")/build-linux.sh" ;;
    *) echo 'Build ARM64 AppImages on an ARM64 machine.' >&2; exit 1 ;;
esac
