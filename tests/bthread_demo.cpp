// bthread QNX 移植 —— 录屏演示程序
//
// 设计目标（与 smoke/stress 测试不同）：
//   1. 每一节输出都带 [EVIDENCE] 标记，方便视频里暂停讲解；
//   2. 关键数字都能被 QNX 内核交叉验证：程序在"1 万个协程同时存活"时
//      会故意停留十几秒，并把自身 PID 打出来，让你在另一个控制台敲
//          pidin -p <PID> threads
//      由 QNX 内核告诉你这个进程到底有几个线程（4 个 worker + 1 个 main）；
//   3. 全程不用脚本也能跑：手动敲 /tmp/demo 即可，参数都写在程序里。
//
// 用法（QNX 里）:
//   /tmp/demo            # 前台跑，按节输出
//   /tmp/demo &          # 后台跑，再用 pidin -p $! threads 抓内核视角
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>

#include <atomic>
#include <map>
#include <mutex>

#include "bthread/bthread.h"
#include "bthread/context.h"   // bthread_make_fcontext / bthread_jump_fcontext

namespace {

std::atomic<int> g_started(0);
std::atomic<int> g_finished(0);

// 每个 worker 执行了多少个 bthread：key = worker 的 pthread_t
std::mutex g_dist_mutex;
std::map<uint64_t, long> g_dist;

int64_t now_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

void record_worker() {
    uint64_t id = (uint64_t)pthread_self();
    std::lock_guard<std::mutex> guard(g_dist_mutex);
    g_dist[id]++;
}

// 记录"我是在哪个 worker 上被执行的"，用于第 2 节的工作窃取分布
void* dist_fn(void*) {
    record_worker();
    // 每个任务忙等 20 微秒：任务太短的话，创建线程自己就把队列里的活干完了，
    // 看不到工作窃取；有一定耗时才能让其他 worker 有机会来偷。
    int64_t end = now_ns() + 20 * 1000;
    while (now_ns() < end) {
    }
    return NULL;
}

// ---------------- 第 1 节：万级协程同时存活 ----------------
// 每个 bthread 睡 12 秒，这 12 秒内它们全部活着（挂在定时器上，不占 CPU），
// 正好留出时间让你敲 pidin 验证"进程里只有 5 个线程"。
const int kMany = 10000;
const uint64_t kHoldUs = 12 * 1000 * 1000;

// 本版 brpc 没有 bthread_detach，因此保留句柄，退出后统一 join
bthread_t g_many_th[kMany];

void* hold_fn(void*) {
    g_started.fetch_add(1, std::memory_order_relaxed);
    bthread_usleep(kHoldUs);
    g_finished.fetch_add(1, std::memory_order_relaxed);
    return NULL;
}

// ---------------- 第 3 节：上下文切换延迟 ----------------
// 关键：必须"始终有下一个就绪任务"，yield 才会直接切走；
// 如果只有一个任务（无就绪任务），yield 会走 futex 模拟的挂起/唤醒路径，
// 测到的是挂起开销（约 16 微秒），不是切换开销。
// 这里用两个协程对打，每一次 yield 都必然切到同伴。
const long kPing = 100000;
std::atomic<long> g_pings(0);

void* ping_fn(void*) {
    for (long i = 0; i < kPing; ++i) {
        g_pings.fetch_add(1, std::memory_order_relaxed);
        bthread_yield();
    }
    return NULL;
}

// ---------------- 第 4 节：创建/join 吞吐 ----------------
const long kThroughput = 20000;

void* noop_fn(void*) {
    return NULL;
}

// ---------------- 第 5 节：纯汇编级上下文切换 ----------------
// 直接调用移植过来的 fcontext 汇编（不经过调度器、不入队、不唤醒），
// 这才是"用户态切换"的裸开销，用于和第 3 节的完整 yield 开销做区分。
namespace fctx {
bthread_fcontext_t g_main;
bthread_fcontext_t g_coro;

void entry(intptr_t vp) {
    intptr_t v = vp;
    for (;;) {
        v = bthread_jump_fcontext(&g_coro, g_main, v + 1, false);
    }
}
}  // namespace fctx

void section(const char* title) {
    printf("\n==================================================\n");
    printf("== %s\n", title);
    printf("==================================================\n");
    fflush(stdout);
}

}  // namespace

