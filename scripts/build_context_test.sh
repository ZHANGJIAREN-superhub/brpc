#!/usr/bin/env bash
# Cross-compile the Phase 1 context-switching test (QNX x86_64).
# Usage: bash scripts/build_context_test.sh
set -euo pipefail

# Repo root = parent of this script's directory (works from any cwd).
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT/brpc-src/src"
if [ ! -f "$SRC/bthread/context.cpp" ]; then
    echo "ERROR: $ROOT/brpc-src not found or incomplete." >&2
    echo "       Run: bash scripts/prepare_upstream.sh" >&2
    exit 1
fi
BUILD="$ROOT/build-qnx"
mkdir -p "$BUILD"

# shellcheck disable=SC1091
source "$HOME/qnx800/qnxsdp-env.sh" >/dev/null 2>&1 || true

if ! command -v q++ >/dev/null 2>&1; then
    echo "ERROR: q++ not found. Is QNX SDP 8.0 installed at ~/qnx800?" >&2
    exit 1
fi

q++ -O2 -std=c++11 -fno-exceptions -fno-rtti \
    -I "$SRC" \
    "$ROOT/tests/context_smoke.cpp" \
    "$SRC/bthread/context.cpp" \
    -o "$BUILD/context_smoke"

echo "--- build ok ---"
file "$BUILD/context_smoke"
ls -l "$BUILD/context_smoke"
echo "--- dynamic deps ---"
ntox86_64-readelf -d "$BUILD/context_smoke" 2>/dev/null \
    | grep -E 'NEEDED|RUNPATH|RPATH' || true
