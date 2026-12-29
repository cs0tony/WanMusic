#!/usr/bin/env bash
# Modified for WanMusic.
# 与打包自检共用实际 Widgets 窗口与守护进程的隔离启动路径。
set -euo pipefail
if [[ -z "${1:-}" || ! -x "$1" ]]; then
    echo "用法: $0 <可执行文件路径> [运行秒数]" >&2
    exit 2
fi
exec python3 "$(dirname "$0")/lifecycle.py" "$1" "${2:-12}"
