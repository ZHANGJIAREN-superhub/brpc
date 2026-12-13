#!/usr/bin/env bash
# QEMU 启动 QNX x86_64 镜像（Linux / WSL 版，优先 KVM 加速）
# 用法：
#   bash scripts/run_qemu.sh -i qnx.img                 # 从磁盘镜像启动
#   bash scripts/run_qemu.sh -k ifs.bin                 # 直接加载 IFS 镜像
#   bash scripts/run_qemu.sh -i qnx.img -d              # 暂停启动，等待 gdb 连接
#   bash scripts/run_qemu.sh -i qnx.img -m 4096 -s 8 -N # 4G 内存 / 8 核 / 开网卡
# 退出：Ctrl-A 再按 X
set -euo pipefail

IMG=""
KERNEL=""
MEM=2048
CPU=4
DEBUG=0
NET=0

usage() {
    sed -n '2,7p' "$0" | sed 's/^# \{0,1\}//'
    exit 1
}

while getopts "i:k:m:s:dNh" opt; do
    case "$opt" in
        i) IMG=$OPTARG ;;
        k) KERNEL=$OPTARG ;;
        m) MEM=$OPTARG ;;
        s) CPU=$OPTARG ;;
        d) DEBUG=1 ;;
        N) NET=1 ;;
        *) usage ;;
    esac
done

if [ -z "$IMG" ] && [ -z "$KERNEL" ]; then
    usage
fi
if [ -n "$IMG" ] && [ ! -f "$IMG" ]; then
    echo "镜像不存在: $IMG"
    exit 1
fi
if [ -n "$KERNEL" ] && [ ! -f "$KERNEL" ]; then
    echo "IFS 不存在: $KERNEL"
    exit 1
fi

QEMU=${QEMU:-qemu-system-x86_64}
if ! command -v "$QEMU" >/dev/null 2>&1; then
    echo "未找到 qemu-system-x86_64，请 sudo apt install -y qemu-system-x86"
    exit 1
fi

ACCEL=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL=(-enable-kvm -cpu host)
    echo "[i] 使用 KVM 硬件加速"
else
    echo "[!] /dev/kvm 不可用，退回 TCG 软件模拟（较慢）"
fi

ARGS=(-m "$MEM" -smp "$CPU" "${ACCEL[@]}" -nographic)
if [ -n "$IMG" ]; then
    case "$IMG" in
        *.qcow2) IMG_FMT=qcow2 ;;
        *)       IMG_FMT=raw ;;
    esac
    ARGS+=(-drive "file=$IMG,format=$IMG_FMT,if=ide")
fi
if [ -n "$KERNEL" ]; then
    ARGS+=(-kernel "$KERNEL")
fi
if [ "$NET" -eq 1 ]; then
    ARGS+=(-netdev user,id=net0 -device e1000,netdev=net0)
fi
if [ "$DEBUG" -eq 1 ]; then
    ARGS+=(-S -gdb tcp::1234)
    echo "[i] 已暂停，gdb 连接方式：ntox86_64-gdb <binary> -ex 'target remote :1234'"
fi

echo "[i] $QEMU ${ARGS[*]}"
exec "$QEMU" "${ARGS[@]}"
