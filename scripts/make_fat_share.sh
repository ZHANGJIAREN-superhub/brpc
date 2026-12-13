#!/usr/bin/env bash
# 创建一块“超级软盘”式 FAT16 镜像（无分区表），并把指定文件放入根目录。
# 用法: make_fat_share.sh <源文件> [输出镜像] [卷名]
set -euo pipefail

SRC="${1:?usage: make_fat_share.sh <file> [img] [label]}"
IMG="${2:-/tmp/qnx-share.img}"
LABEL="${3:-QNXSHARE}"

for t in mkfs.vfat mcopy; do
    command -v "$t" >/dev/null 2>&1 || { echo "missing tool: $t" >&2; exit 1; }
done

rm -f "$IMG"
dd if=/dev/zero of="$IMG" bs=1M count=32 status=none
mkfs.vfat -F 16 -n "$LABEL" "$IMG" >/dev/null
mcopy -i "$IMG" "$SRC" "::$(basename "$SRC")"
echo "--- $IMG ---"
mdir -i "$IMG" ::
