#!/usr/bin/env bash
# Linux 基线构建：用 g++ 在同一套源码/同一批测试上编一份原生程序，
# 用于和 QNX（QEMU）上的结果做对比（Phase 5）。
#
# 与 QNX 构建的差异（只有这两类）：
#   1. 平台实现文件：用上游的 platform_thread_linux.cc，不用 QNX 移植补丁
#      butil_platform_thread_qnx.cpp（两者提供同名符号，不能同时编）。
#   2. 编译器/运行环境：g++ + 本机 libc，而不是 q++ + QNX libc。
# 其余源文件、垫片、编译选项与 QNX 完全一致，这样对比才有意义。
#
# 用法: bash scripts/build_linux_baseline.sh
set -euo pipefail

ROOT=/mnt/d/task/brpc
SRC="$ROOT/brpc-src/src"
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
    # Linux 特有的平台实现（提供 PlatformThread::SetName 等）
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

# 与 QNX 相同的移植补丁（除去平台线程实现）
PORT_SRCS=(
    "$ROOT/qnx-deps/src/bthread_qnx_shims.cpp"
    "$ROOT/qnx-deps/src/butil_misc_qnx.cpp"
    "$ROOT/qnx-deps/src/butil_stack_trace_qnx.cpp"
)

CXXFLAGS=(-O2 -std=gnu++14 -g -DQNX_HAVE_BTHREAD_MUTEX -DNO_PTHREAD_MUTEX_HOOK
          -I "$DEPS" -I "$SRC")
CFLAGS=(-O2 -std=gnu11 -g -I "$SRC")

# 逐文件编译（避免同名 .o 覆盖，与 QNX 脚本同理）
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
