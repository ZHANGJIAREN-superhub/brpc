#!/usr/bin/env bash
# 交叉编译 Phase 1 上下文切换测试（QNX x86_64）
# 用法: bash scripts/build_context_test.sh
set -euo pipefail

ROOT=/mnt/d/task/brpc
BUILD="$ROOT/build-qnx"
mkdir -p "$BUILD"

# shellcheck disable=SC1091
source "$HOME/qnx800/qnxsdp-env.sh" >/dev/null 2>&1 || true

if ! command -v q++ >/dev/null 2>&1; then
    echo "ERROR: q++ 未找到，请确认 ~/qnx800/qnxsdp-env.sh 存在" >&2
    exit 1
fi

q++ -O2 -std=c++11 -fno-exceptions -fno-rtti \
    -I "$ROOT/brpc-src/src" \
    "$ROOT/tests/context_smoke.cpp" \
    "$ROOT/brpc-src/src/bthread/context.cpp" \
    -o "$BUILD/context_smoke"

echo "--- build ok ---"
file "$BUILD/context_smoke"
ls -l "$BUILD/context_smoke"
echo "--- dynamic deps ---"
ntox86_64-readelf -d "$BUILD/context_smoke" 2>/dev/null \
    | grep -E 'NEEDED|RUNPATH|RPATH' || true
