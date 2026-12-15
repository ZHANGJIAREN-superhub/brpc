#!/usr/bin/env bash
# Cross-compile the bthread core smoke tests for QNX x86_64 (Phase 2+).
#
# What changed vs. Phase 1 ("compile 2 files only"): this builds the full
# bthread core + the minimal butil subset, so the source list is explicit
# (not globbed) to keep the "set of files that actually get compiled"
# readable and auditable:
#   - no IO-related files: fd.cpp / execution_queue.cpp
#   - no brpc layer: anything under src/brpc
#
# Usage: bash scripts/build_bthread_core.sh
set -euo pipefail

# Repo root = parent of this script's directory (works from any cwd).
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT/brpc-src/src"
if [ ! -f "$SRC/bthread/bthread.cpp" ]; then
    echo "ERROR: $ROOT/brpc-src not found or incomplete." >&2
    echo "       Run: bash scripts/prepare_upstream.sh" >&2
    exit 1
fi
DEPS="$ROOT/qnx-deps/include"      # shims: butil/config.h + gflags + bvar + iobuf ...
# QNX-only shims (e.g. sys/syscall.h: QNX lacks this header; the Linux baseline
# must use the real one, otherwise SYS_futex/SYS_gettid get shadowed, so these
# live in a separate dir that only the QNX build adds with -I).
DEPS_QNX="$ROOT/qnx-deps/include-qnx"
BUILD="$ROOT/build-qnx"
OBJ="$BUILD/obj"
mkdir -p "$OBJ"

# shellcheck disable=SC1091
source "$HOME/qnx800/qnxsdp-env.sh" >/dev/null 2>&1 || true

if ! command -v q++ >/dev/null 2>&1; then
    echo "ERROR: q++ not found. Is QNX SDP 8.0 installed at ~/qnx800?" >&2
    exit 1
fi

# ---------------------------------------------------------------------------
# bthread core (scheduler + context switching + futex emulation + butex + timers)
# ---------------------------------------------------------------------------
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
    # Synchronization primitives (Phase 3): bthread_mutex_* / bthread_cond_*
    #   The "lock contention sampling analyzer" embedded in mutex.cpp depends
    #   on bvar::Collector / IOBuf / FilePath; on QNX these are stubbed out via
    #   qnx-deps/include shims (sampling never turns on), so the
    #   bthread_mutex_* lock/unlock semantics stay identical to upstream.
    "$SRC/bthread/mutex.cpp"
    "$SRC/bthread/condition_variable.cpp"
    # Timer thread: butex.cpp references TimerThread directly on the
    # "timed wait" path (bthread::get_global_timer_thread /
    # TimerThread::unschedule), so although timers are Phase 4 material,
    # this file must be compiled in here or the link fails.
    "$SRC/bthread/timer_thread.cpp"
)

# ---------------------------------------------------------------------------
# Minimal butil subset (the parts bthread actually references)
# ---------------------------------------------------------------------------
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

# Plain C sources: must be compiled with qcc (the C frontend).
#   dynamic_annotations.c contains `#ifdef __cplusplus #error`, and q++
#   compiles .c as C++;
#   superfasthash.c is a pure C implementation (used for hashing).
C_SRCS=(
    "$SRC/butil/third_party/dynamic_annotations/dynamic_annotations.c"
    "$SRC/butil/third_party/superfasthash/superfasthash.c"
)

# ---------------------------------------------------------------------------
# QNX port source files (not part of the upstream tree)
#   bthread_qnx_shims.cpp         : FastPthreadMutex::lock/unlock,
#                                   CheckBthreadScheSafety, stop_and_join_epoll_threads
#   butil_platform_thread_qnx.cpp : PlatformThread::SetName/SetThreadPriority, TerminateOnThread
#   butil_misc_qnx.cpp            : my_hostname()
#   butil_stack_trace_qnx.cpp     : debug::StackTrace / BreakDebugger (QNX backtrace()-based)
#  See the file-header comments in each file.
# ---------------------------------------------------------------------------
PORT_SRCS=(
    "$ROOT/qnx-deps/src/bthread_qnx_shims.cpp"
    "$ROOT/qnx-deps/src/butil_platform_thread_qnx.cpp"
    "$ROOT/qnx-deps/src/butil_misc_qnx.cpp"
    "$ROOT/qnx-deps/src/butil_stack_trace_qnx.cpp"
)

