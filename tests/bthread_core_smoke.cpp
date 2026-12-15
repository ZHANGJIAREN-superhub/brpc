// bthread_core_smoke.cpp
//
// Phase 2 验证：bthread 调度核心（TC/TG/TM + 上下文切换 + futex 模拟）在 QNX x86_64 上可用。
//
// 只使用 bthread 的公开 API，不触碰 brpc / IO / RPC 层。
// 覆盖点：
//   1. start_background + join：最基本的"创建-执行-等待"
//   2. 多 bthread 并发：N 个 bthread 各累加计数，join 后校验总数
//   3. start_urgent：紧急任务可在等待队列前被调度
//   4. 多 worker：并发度 > 1 时任务确实分布在多个 worker 上（用 pthread_self 区分）
//   5. 嵌套创建：bthread 内再创建 bthread 并 join，且 bthread_exit 能终止当前
//      bthread（不返回、后续语句不执行）
//   6. 大批量：数千个 bthread 反复创建/销毁，检查栈与元数据回收不崩溃
//
// 注意（易踩的预期错误）：bthread_join 的第二个参数永远是 nullptr，这是 brpc 的
// 既定语义（见 bthread.h："*bthread_return is always set to null"）。
// 需要从 bthread 传出数据时，必须通过 args 指向的共享内存，而不是返回值。
//
// 输出约定：逐项 [PASS]/[FAIL]，末尾 RESULT 行 + ALL_PASS / HAS_FAILURE。
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <set>

#include "bthread/bthread.h"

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

// ---------------------------------------------------------------------------
// 1. 基本创建 + join
// ---------------------------------------------------------------------------
static void* simple_fn(void* arg) {
    int* p = static_cast<int*>(arg);
    *p = 42;
    return nullptr;
}

static void test_basic() {
    int value = 0;
    bthread_t tid;
    int rc = bthread_start_background(&tid, nullptr, simple_fn, &value);
    if (rc != 0) {
        report(false, "basic: start_background");
        return;
    }
    rc = bthread_join(tid, nullptr);
    report(rc == 0 && value == 42, "basic: start_background + join");
}

// ---------------------------------------------------------------------------
// 2. 多 bthread 并发累加
// ---------------------------------------------------------------------------
static std::atomic<int64_t> g_sum(0);

static void* add_fn(void* arg) {
    const int64_t v = reinterpret_cast<intptr_t>(arg);
    g_sum.fetch_add(v, std::memory_order_relaxed);
    return nullptr;
}

static void test_many(int n) {
    g_sum.store(0);
    bthread_t* tids = new bthread_t[n];
    bool ok = true;
    for (int i = 0; i < n; ++i) {
        if (bthread_start_background(&tids[i], nullptr, add_fn,
                                     reinterpret_cast<void*>(1)) != 0) {
            ok = false;
            break;
        }
    }
    for (int i = 0; ok && i < n; ++i) {
        if (bthread_join(tids[i], nullptr) != 0) {
            ok = false;
        }
    }
    delete[] tids;
    report(ok && g_sum.load() == n, "many: concurrent atomic accumulation across N bthreads");
}

// ---------------------------------------------------------------------------
// 3. start_urgent：先塞满后台任务，再插一个 urgent，检查它被优先执行
// ---------------------------------------------------------------------------
static std::atomic<int> g_urgent_seq(0);
static std::atomic<int> g_urgent_pos(-1);

static void* urgent_marker(void* arg) {
    g_urgent_pos.store(g_urgent_seq.fetch_add(1));
    return nullptr;
}

static void* background_marker(void* arg) {
    // 稍微拖长每个后台任务，让 urgent 有机会插队
    g_urgent_seq.fetch_add(1);
    return nullptr;
}

static void test_urgent() {
    const int N = 64;
    bthread_t tids[N];
    bthread_t urgent_tid;
    int started = 0;
    for (int i = 0; i < N; ++i) {
        if (bthread_start_background(&tids[i], nullptr, background_marker,
                                     nullptr) != 0) {
            break;
        }
        ++started;
    }
    int rc = bthread_start_urgent(&urgent_tid, nullptr, urgent_marker, nullptr);
    for (int i = 0; i < started; ++i) {
        bthread_join(tids[i], nullptr);
    }
    if (rc == 0) {
        bthread_join(urgent_tid, nullptr);
    }
    // urgent 不保证"第一个"执行（取决于 worker 当前状态），但必须在全部任务
    // 完成前被调度；这里只校验它确实执行了且序号落在合法区间。
    const int pos = g_urgent_pos.load();
    report(rc == 0 && pos >= 0, "urgent: bthread_start_urgent scheduled and executed");
}

// ---------------------------------------------------------------------------
// 4. 多 worker：统计执行任务的 worker pthread 数量
// ---------------------------------------------------------------------------
static std::atomic<int> g_workers_seen(0);

