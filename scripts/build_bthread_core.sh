#!/usr/bin/env bash
# 交叉编译 Phase 2 调度核心冒烟测试（QNX x86_64）
#
# 与 Phase 1 的区别：从"只编 2 个文件"变成"编 bthread 核心 + 最小 butil 子集"，
# 因此这里显式列出源文件（而不是通配），保证"实际参与编译的文件集"是可读、可审计的：
#   - 不编 IO 相关：fd.cpp / execution_queue.cpp
#   - 不编 brpc 层：任何 src/brpc 下的文件
#
# 用法: bash scripts/build_bthread_core.sh
set -euo pipefail

ROOT=/mnt/d/task/brpc
SRC="$ROOT/brpc-src/src"
DEPS="$ROOT/qnx-deps/include"      # 垫片：butil/config.h + gflags + bvar + iobuf 等
# QNX 专属垫片（如 sys/syscall.h：QNX 没这个头；Linux 基线必须用真实的头，
# 否则会盖掉 SYS_futex/SYS_gettid，所以单独放一个目录，只在 QNX 构建里 -I）。
DEPS_QNX="$ROOT/qnx-deps/include-qnx"
BUILD="$ROOT/build-qnx"
OBJ="$BUILD/obj"
mkdir -p "$OBJ"

# shellcheck disable=SC1091
source "$HOME/qnx800/qnxsdp-env.sh" >/dev/null 2>&1 || true

if ! command -v q++ >/dev/null 2>&1; then
    echo "ERROR: q++ 未找到，请确认 ~/qnx800/qnxsdp-env.sh 存在" >&2
    exit 1
fi

# ---------------------------------------------------------------------------
# bthread 核心（调度 + 上下文 + futex 模拟 + butex + 定时器）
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
    # 同步原语（Phase 3）：bthread_mutex_* / bthread_cond_*
    #   mutex.cpp 内嵌的"锁竞争采样分析器"依赖 bvar::Collector / IOBuf / FilePath，
    #   这些在 QNX 上用 qnx-deps/include 下的垫片桩掉（采样永不开启），
    #   因此 bthread_mutex_* 的加锁/解锁语义与上游完全一致。
    "$SRC/bthread/mutex.cpp"
    "$SRC/bthread/condition_variable.cpp"
    # 定时器线程：butex.cpp 在"带超时的等待"路径上直接引用 TimerThread
    # （bthread::get_global_timer_thread / TimerThread::unschedule），
    # 因此虽然定时器属于 Phase 4，这里必须提前编入，否则链接失败。
    "$SRC/bthread/timer_thread.cpp"
)

# ---------------------------------------------------------------------------
# butil 最小子集（bthread 真正引用到的部分）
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

# 纯 C 源文件：必须用 qcc（C 前端）单独编译。
#   dynamic_annotations.c 里有 `#ifdef __cplusplus #error`，而 q++ 会把 .c 当 C++ 编；
#   superfasthash.c 是纯 C 实现（hash 计算用）。
C_SRCS=(
    "$SRC/butil/third_party/dynamic_annotations/dynamic_annotations.c"
    "$SRC/butil/third_party/superfasthash/superfasthash.c"
)

# ---------------------------------------------------------------------------
# QNX 移植补丁源文件（不在上游源码树里）
#   bthread_qnx_shims.cpp         : FastPthreadMutex::lock/unlock、
#                                   CheckBthreadScheSafety、stop_and_join_epoll_threads
#   butil_platform_thread_qnx.cpp : PlatformThread::SetName/SetThreadPriority、TerminateOnThread
#   butil_misc_qnx.cpp            : my_hostname()
#   butil_stack_trace_qnx.cpp     : debug::StackTrace / BreakDebugger（基于 QNX backtrace()）
# 详见各自的文件头注释。
# ---------------------------------------------------------------------------
PORT_SRCS=(
    "$ROOT/qnx-deps/src/bthread_qnx_shims.cpp"
    "$ROOT/qnx-deps/src/butil_platform_thread_qnx.cpp"
    "$ROOT/qnx-deps/src/butil_misc_qnx.cpp"
    "$ROOT/qnx-deps/src/butil_stack_trace_qnx.cpp"
)