int main() {
    // 固定 4 个 worker：配合"10000 个协程 : 4 个内核线程"的对比说法
    bthread_setconcurrency(4);
    bthread_usleep(300 * 1000);  // 等 worker 数量收敛
    const int concurrency = bthread_getconcurrency();
    printf("bthread on QNX 8.0 -- Live M:N Concurrency Benchmark\n");
    printf("[EVIDENCE] this process pid = %d | TaskGroup workers = %d\n",
           (int)getpid(), concurrency);
    fflush(stdout);

    // ---------- 第 1 节 ----------
    section("1. M:N Scheduling: 10000 Live Coroutines");
    // 默认栈是 1MB（stack_size_normal），1 万个就是 10GB，2GB 虚拟机会 OOM。
    // 用 BTHREAD_ATTR_SMALL（32KB 栈）后，1 万个约 360MB。
    bthread_attr_t small_attr = BTHREAD_ATTR_SMALL;
    // 分批投递：一次猛推 1 万个会让远程队列（容量 2048）溢出，
    // brpc 会打 "ready_to_run_remote] _remote_rq is full" 错误日志。
    // 每 512 个让出 1ms，队列就能被 worker 排空，日志干净、时间也几乎不变。
    const int kBatch = 512;
    int64_t t0 = now_ns();
    for (int i = 0; i < kMany; ++i) {
        if (i != 0 && i % kBatch == 0) {
            bthread_usleep(1000);
        }
        if (bthread_start_background(&g_many_th[i], &small_attr, hold_fn, NULL) != 0) {
            printf("[FAIL] failed to create bthread #%d\n", i);
            return 1;
        }
    }
    int64_t t1 = now_ns();
    // 等全部进入运行态（都执行过 g_started++）；给了上限，避免栈不够时死等
    int64_t wait_deadline = now_ns() + 60LL * 1000000000LL;
    while (g_started.load(std::memory_order_relaxed) < kMany) {
        if (now_ns() > wait_deadline) {
            printf("[FAIL] only %d/%d coroutines started (insufficient stack/memory?)\n",
                   g_started.load(), kMany);
            return 1;
        }
        bthread_usleep(1000);
    }
    int64_t t2 = now_ns();

    printf("[EVIDENCE] created %d bthreads (32 KB stack) in %.1f ms\n",
           kMany, (t1 - t0) / 1e6);
    printf("[EVIDENCE] all %d entered running state in %.1f ms\n",
           kMany, (t2 - t1) / 1e6);
    printf("[EVIDENCE] live coroutines = %d  (M:N over %d kernel threads)\n",
           g_started.load(), concurrency + 2);
    printf(">>> inspect kernel threads: pidin -p %d threads  (expect %d = %d workers + main + timer)\n",
           (int)getpid(), concurrency + 2, concurrency);
    printf(">>> inspect memory layout : pidin -p %d mem\n", (int)getpid());
    fflush(stdout);

    // 陪跑 10 秒，保证你有时间敲命令；协程本身 12 秒后才退出
    bthread_usleep(10 * 1000 * 1000);

    printf("[EVIDENCE] distinct worker pthreads observed: see Section 2\n");

    // 等所有协程自然退出，避免影响后续测量
    int64_t fin_deadline = now_ns() + 60LL * 1000000000LL;
    while (g_finished.load(std::memory_order_relaxed) < kMany) {
        if (now_ns() > fin_deadline) {
            printf("[FAIL] only %d/%d coroutines finished\n", g_finished.load(), kMany);
            return 1;
        }
        bthread_usleep(200 * 1000);
    }
    for (int i = 0; i < kMany; ++i) {
        bthread_join(g_many_th[i], NULL);
    }
    printf("[PASS] all %d coroutines completed cleanly\n", g_finished.load());

    // ---------- 第 2 节 ----------
    section("2. Work-Stealing: Task Distribution Across Workers");
    // 一次性批量派发 4000 个任务，再统一 join：
    // 这样队列里会堆积任务，空闲 worker 才有机会"偷"，进而看出负载均衡。
    const int kDistTasks = 4000;
    g_dist.clear();
    bthread_t ths[kDistTasks];
    for (int i = 0; i < kDistTasks; ++i) {
        bthread_start_background(&ths[i], NULL, dist_fn, NULL);
    }
    for (int i = 0; i < kDistTasks; ++i) {
        bthread_join(ths[i], NULL);
    }
    {
        std::lock_guard<std::mutex> guard(g_dist_mutex);
        printf("[EVIDENCE] %d burst tasks distributed across %zu workers:\n",
               kDistTasks, g_dist.size());
        long sum = 0;
        for (std::map<uint64_t, long>::const_iterator it = g_dist.begin();
             it != g_dist.end(); ++it) {
            printf("           worker 0x%llx executed %4ld tasks (%.0f%%)\n",
                   (unsigned long long)it->first, it->second,
                   100.0 * it->second / kDistTasks);
            sum += it->second;
        }
        printf("[EVIDENCE] distribution total = %ld (expected %d)\n", sum, kDistTasks);
        if (sum != kDistTasks) {
            printf("[FAIL] task count mismatch\n");
            return 1;
        }
    }

    // ---------- 第 3 节 ----------
    section("3. Full Scheduler Switch Latency (bthread_yield, 4 workers)");
    // 说明：bthread_setconcurrency(1) 会被 brpc 拒绝（Invalid concurrency=1），
    // 所以这里就在 4 个 worker 下测：包含入队、必要时跨 worker 迁移、
    // 以及用 pthread condvar 模拟 futex 的唤醒成本。
    // 纯栈切换的裸开销见第 5 节。
    bthread_t pa, pb;
    int64_t y0 = now_ns();
    bthread_start_background(&pa, NULL, ping_fn, NULL);
    bthread_start_background(&pb, NULL, ping_fn, NULL);
    bthread_join(pa, NULL);
    bthread_join(pb, NULL);
    int64_t y1 = now_ns();
    // 每次 yield 都会切到同伴，所以切换次数 ≈ 两个协程的循环次数之和
    double switches = 2.0 * kPing;
    double per = (double)(y1 - y0) / switches;
    printf("[EVIDENCE] %ld yields (~%.0f switches) elapsed %.1f ms\n",
           kPing * 2, switches, (y1 - y0) / 1e6);
    printf("[EVIDENCE] single full-scheduler switch ~ %.0f ns (incl. SimuFutex wake)\n", per);

    // ---------- 第 4 节 ----------
    section("4. Create + Join Throughput");
    int64_t p0 = now_ns();
    for (long i = 0; i < kThroughput; ++i) {
        bthread_t th;
        bthread_start_background(&th, NULL, noop_fn, NULL);
        bthread_join(th, NULL);
    }
    int64_t p1 = now_ns();
    double secs = (p1 - p0) / 1e9;
    printf("[EVIDENCE] %ld create+join in %.0f ms (%.0f ops/s)\n",
           kThroughput, (p1 - p0) / 1e6, kThroughput / secs);

    // ---------- 第 5 节 ----------
    section("5. Raw Assembly Context Switch (fcontext, bypasses scheduler)");
    const size_t kStackSz = 64 * 1024;
    char* stk = (char*)malloc(kStackSz);
    fctx::g_coro = bthread_make_fcontext(stk + kStackSz, kStackSz, fctx::entry);
    const long kJumps = 200000;
    intptr_t v = 0;
    int64_t f0 = now_ns();
    for (long i = 0; i < kJumps; ++i) {
        v = bthread_jump_fcontext(&fctx::g_main, fctx::g_coro, v, false);
    }
    int64_t f1 = now_ns();
    free(stk);
    printf("[EVIDENCE] %ld assembly fcontext switches elapsed %.1f ms (count=%ld)\n",
           kJumps, (f1 - f0) / 1e6, (long)v);
    printf("[EVIDENCE] single user-space stack switch ~ %.0f ns (no scheduler/lock/wake)\n",
           (double)(f1 - f0) / kJumps);

    section("Demo Complete");
    printf("RESULT: demo finished\n");
    return 0;
}
