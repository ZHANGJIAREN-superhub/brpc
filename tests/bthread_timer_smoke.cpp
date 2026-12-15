// bthread_timer_smoke.cpp
//
// Phase 4 验证：bthread 的定时器（timer_thread）与 bthread_usleep。
//
// 实现要点（理解用）：
//   timer_thread.cpp 维护一个按 (abstime, id) 排序的小顶堆，独立 worker 线程
//   在堆顶到期时用 futex/cond 唤醒目标 bthread。bthread_usleep 与
//   butex_wait 的超时路径都复用它，所以它其实在 Phase 2 就已编入，
//   本阶段只是**正式验证**它的语义。
//
// 覆盖点：
//   1. bthread_usleep 精度：睡 20ms 实际不早于约 15ms 返回
//   2. bthread_timer_add：到点后回调被执行（回调参数正确）
//   3. bthread_timer_del：提前删除的定时器不会再触发
//   4. 多定时器顺序：10/20/30ms 三个定时器按时间先后触发
//   5. 并发 usleep：4 个 bthread 各睡 20ms，总耗时远小于串行 80ms
//   6. usleep(0)：立即返回
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include "bthread/bthread.h"
#include "bthread/unstable.h"   // bthread_timer_add / bthread_timer_del

static int g_pass = 0;
static int g_fail = 0;

static void report(bool ok, const char* name) {
    if (ok) {
        ++g_pass;
        printf("[PASS] %s\n", name);
    } else {
        ++g_fail;
        printf("[FAIL] %s\n", name);
    }
    fflush(stdout);
}

static int64_t now_us() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static struct timespec abstime_after_us(int64_t us) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += us / 1000000;
    ts.tv_nsec += (us % 1000000) * 1000;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    return ts;
}

// ---------------------------------------------------------------------------
// 1. bthread_usleep 精度
// ---------------------------------------------------------------------------
static int64_t g_sleep_elapsed_us = 0;
static void* sleep_fn(void* arg) {
    const int64_t* us = static_cast<int64_t*>(arg);
    const int64_t begin = now_us();
    bthread_usleep((uint64_t)*us);
    g_sleep_elapsed_us = now_us() - begin;
    return nullptr;
}

static void test_usleep() {
    int64_t want = 20000;
    bthread_t tid;
    bthread_start_background(&tid, nullptr, sleep_fn, &want);
    bthread_join(tid, nullptr);
    printf("       usleep: want=20ms actual=%lldms\n",
           (long long)(g_sleep_elapsed_us / 1000));
    report(g_sleep_elapsed_us >= 15000 && g_sleep_elapsed_us < 500000,
           "usleep: 20ms sleep wakes on target (>= 15ms)");
}

// ---------------------------------------------------------------------------
// 2. bthread_timer_add 正常触发
// ---------------------------------------------------------------------------
static std::atomic<int> g_fire_count(0);
static std::atomic<intptr_t> g_fire_arg(0);
static int64_t g_timer_created_us = 0;
static int64_t g_timer_fired_us = 0;

static void on_timer(void* arg) {
    g_fire_arg.store(reinterpret_cast<intptr_t>(arg));
    g_timer_fired_us = now_us();
    g_fire_count.fetch_add(1);
}

static void test_timer_add() {
    bthread_timer_t id = 0;
    g_timer_created_us = now_us();
    struct timespec ts = abstime_after_us(30000);   // 30ms 后
    int rc = bthread_timer_add(&id, ts, on_timer,
                               reinterpret_cast<void*>(0x1234));
    if (rc != 0) {
        report(false, "timer_add: schedule timer");
        return;
    }
    // 等待回调触发（最多 1 秒）
    for (int i = 0; i < 1000 && g_fire_count.load() == 0; ++i) {
        usleep(1000);
    }
    const int64_t delay_us = g_timer_fired_us - g_timer_created_us;
    printf("       timer: fired=%d arg=%ld delay=%lldms\n",
           g_fire_count.load(), (long)g_fire_arg.load(),
           (long long)(delay_us / 1000));
    report(g_fire_count.load() == 1 &&
           g_fire_arg.load() == 0x1234 &&
           delay_us >= 20000 && delay_us < 500000,
           "timer_add: 30ms callback fired once with exact argument");
}

