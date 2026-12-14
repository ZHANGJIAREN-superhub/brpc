#!/usr/bin/env bash
# Fetch the upstream brpc source and apply the QNX port patch.
#
# This repository does not vendor upstream code (see README "Upstream and
# License"); it only carries the patch. This script makes a fresh clone
# self-contained:
#   1. clone apache/brpc into brpc-src/   (gitignored)
#   2. check out the exact commit the port was developed against
#   3. apply docs/patches/brpc-src-qnx-port.patch
#
# Safe to re-run: if brpc-src/ is already at the pinned commit with the patch
# applied, this script does nothing.
#
# Usage: bash scripts/prepare_upstream.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
UPSTREAM_URL="https://github.com/apache/brpc.git"
UPSTREAM_COMMIT="728fc108ea1f5c07aeae5167546462a05edcf47e"
PATCH="$ROOT/docs/patches/brpc-src-qnx-port.patch"
SRC_DIR="$ROOT/brpc-src"

# --- 1. ensure brpc-src exists at the pinned commit -----------------------
if [ -d "$SRC_DIR/.git" ]; then
    echo "--- brpc-src/ exists, checking commit ---"
    CUR="$(cd "$SRC_DIR" && git rev-parse HEAD)"
    if [ "$CUR" != "$UPSTREAM_COMMIT" ]; then
        echo "ERROR: brpc-src is at $CUR, expected $UPSTREAM_COMMIT." >&2
        echo "       Move or remove brpc-src/ and re-run this script." >&2
        exit 1
    fi
else
    echo "--- cloning upstream brpc (this can take a minute) ---"
    git clone "$UPSTREAM_URL" "$SRC_DIR"
    (cd "$SRC_DIR" && git checkout "$UPSTREAM_COMMIT")
fi

# --- 2. apply the port patch (idempotent) ---------------------------------
# reverse-check succeeds  -> patch already applied -> nothing to do
# forward-check succeeds  -> clean upstream tree   -> apply
# both fail               -> tree diverged         -> stop with a clear error
if (cd "$SRC_DIR" && git apply --check --reverse --ignore-whitespace "$PATCH" 2>/dev/null); then
    echo "--- patch already applied ---"
elif (cd "$SRC_DIR" && git apply --check --ignore-whitespace "$PATCH" 2>/dev/null); then
    echo "--- applying QNX port patch ---"
    (cd "$SRC_DIR" && git apply --ignore-whitespace "$PATCH")
else
    echo "ERROR: cannot apply the port patch to brpc-src (tree modified or upstream changed)." >&2
    exit 1
fi

# --- 3. sanity check -------------------------------------------------------
for f in bthread/bthread.cpp butil/logging.cc; do
    if [ ! -f "$SRC_DIR/src/$f" ]; then
        echo "ERROR: expected file missing after prepare: $SRC_DIR/src/$f" >&2
        exit 1
    fi
done
echo "--- upstream ready: $SRC_DIR @ $UPSTREAM_COMMIT + QNX port patch ---"