# ---------------------------------------------------------------------------
# Compile flags (shared by all TUs)
#   -std=gnu++14 : (1) gnu mode: strict ANSI (-std=c++11) defines __STRICT_ANSI__,
#                      under which QNX <time.h>/<pthread.h> hide clock_gettime /
#                      CLOCK_MONOTONIC / pthread_spinlock_t declarations and the
#                      build fails;
#                  (2) C++14: brpc's CMakeLists defaults BRPC_CXX_STANDARD to 14.
#   -I $DEPS     : must come before -I $SRC so the shims (gflags/bvar/syscall)
#                  are found first.
# ---------------------------------------------------------------------------
#   -DQNX_HAVE_BTHREAD_MUTEX : tells qnx-deps/src/bthread_qnx_shims.cpp that
#                      mutex.cpp is compiled in, so it must not provide
#                      FastPthreadMutex::lock/unlock and
#                      CheckBthreadScheSafety (otherwise: duplicate definitions).
#   -DNO_PTHREAD_MUTEX_HOOK  : stops mutex.cpp from overriding the global
#                      pthread_mutex_lock/unlock. Must be defined! Otherwise
#                      the #if in init_sys_mutex_lock() only recognizes
#                      OS_LINUX / OS_MACOSX, so on QNX sys_pthread_mutex_lock
#                      keeps pointing at first_sys_pthread_mutex_lock and
#                      recurses into itself — visible as "segmentation
#                      violation at startup" (the very first
#                      pthread_mutex_lock blows the stack).
#                      Cost: pthread_mutex_* in user code is not seen by
#                      bthread; irrelevant for this milestone (no IO /
#                      blocking pthread calls included).
CXXFLAGS=(-O2 -std=gnu++14 -g -DQNX_HAVE_BTHREAD_MUTEX -DNO_PTHREAD_MUTEX_HOOK -I "$DEPS_QNX" -I "$DEPS" -I "$SRC")
CFLAGS=(-O2 -std=gnu11 -g -I "$SRC")

# ---------------------------------------------------------------------------
# Compile each file to a .o, then link.
# All sources cannot be handed to q++ in one go: same-named files in different
# directories (bthread/errno.cpp and butil/errno.cpp) all become errno.o in
# q++'s temp dir and overwrite each other — surfacing as baffling
# "undefined reference / multiple definition" errors.
# ---------------------------------------------------------------------------
OBJS=()
idx=0
for f in "${BTHREAD_SRCS[@]}" "${BUTIL_SRCS[@]}" "${PORT_SRCS[@]}"; do
    # butil mixes .cc and .cpp; strip the extension by pattern, then add the
    # index to guarantee uniqueness
    obj="$OBJ/$(basename "$f" | sed -E 's/\.(cpp|cc|c)$//')_$idx.o"
    q++ "${CXXFLAGS[@]}" -c "$f" -o "$obj"
    OBJS+=("$obj")
    idx=$((idx + 1))
done

# Plain C sources: dynamic_annotations.c rejects the C++ frontend via
# `#ifdef __cplusplus #error`, and q++ compiles .c as C++, so these must be
# compiled separately with qcc.
for f in "${C_SRCS[@]}"; do
    obj="$OBJ/$(basename "$f" | sed -E 's/\.(cpp|cc|c)$//')_$idx.o"
    qcc "${CFLAGS[@]}" -c "$f" -o "$obj"
    OBJS+=("$obj")
    idx=$((idx + 1))
done

# All test binaries share the same .o set; only the main file differs.
#   bthread_core_smoke       : Phase 2 — scheduler core
#   bthread_mutex_cond_smoke : Phase 3 — synchronization primitives
#   bthread_timer_smoke      : Phase 4 — timers / usleep
#   bthread_stress           : Phase 5 — stress / mixed workload
#   bthread_demo             : screen-recording demo (10k coroutines + switch latency + work stealing)
#   bthread_vs_pthread       : same-host bthread vs native pthread (throughput / switch / 10k concurrency)
TESTS=(
    bthread_core_smoke
    bthread_mutex_cond_smoke
    bthread_timer_smoke
    bthread_stress
    bthread_demo
    bthread_vs_pthread
)
for t in "${TESTS[@]}"; do
    q++ "${CXXFLAGS[@]}" "$ROOT/tests/$t.cpp" "${OBJS[@]}" -o "$BUILD/$t"
done

echo "--- build ok ---"
for t in "${TESTS[@]}"; do
    file "$BUILD/$t"
done
echo "--- dynamic deps ---"
ntox86_64-readelf -d "$BUILD/bthread_core_smoke" 2>/dev/null \
    | grep -E 'NEEDED' || true