// ---------------------------------------------------------------------------
// 3. bthread_timer_del 取消
// ---------------------------------------------------------------------------
static std::atomic<int> g_cancel_fired(0);
static void on_cancel_timer(void*) { g_cancel_fired.fetch_add(1); }

static void test_timer_del() {
    bthread_timer_t id = 0;
    struct timespec ts = abstime_after_us(100000);   // 100ms 后
    if (bthread_timer_add(&id, ts, on_cancel_timer, nullptr) != 0) {
        report(false, "timer_del: schedule timer");
        return;
    }
    const int del_rc = bthread_timer_del(id);
    usleep(200000);   // 睡够 2 倍时长，确认没有触发
    printf("       timer_del: del_rc=%d fired=%d\n",
           del_rc, g_cancel_fired.load());
    report(del_rc == 0 && g_cancel_fired.load() == 0,
           "timer_del: cancelled timer never fires");
}

// ---------------------------------------------------------------------------
// 4. 多定时器按时间顺序触发
// ---------------------------------------------------------------------------
static std::atomic<int> g_order_idx(0);
static int g_order[3] = {-1, -1, -1};

static void on_order_timer(void* arg) {
    const int which = (int)(intptr_t)arg;
    g_order[g_order_idx.fetch_add(1)] = which;
}

static void test_timer_order() {
    bthread_timer_t ids[3];
    // 故意按 3 → 2 → 1 的顺序（30ms/20ms/10ms）注册，验证调度按到期时间而非注册顺序
    bthread_timer_add(&ids[0], abstime_after_us(30000), on_order_timer,
                      reinterpret_cast<void*>(3));
    bthread_timer_add(&ids[1], abstime_after_us(20000), on_order_timer,
                      reinterpret_cast<void*>(2));
    bthread_timer_add(&ids[2], abstime_after_us(10000), on_order_timer,
                      reinterpret_cast<void*>(1));
    for (int i = 0; i < 1000 && g_order_idx.load() < 3; ++i) {
        usleep(1000);
    }
    printf("       timer order: %d -> %d -> %d\n",
           g_order[0], g_order[1], g_order[2]);
    report(g_order_idx.load() == 3 && g_order[0] == 1 && g_order[1] == 2 &&
           g_order[2] == 3,
           "timer_order: 30ms/20ms/10ms timers fire in deadline order");
}

// ---------------------------------------------------------------------------
// 5. 并发 usleep：4 个 bthread 各睡 20ms，应并行而不是串行
// ---------------------------------------------------------------------------
static void* parallel_sleep_fn(void*) {
    bthread_usleep(20000);
    return nullptr;
}

static void test_parallel_usleep() {
    const int N = 4;
    bthread_t tids[N];
    const int64_t begin = now_us();
    for (int i = 0; i < N; ++i) {
        bthread_start_background(&tids[i], nullptr, parallel_sleep_fn, nullptr);
    }
    for (int i = 0; i < N; ++i) {
        bthread_join(tids[i], nullptr);
    }
    const int64_t elapsed_us = now_us() - begin;
    printf("       parallel usleep: 4 x 20ms wall=%lldms\n",
           (long long)(elapsed_us / 1000));
    // 串行需要 ~80ms；并行要求明显小于 80ms
    report(elapsed_us < 70000, "parallel_usleep: 4 x 20ms coroutines sleep concurrently");
}

// ---------------------------------------------------------------------------
// 6. usleep(0) 立即返回
// ---------------------------------------------------------------------------
static void* zero_sleep_fn(void*) {
    bthread_usleep(0);
    return nullptr;
}

static void test_zero_usleep() {
    bthread_t tid;
    const int64_t begin = now_us();
    bthread_start_background(&tid, nullptr, zero_sleep_fn, nullptr);
    bthread_join(tid, nullptr);
    const int64_t elapsed_us = now_us() - begin;
    printf("       usleep(0): wall=%lldus\n", (long long)elapsed_us);
    report(elapsed_us < 20000, "usleep(0): immediate return without blocking");
}

int main() {
    bthread_setconcurrency(4);

    test_usleep();
    test_timer_add();
    test_timer_del();
    test_timer_order();
    test_parallel_usleep();
    test_zero_usleep();

    printf("RESULT: %d passed, %d failed\n", g_pass, g_fail);
    printf("%s\n", g_fail == 0 ? "ALL_PASS" : "HAS_FAILURE");
    return g_fail == 0 ? 0 : 1;
}
