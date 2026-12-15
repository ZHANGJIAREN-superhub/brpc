// bthread_mutex_cond_smoke.cpp
//
// Phase 3 验证：bthread 的同步原语（bthread_mutex_t / bthread_cond_t）在 QNX 上可用。
//
// 这些原语建立在 Phase 2 的 butex（等待队列）之上：
//   bthread_mutex_lock   → 先 CAS 抢锁，失败后 butex_wait 睡眠，unlock 时 futex_wake
//   bthread_cond_wait    → 释放 mutex + butex_wait(seq)，signal/broadcast 时 futex_wake
//
// 覆盖点：
//   1. init/lock/unlock/destroy 基本路径
//   2. 互斥性：多 bthread 用非原子变量累加，结果无丢失 → 锁真的互斥
//   3. trylock：空闲返回 0，被占用返回 EBUSY
//   4. timedlock：被占用时超时返回 ETIMEDOUT
//   5. cond wait/signal：多个消费者阻塞在 cond 上，broadcast 后全部唤醒
//   6. cond timedwait：无信号时超时返回 ETIMEDOUT
//
// 输出约定：逐项 [PASS]/[FAIL]，末尾 RESULT 行 + ALL_PASS / HAS_FAILURE。
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include "bthread/bthread.h"
#include "bthread/condition_variable.h"
#include "bthread/mutex.h"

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

static void make_abstime_ms(struct timespec* ts, int ms) {
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_nsec += (long)ms * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec += ts->tv_nsec / 1000000000L;
        ts->tv_nsec %= 1000000000L;
    }
}

// ---------------------------------------------------------------------------
// 1. 基本路径
// ---------------------------------------------------------------------------
static void test_basic() {
    bthread_mutex_t m;
    if (bthread_mutex_init(&m, nullptr) != 0) {
        report(false, "basic: bthread_mutex_init");
        return;
    }
    bool ok = (bthread_mutex_lock(&m) == 0) &&
              (bthread_mutex_unlock(&m) == 0) &&
              (bthread_mutex_destroy(&m) == 0);
    report(ok, "basic: init/lock/unlock/destroy");
}

// ---------------------------------------------------------------------------
// 2. 互斥性：8 个 bthread × 5000 次非原子自增
// ---------------------------------------------------------------------------
static bthread_mutex_t g_mutex;
static long g_counter = 0;          // 故意不用原子变量

static void* inc_fn(void* arg) {
    for (int i = 0; i < 5000; ++i) {
        bthread_mutex_lock(&g_mutex);
        ++g_counter;                // 临界区：非原子操作
        bthread_mutex_unlock(&g_mutex);
    }
    return nullptr;
}

static void test_mutual_exclusion() {
    bthread_mutex_init(&g_mutex, nullptr);
    const int N = 8;
    bthread_t tids[N];
    for (int i = 0; i < N; ++i) {
        if (bthread_start_background(&tids[i], nullptr, inc_fn, nullptr) != 0) {
            report(false, "mutual-exclusion: start_background");
            bthread_mutex_destroy(&g_mutex);
            return;
        }
    }
    for (int i = 0; i < N; ++i) {
        bthread_join(tids[i], nullptr);
    }
    const long expect = (long)N * 5000;
    printf("       counter = %ld (expect %ld)\n", g_counter, expect);
    report(g_counter == expect, "mutual-exclusion: 8 bthreads x 5000 non-atomic increments zero loss");
    bthread_mutex_destroy(&g_mutex);
}

// ---------------------------------------------------------------------------
// 3. trylock：首次成功，第二次 EBUSY
// ---------------------------------------------------------------------------
struct TrylockArgs {
    int* rc;
    bthread_mutex_t* m;
};

static void* trylock_fn(void* arg) {
    TrylockArgs* a = static_cast<TrylockArgs*>(arg);
    *a->rc = bthread_mutex_trylock(a->m);
    if (*a->rc == 0) {
        bthread_mutex_unlock(a->m);
    }
    return nullptr;
}

static void test_trylock() {
    bthread_mutex_t m;
    bthread_mutex_init(&m, nullptr);
    int rc = -1;
    TrylockArgs args = { &rc, &m };
    bthread_t tid;
    bthread_start_background(&tid, nullptr, trylock_fn, &args);
    bthread_join(tid, nullptr);
    const bool free_trylock_ok = (rc == 0);

    bthread_mutex_lock(&m);           // 主线程持锁
    rc = -1;
    bthread_start_background(&tid, nullptr, trylock_fn, &args);
    bthread_join(tid, nullptr);
    const bool busy_ok = (rc == EBUSY);
    bthread_mutex_unlock(&m);
    bthread_mutex_destroy(&m);

    printf("       trylock: free_ok=%d busy_ok=%d\n",
           (int)free_trylock_ok, (int)busy_ok);
    report(free_trylock_ok && busy_ok, "trylock: free returns 0, contended returns EBUSY");
}

// ---------------------------------------------------------------------------
// 4. timedlock：被占用时按超时返回
// ---------------------------------------------------------------------------
static int g_timedlock_rc = -1;
static void* timedlock_fn(void* arg) {
    bthread_mutex_t* m = static_cast<bthread_mutex_t*>(arg);
    struct timespec ts;
    make_abstime_ms(&ts, 20);
    g_timedlock_rc = bthread_mutex_timedlock(m, &ts);
    return nullptr;
}