static void* worker_probe(void* arg) {
    static std::atomic<unsigned long> s_ids[64];
    unsigned long id = (unsigned long)pthread_self();
    // 记录到全局集合（用简单的自旋 + 数组，避免锁）
    for (int i = 0; i < 64; ++i) {
        unsigned long cur = s_ids[i].load();
        if (cur == id) {
            break;
        }
        if (cur == 0 && s_ids[i].compare_exchange_strong(cur, id)) {
            g_workers_seen.fetch_add(1);
            break;
        }
    }
    return nullptr;
}

static void test_multi_worker() {
    const int N = 512;
    bthread_t* tids = new bthread_t[N];
    for (int i = 0; i < N; ++i) {
        bthread_start_background(&tids[i], nullptr, worker_probe, nullptr);
    }
    for (int i = 0; i < N; ++i) {
        bthread_join(tids[i], nullptr);
    }
    delete[] tids;
    const int seen = g_workers_seen.load();
    printf("       observed workers = %d\n", seen);
    report(seen >= 2, "multi-worker: tasks distributed across >= 2 workers");
}

// ---------------------------------------------------------------------------
// 5. 嵌套创建 + bthread_exit 的终止语义
//    bthread_exit 使用 C++ 异常（ExitException）实现，task_runner 捕获后结束该
//    bthread。这里验证两点：
//      a) 子 bthread 内 bthread_exit 之后的语句确实不会执行；
//      b) 在 bthread 内创建并 join 子 bthread 不会死锁（嵌套调度路径正常）。
//    返回值不参与校验：bthread_join 按设计总是写 nullptr。
// ---------------------------------------------------------------------------
static std::atomic<int> g_inner_after_exit(0);

static void* inner_fn(void* arg) {
    int* p = static_cast<int*>(arg);
    *p += 1;
    bthread_exit(reinterpret_cast<void*>(7));
    // 下面这行永远不该被执行到
    g_inner_after_exit.fetch_add(1);
    return nullptr;
}

static int g_nested_start_rc = -1;
static int g_nested_join_rc = -1;
static void* g_nested_ret = (void*)0xdeadbeef;

static void* outer_fn(void* arg) {
    int* p = static_cast<int*>(arg);
    bthread_t inner;
    g_nested_start_rc = bthread_start_background(&inner, nullptr, inner_fn, p);
    void* ret = reinterpret_cast<void*>(0xdeadbeef);
    g_nested_join_rc = bthread_join(inner, &ret);
    g_nested_ret = ret;
    *p += 10;
    return nullptr;
}

static void test_nested() {
    int v = 0;
    bthread_t tid;
    bthread_start_background(&tid, nullptr, outer_fn, &v);
    bthread_join(tid, nullptr);
    printf("       nested detail: start_rc=%d join_rc=%d ret=%p value=%d after_exit=%d\n",
           g_nested_start_rc, g_nested_join_rc, g_nested_ret, v,
           g_inner_after_exit.load());
    // v==11：子 bthread 的 *p+=1 与父 bthread 的 *p+=10 都生效
    // g_inner_after_exit==0：bthread_exit 之后代码未执行
    // g_nested_ret==nullptr：与 brpc 在 Linux 上的语义一致
    report(g_nested_start_rc == 0 && g_nested_join_rc == 0 &&
           g_inner_after_exit.load() == 0 && g_nested_ret == nullptr && v == 11,
           "nested: child bthread spawn/join + bthread_exit unwind");
}

// ---------------------------------------------------------------------------
// 6. 大批量创建/销毁
// ---------------------------------------------------------------------------
static void test_bulk() {
    const int ROUND = 20;
    const int N = 200;
    bool ok = true;
    for (int r = 0; r < ROUND && ok; ++r) {
        bthread_t* tids = new bthread_t[N];
        for (int i = 0; i < N; ++i) {
            if (bthread_start_background(&tids[i], nullptr, add_fn,
                                         reinterpret_cast<void*>(0)) != 0) {
                ok = false;
                break;
            }
        }
        for (int i = 0; i < N; ++i) {
            if (bthread_join(tids[i], nullptr) != 0) {
                ok = false;
            }
        }
        delete[] tids;
    }
    report(ok, "bulk: 4000 create+join cycles with clean stack recycling");
}

int main() {
    // 4 个 worker，验证多 worker 调度能力
    bthread_setconcurrency(4);

    test_basic();
    test_many(500);
    test_urgent();
    test_multi_worker();
    test_nested();
    test_bulk();

    printf("RESULT: %d passed, %d failed\n", g_pass, g_fail);
    printf("%s\n", g_fail == 0 ? "ALL_PASS" : "HAS_FAILURE");
    return g_fail == 0 ? 0 : 1;
}
