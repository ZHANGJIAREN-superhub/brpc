#!/usr/bin/env bash
# One-shot regression: cross-compile all tests, then run each on QNX 8.0
# under QEMU.
#
# Why this file exists: multi-level quoting in `wsl.exe -- bash -lc "..."`
# (PowerShell 5) is fragile and gets truncated (shows up as "unexpected EOF"),
# so the whole command is written as a script instead.
#
# Usage: bash scripts/run_all_qnx.sh
set -uo pipefail

# Repo root = parent of this script's directory (works from any cwd).
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

# Fetch upstream brpc + apply the port patch (no-op if already done).
bash scripts/prepare_upstream.sh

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
