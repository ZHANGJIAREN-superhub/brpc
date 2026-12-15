// bthread_stress.cpp
//
// Phase 5 验证：压力/混合负载下的稳定性与正确性。
//
// 与冒烟测试的分工：
//   冒烟测试（Phase 2/3/4）回答"每个 API 是否语义正确"；
//   压测回答"长时间、高并发、混合使用时会不会崩/丢数据/死锁"。
//
// 四个场景：
//   A. 创建/销毁吞吐：100000 次 start_background + join
//   B. 混合负载：锁 + 睡眠 + 计算交替，检验"睡眠时让出 worker"
//   C. 扇出/扇入：100 个父 bthread 各创建 4 个子 bthread 并 join
//   D. 定时器风暴：500 个不同到期时间的定时器，全部恰好触发一次
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include "bthread/bthread.h"
#include "bthread/mutex.h"
#include "bthread/unstable.h"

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
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

// ---------------------------------------------------------------------------
// A. 创建/销毁吞吐
// ---------------------------------------------------------------------------
static void* nop_fn(void*) { return nullptr; }

static void test_throughput() {
    const int N = 100000;
    const int64_t begin = now_us();
    int rc = 0;
    for (int i = 0; i < N; ++i) {
        bthread_t tid;
        rc = bthread_start_background(&tid, nullptr, nop_fn, nullptr);
        if (rc != 0) {
            break;
        }
        bthread_join(tid, nullptr);
    }
    const int64_t elapsed = now_us() - begin;
    const double ops = elapsed > 0 ? (double)N * 1000000.0 / (double)elapsed : 0;
    printf("       throughput: %d create+join in %lldms (%.0f ops/s)\n",
           N, (long long)(elapsed / 1000), ops);
    report(rc == 0 && N == 100000, "A. throughput: 100000 create+join with zero failures");
}

// ---------------------------------------------------------------------------
// B. 混合负载：锁 + 睡眠 + 计算
// ---------------------------------------------------------------------------
static bthread_mutex_t g_mutex;
static long g_counter = 0;
static std::atomic<int> g_mixed_done(0);

static void* mixed_fn(void*) {
    for (int i = 0; i < 2000; ++i) {
        bthread_mutex_lock(&g_mutex);
        ++g_counter;                      // 非原子，靠锁保护
        bthread_mutex_unlock(&g_mutex);
        if ((i % 100) == 0) {
            bthread_usleep(100);          // 睡眠期间必须让出 worker
        }
    }
    g_mixed_done.fetch_add(1);
    return nullptr;
}

static void test_mixed() {
    bthread_mutex_init(&g_mutex, nullptr);
    const int N = 32;
    bthread_t tids[N];
    const int64_t begin = now_us();
    for (int i = 0; i < N; ++i) {
        bthread_start_background(&tids[i], nullptr, mixed_fn, nullptr);
    }
    for (int i = 0; i < N; ++i) {
        bthread_join(tids[i], nullptr);
    }
    const int64_t elapsed = now_us() - begin;
    const long expect = (long)N * 2000;
    printf("       mixed: done=%d counter=%ld (expect %ld) wall=%lldms\n",
           g_mixed_done.load(), g_counter, expect,
           (long long)(elapsed / 1000));
    report(g_mixed_done.load() == N && g_counter == expect,
           "B. mixed: 32 bthreads contended lock+sleep+compute zero loss");
    bthread_mutex_destroy(&g_mutex);
}

// ---------------------------------------------------------------------------
// C. 扇出/扇入：100 个父 bthread 各创建 4 个子 bthread
// ---------------------------------------------------------------------------
static std::atomic<int> g_child_runs(0);

static void* child_fn(void*) {
    g_child_runs.fetch_add(1);
    return nullptr;
}

static void* parent_fn(void*) {
    bthread_t kids[4];
    for (int i = 0; i < 4; ++i) {
        bthread_start_background(&kids[i], nullptr, child_fn, nullptr);
    }
    for (int i = 0; i < 4; ++i) {
        bthread_join(kids[i], nullptr);
    }
    return nullptr;
}

static void test_fanout() {
    const int N = 100;
    bthread_t parents[N];
    for (int i = 0; i < N; ++i) {
        bthread_start_background(&parents[i], nullptr, parent_fn, nullptr);
    }
    for (int i = 0; i < N; ++i) {
        bthread_join(parents[i], nullptr);
    }
    printf("       fanout: parents=%d children=%d\n",
           N, g_child_runs.load());
    report(g_child_runs.load() == N * 4, "C. fanout: 100 parents x 4 children all joined cleanly");
}

// ---------------------------------------------------------------------------
// D. 定时器风暴：500 个不同到期时间，每个恰好触发一次
// ---------------------------------------------------------------------------
static std::atomic<int> g_timer_bucket[500];

static void on_storm_timer(void* arg) {
    const int idx = (int)(intptr_t)arg;
    if (idx >= 0 && idx < 500) {
        g_timer_bucket[idx].fetch_add(1);
    }
}

static void test_timer_storm() {
    const int N = 500;
    struct timespec base;
    clock_gettime(CLOCK_REALTIME, &base);
    int added = 0;
    for (int i = 0; i < N; ++i) {
        bthread_timer_t id;
        struct timespec ts = base;
        // 分散在 1..500ms
        const int64_t us = (int64_t)(i + 1) * 1000;
        ts.tv_sec += us / 1000000;
        ts.tv_nsec += (us % 1000000) * 1000;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        if (bthread_timer_add(&id, ts, on_storm_timer,
                              reinterpret_cast<void*>(static_cast<intptr_t>(i))) == 0) {
            ++added;
        }
    }
    // 等最后一个（500ms）也触发，再留 500ms 余量
    for (int i = 0; i < 2000; ++i) {
        bool all = true;
        for (int k = 0; k < N; ++k) {
            if (g_timer_bucket[k].load() != 1) {
                all = false;
                break;
            }
        }
        if (all) {
            break;
        }
        usleep(1000);
    }
    int fired = 0;
    int dup = 0;
    for (int k = 0; k < N; ++k) {
        const int c = g_timer_bucket[k].load();
        if (c >= 1) {
            ++fired;
        }
        if (c > 1) {
            ++dup;
        }
    }
    printf("       timer storm: added=%d fired=%d dup=%d\n", added, fired, dup);
    report(added == N && fired == N && dup == 0,
           "D. timer storm: 500 concurrent timers fired once (dup=0)");
}

int main() {
    bthread_setconcurrency(8);

    test_throughput();
    test_mixed();
    test_fanout();
    test_timer_storm();

    printf("RESULT: %d passed, %d failed\n", g_pass, g_fail);
    printf("%s\n", g_fail == 0 ? "ALL_PASS" : "HAS_FAILURE");
    return g_fail == 0 ? 0 : 1;
}
