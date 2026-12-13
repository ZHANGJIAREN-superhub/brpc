#!/usr/bin/env bash
# 一键回归：重新交叉编译 + 依次在 QEMU/QNX 上运行全部测试程序。
#
# 为什么需要这个脚本：PowerShell 5 里 `wsl.exe -- bash -lc "..."` 的多层引号
# 容易被截断（表现为 unexpected EOF），把命令写成文件再执行最稳。
#
# 用法: bash scripts/run_all_qnx.sh
set -uo pipefail

ROOT=/mnt/d/task/brpc
cd "$ROOT"

bash scripts/build_bthread_core.sh

TESTS=(
    bthread_core_smoke
    bthread_mutex_cond_smoke
    bthread_timer_smoke
    bthread_stress
)

for t in "${TESTS[@]}"; do
    echo "===================== $t ====================="
    python3 scripts/qnx_run.py -b "build-qnx/$t" --run-timeout 300 || true
done