static void test_timedlock() {
    bthread_mutex_t m;
    bthread_mutex_init(&m, nullptr);
    bthread_mutex_lock(&m);
    struct timespec begin, end;
    clock_gettime(CLOCK_MONOTONIC, &begin);
    bthread_t tid;
    bthread_start_background(&tid, nullptr, timedlock_fn, &m);
    bthread_join(tid, nullptr);
    clock_gettime(CLOCK_MONOTONIC, &end);
    bthread_mutex_unlock(&m);
    bthread_mutex_destroy(&m);
    const long elapsed_ms = (end.tv_sec - begin.tv_sec) * 1000L +
                            (end.tv_nsec - begin.tv_nsec) / 1000000L;
    printf("       timedlock: rc=%d elapsed=%ldms\n", g_timedlock_rc, elapsed_ms);
    // 20ms 超时：允许一定调度误差，只要求"没有立即返回且确实超时"
    report(g_timedlock_rc == ETIMEDOUT && elapsed_ms >= 10,
           "timedlock: contended lock returns ETIMEDOUT after deadline");
}

// ---------------------------------------------------------------------------
// 5. cond wait/signal：4 个消费者阻塞，broadcast 后全部唤醒
// ---------------------------------------------------------------------------
static bthread_mutex_t g_cond_mutex;
static bthread_cond_t g_cond;
static int g_ready = 0;       // 已进入等待的消费者数
static int g_go = 0;          // 是否已放行
static std::atomic<int> g_woken(0);

static void* consumer_fn(void* arg) {
    bthread_mutex_lock(&g_cond_mutex);
    ++g_ready;
    while (!g_go) {
        bthread_cond_wait(&g_cond, &g_cond_mutex);
    }
    bthread_mutex_unlock(&g_cond_mutex);
    g_woken.fetch_add(1);
    return nullptr;
}

static void test_cond_broadcast() {
    bthread_mutex_init(&g_cond_mutex, nullptr);
    bthread_cond_init(&g_cond, nullptr);
    const int N = 4;
    bthread_t tids[N];
    for (int i = 0; i < N; ++i) {
        bthread_start_background(&tids[i], nullptr, consumer_fn, nullptr);
    }
    // 等所有消费者真正进入 cond_wait（最多 2 秒）
    for (int i = 0; i < 2000; ++i) {
        bthread_mutex_lock(&g_cond_mutex);
        const int ready = g_ready;
        bthread_mutex_unlock(&g_cond_mutex);
        if (ready == N) {
            break;
        }
        usleep(1000);
    }
    bthread_mutex_lock(&g_cond_mutex);
    const int ready = g_ready;
    g_go = 1;
    bthread_cond_broadcast(&g_cond);
    bthread_mutex_unlock(&g_cond_mutex);
    for (int i = 0; i < N; ++i) {
        bthread_join(tids[i], nullptr);
    }
    printf("       cond: ready=%d woken=%d\n", ready, g_woken.load());
    report(ready == N && g_woken.load() == N,
           "cond: 4 waiting consumers woken by broadcast");
    bthread_cond_destroy(&g_cond);
    bthread_mutex_destroy(&g_cond_mutex);
}

// ---------------------------------------------------------------------------
// 6. cond timedwait：无信号时超时
// ---------------------------------------------------------------------------
static int g_cond_timeout_rc = -2;
static void* timedwait_fn(void* arg) {
    bthread_mutex_lock(&g_cond_mutex);
    struct timespec ts;
    make_abstime_ms(&ts, 20);
    g_cond_timeout_rc = bthread_cond_timedwait(&g_cond, &g_cond_mutex, &ts);
    bthread_mutex_unlock(&g_cond_mutex);
    return nullptr;
}

static void test_cond_timedwait() {
    bthread_mutex_init(&g_cond_mutex, nullptr);
    bthread_cond_init(&g_cond, nullptr);
    struct timespec begin, end;
    clock_gettime(CLOCK_MONOTONIC, &begin);
    bthread_t tid;
    bthread_start_background(&tid, nullptr, timedwait_fn, nullptr);
    bthread_join(tid, nullptr);
    clock_gettime(CLOCK_MONOTONIC, &end);
    const long elapsed_ms = (end.tv_sec - begin.tv_sec) * 1000L +
                            (end.tv_nsec - begin.tv_nsec) / 1000000L;
    printf("       cond timedwait: rc=%d elapsed=%ldms\n",
           g_cond_timeout_rc, elapsed_ms);
    report(g_cond_timeout_rc == ETIMEDOUT && elapsed_ms >= 10,
           "cond: timedwait returns ETIMEDOUT when unnotified");
    bthread_cond_destroy(&g_cond);
    bthread_mutex_destroy(&g_cond_mutex);
}

int main() {
    bthread_setconcurrency(4);

    test_basic();
    test_mutual_exclusion();
    test_trylock();
    test_timedlock();
    test_cond_broadcast();
    test_cond_timedwait();

    printf("RESULT: %d passed, %d failed\n", g_pass, g_fail);
    printf("%s\n", g_fail == 0 ? "ALL_PASS" : "HAS_FAILURE");
    return g_fail == 0 ? 0 : 1;
}
