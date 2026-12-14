#!/usr/bin/env bash
# Linux baseline build: compile the same sources and the same tests natively
# with g++, for side-by-side comparison against the QNX (QEMU) results
# (Phase 5).
#
# Differences vs. the QNX build (only these two):
#   1. Platform implementation files: uses upstream platform_thread_linux.cc
#      instead of the QNX port file butil_platform_thread_qnx.cpp (both
#      provide the same symbols and cannot be compiled together).
#   2. Compiler/runtime: g++ + host libc, instead of q++ + QNX libc.
# Everything else — source files, shims, compile options — is identical to
# the QNX build, so the comparison is meaningful.
#
# Usage: bash scripts/build_linux_baseline.sh
set -euo pipefail

# Repo root = parent of this script's directory (works from any cwd).
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT/brpc-src/src"
if [ ! -f "$SRC/bthread/bthread.cpp" ]; then
    echo "ERROR: $ROOT/brpc-src not found or incomplete." >&2
    echo "       Run: bash scripts/prepare_upstream.sh" >&2
    exit 1
fi
DEPS="$ROOT/qnx-deps/include"
BUILD="$ROOT/build-linux"
OBJ="$BUILD/obj"
mkdir -p "$OBJ"

BTHREAD_SRCS=(
    "$SRC/bthread/context.cpp"
    "$SRC/bthread/sys_futex.cpp"
    "$SRC/bthread/stack.cpp"
    "$SRC/bthread/butex.cpp"
    "$SRC/bthread/bthread.cpp"
    "$SRC/bthread/task_control.cpp"
    "$SRC/bthread/task_group.cpp"
    "$SRC/bthread/key.cpp"
    "$SRC/bthread/bthread_once.cpp"
    "$SRC/bthread/countdown_event.cpp"
    "$SRC/bthread/errno.cpp"
    "$SRC/bthread/interrupt_pthread.cpp"
    "$SRC/bthread/timer_thread.cpp"
    "$SRC/bthread/mutex.cpp"
    "$SRC/bthread/condition_variable.cpp"
)

BUTIL_SRCS=(
    "$SRC/butil/logging.cc"
    "$SRC/butil/errno.cpp"
    "$SRC/butil/time.cpp"
    "$SRC/butil/thread_local.cpp"
    "$SRC/butil/thread_key.cpp"
    "$SRC/butil/string_printf.cpp"
    "$SRC/butil/fast_rand.cpp"
    "$SRC/butil/atomicops_internals_x86_gcc.cc"
    "$SRC/butil/cpu.cc"
    "$SRC/butil/at_exit.cc"
    "$SRC/butil/lazy_instance.cc"
    "$SRC/butil/location.cc"
    "$SRC/butil/hash.cc"
    "$SRC/butil/threading/platform_thread_posix.cc"
    # Linux-specific platform implementation (provides PlatformThread::SetName etc.)
    "$SRC/butil/threading/platform_thread_linux.cc"
    "$SRC/butil/threading/simple_thread.cc"
    "$SRC/butil/threading/thread_id_name_manager.cc"
    "$SRC/butil/threading/thread_restrictions.cc"
    "$SRC/butil/threading/thread_local_posix.cc"
    "$SRC/butil/synchronization/condition_variable_posix.cc"
    "$SRC/butil/synchronization/waitable_event_posix.cc"
    "$SRC/butil/memory/ref_counted.cc"
    "$SRC/butil/memory/singleton.cc"
    "$SRC/butil/third_party/dmg_fp/g_fmt.cc"
    "$SRC/butil/third_party/dmg_fp/dtoa_wrapper.cc"
    "$SRC/butil/time/time.cc"
    "$SRC/butil/time/time_posix.cc"
    "$SRC/butil/debug/alias.cc"
    "$SRC/butil/strings/string_piece.cc"
    "$SRC/butil/strings/string16.cc"
    "$SRC/butil/strings/string_number_conversions.cc"
    "$SRC/butil/strings/string_util.cc"
    "$SRC/butil/strings/string_util_constants.cc"
    "$SRC/butil/strings/stringprintf.cc"
    "$SRC/butil/strings/utf_offset_string_conversions.cc"
    "$SRC/butil/strings/utf_string_conversion_utils.cc"
    "$SRC/butil/strings/utf_string_conversions.cc"
    "$SRC/butil/third_party/icu/icu_utf.cc"
    "$SRC/butil/third_party/murmurhash3/murmurhash3.cpp"
)

C_SRCS=(
    "$SRC/butil/third_party/dynamic_annotations/dynamic_annotations.c"
    "$SRC/butil/third_party/superfasthash/superfasthash.c"
)

# The same port sources as QNX (minus the platform-thread implementation)
PORT_SRCS=(
    "$ROOT/qnx-deps/src/bthread_qnx_shims.cpp"
    "$ROOT/qnx-deps/src/butil_misc_qnx.cpp"
    "$ROOT/qnx-deps/src/butil_stack_trace_qnx.cpp"
)

CXXFLAGS=(-O2 -std=gnu++14 -g -DQNX_HAVE_BTHREAD_MUTEX -DNO_PTHREAD_MUTEX_HOOK
          -I "$DEPS" -I "$SRC")
CFLAGS=(-O2 -std=gnu11 -g -I "$SRC")

# Compile one file at a time (avoids same-name .o overwrites, same reasoning
# as the QNX script)
OBJS=()
idx=0
for f in "${BTHREAD_SRCS[@]}" "${BUTIL_SRCS[@]}" "${PORT_SRCS[@]}"; do
    obj="$OBJ/$(basename "$f" | sed -E 's/\.(cpp|cc|c)$//')_$idx.o"
    g++ "${CXXFLAGS[@]}" -c "$f" -o "$obj"
    OBJS+=("$obj")
    idx=$((idx + 1))
done
for f in "${C_SRCS[@]}"; do
    obj="$OBJ/$(basename "$f" | sed -E 's/\.(cpp|cc|c)$//')_$idx.o"
    gcc "${CFLAGS[@]}" -c "$f" -o "$obj"
    OBJS+=("$obj")
    idx=$((idx + 1))
done

TESTS=(
    bthread_core_smoke
    bthread_mutex_cond_smoke
    bthread_timer_smoke
    bthread_stress
)
for t in "${TESTS[@]}"; do
    g++ "${CXXFLAGS[@]}" "$ROOT/tests/$t.cpp" "${OBJS[@]}" \
        -o "$BUILD/$t" -lpthread -ldl -lrt
done

echo "--- linux baseline build ok ---"
for t in "${TESTS[@]}"; do
    echo "=== $t ==="
    "$BUILD/$t" || true
done