# ---------------------------------------------------------------------------
# 编译选项（所有 TU 共用）
#   -std=gnu++14 : (1) gnu 模式：严格 ANSI 模式（-std=c++11）会定义 __STRICT_ANSI__，
#                      QNX 的 <time.h>/<pthread.h> 据此隐藏 clock_gettime /
#                      CLOCK_MONOTONIC / pthread_spinlock_t 等声明，导致编译失败；
#                  (2) C++14：brpc 的 CMakeLists 里 BRPC_CXX_STANDARD 默认 14。
#   -I $DEPS     : 必须放在 -I $SRC 之前，让垫片（gflags/bvar/syscall）优先命中。
# ---------------------------------------------------------------------------
#   -DQNX_HAVE_BTHREAD_MUTEX : 告诉 qnx-deps/src/bthread_qnx_shims.cpp "mutex.cpp 已编入"，
#                      让它不要再提供 FastPthreadMutex::lock/unlock 与
#                      CheckBthreadScheSafety（否则重复定义）。
#   -DNO_PTHREAD_MUTEX_HOOK : 禁止 mutex.cpp 覆盖全局 pthread_mutex_lock/unlock。
#                      必须定义！否则 init_sys_mutex_lock() 里的 #if 只认
#                      OS_LINUX / OS_MACOSX，QNX 下 sys_pthread_mutex_lock 会一直
#                      指向 first_sys_pthread_mutex_lock，形成自我递归，
#                      表现为 "启动即 segmentation violation"
#                      （本程序第一次 pthread_mutex_lock 就会爆栈）。
#                      代价：用户代码里的 pthread_mutex_* 不会被 bthread 感知，
#                      本期（不含 IO/阻塞型 pthread 调用）无影响，Phase 5 再评估。
CXXFLAGS=(-O2 -std=gnu++14 -g -DQNX_HAVE_BTHREAD_MUTEX -DNO_PTHREAD_MUTEX_HOOK -I "$DEPS_QNX" -I "$DEPS" -I "$SRC")
CFLAGS=(-O2 -std=gnu11 -g -I "$SRC")

# ---------------------------------------------------------------------------
# 逐个编译成 .o 再链接。
# 不能把所有源文件一次性交给 q++：不同目录下同名的文件（bthread/errno.cpp 与
# butil/errno.cpp）在 q++ 的临时目录里都会变成 errno.o，互相覆盖，
# 表现为莫名其妙的 "undefined reference / multiple definition"。
# ---------------------------------------------------------------------------
OBJS=()
idx=0
for f in "${BTHREAD_SRCS[@]}" "${BUTIL_SRCS[@]}" "${PORT_SRCS[@]}"; do
    # butil 里既有 .cc 也有 .cpp，统一按扩展名去掉后缀；再拼序号保证唯一
    obj="$OBJ/$(basename "$f" | sed -E 's/\.(cpp|cc|c)$//')_$idx.o"
    q++ "${CXXFLAGS[@]}" -c "$f" -o "$obj"
    OBJS+=("$obj")
    idx=$((idx + 1))
done

# 纯 C 源文件：dynamic_annotations.c 里 `#ifdef __cplusplus #error` 会拒绝 C++ 前端，
# 而 q++ 会把 .c 当 C++ 编，所以必须用 qcc 单独编。
for f in "${C_SRCS[@]}"; do
    obj="$OBJ/$(basename "$f" | sed -E 's/\.(cpp|cc|c)$//')_$idx.o"
    qcc "${CFLAGS[@]}" -c "$f" -o "$obj"
    OBJS+=("$obj")
    idx=$((idx + 1))
done

# 所有测试程序共用同一批 .o，只有 main 文件不同。
#   bthread_core_smoke       : Phase 2 —— 调度核心
#   bthread_mutex_cond_smoke : Phase 3 —— 同步原语
#   bthread_timer_smoke      : Phase 4 —— 定时器 / usleep
#   bthread_stress           : Phase 5 —— 压力/混合负载
TESTS=(
    bthread_core_smoke
    bthread_mutex_cond_smoke
    bthread_timer_smoke
    bthread_stress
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
