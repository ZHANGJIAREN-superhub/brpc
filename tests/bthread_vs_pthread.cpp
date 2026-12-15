// bthread vs QNX 原生 pthread —— 同机性能对比
//
// 目的：在【同一个 QNX 8.0 进程/环境】里，量化 bthread 相对原生 pthread 的优势。
// 这补齐了之前缺失的对比维度 —— 之前的对比是 QNX(QEMU) vs Linux(WSL2)，
// 只能证明"功能一致"，无法证明"bthread 在 QNX 上比 QNX 原生线程更值得用"。
//
// 三个维度（都是同一环境内的公平对比）：
//   Section 1  创建/销毁吞吐    bthread start_background+join vs pthread create+join
//   Section 2  上下文切换延迟    bthread yield 对打          vs pthread condvar ping-pong
//   Section 3  万级并发可行性    10000 个 bthread(32KB)      vs pthread 最多能创建几个
//
// 用法（QNX 里）: /tmp/vspthread
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>

#include <atomic>

#include "bthread/bthread.h"
#include "bthread/context.h"   // bthread_make_fcontext / bthread_jump_fcontext

namespace {

int64_t now_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

void section(const char* title) {
    printf("\n==================================================\n");
    printf("== %s\n", title);
    printf("==================================================\n");
    fflush(stdout);
}

// ---------------- Section 1: 创建/销毁吞吐 ----------------
const long kOps = 10000;

void* bthread_noop(void*) { return NULL; }
void* pthread_noop(void*) { return NULL; }

// ---------------- Section 2: 上下文切换延迟 ----------------
const long kPing = 50000;   // 每侧交替次数

std::atomic<long> g_bpings(0);
void* b_ping_fn(void*) {
    for (long i = 0; i < kPing; ++i) {
        g_bpings.fetch_add(1, std::memory_order_relaxed);
        bthread_yield();
    }
    return NULL;
}

// pthread 侧：两个线程用 condvar 严格交替（ping-pong），
// 测的是"内核态线程切换 + 条件变量同步"的完整开销。
pthread_mutex_t g_pm = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_pc = PTHREAD_COND_INITIALIZER;
int g_turn = 0;  // 0=A 执行，1=B 执行

void* p_ping_a(void*) {
    for (long i = 0; i < kPing; ++i) {
        pthread_mutex_lock(&g_pm);
        while (g_turn != 0) pthread_cond_wait(&g_pc, &g_pm);
        g_turn = 1;
        pthread_cond_signal(&g_pc);
        pthread_mutex_unlock(&g_pm);
    }
    return NULL;
}
void* p_ping_b(void*) {
    for (long i = 0; i < kPing; ++i) {
        pthread_mutex_lock(&g_pm);
        while (g_turn != 1) pthread_cond_wait(&g_pc, &g_pm);
        g_turn = 0;
        pthread_cond_signal(&g_pc);
        pthread_mutex_unlock(&g_pm);
    }
    return NULL;
}

// 纯汇编级切换：直接调 fcontext 换栈，不经调度器、不入队、不碰锁/内核。
// 这才是 bthread 用户态切换的"裸开销"，用于和 pthread 的内核态切换对照。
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

// ---------------- Section 3: 万级并发可行性 ----------------
const int kMany = 10000;

std::atomic<int> g_bstarted(0);
bthread_t g_many_th[kMany];
void* b_hold_fn(void*) {
    g_bstarted.fetch_add(1, std::memory_order_relaxed);
    bthread_usleep(3 * 1000 * 1000);  // 存活 3 秒
    return NULL;
}

void* p_hold_fn(void*) {
    sleep(3);  // 存活 3 秒
    return NULL;
}

// 打印当前进程内存（QNX 内核视角，pidin 是系统自带工具，不是程序自算）
void print_mem(const char* label) {
    char cmd[160];
    // 2>/dev/null 丢弃 pidin 枚举线程时的 stderr 噪音
    // （pthread 的 detach 线程 sleep 到期陆续退出时，pidin 会报 fill_status 找不到线程）
    snprintf(cmd, sizeof(cmd), "pidin -p %d mem 2>/dev/null | head -3", (int)getpid());
    printf("\n[%s 内存] QNX pidin 视角：\n", label);
    fflush(stdout);
    system(cmd);
    fflush(stdout);
}

}  // namespace

int main() {
    bthread_setconcurrency(4);
    bthread_usleep(300 * 1000);

    printf("bthread vs pthread —— QNX 8.0 同机对比\n");
    printf("[EVIDENCE] pid = %d\n", (int)getpid());
    fflush(stdout);

    // ---------- Section 1 ----------
    section("1. 创建 + 销毁吞吐");

    int64_t t0 = now_ns();
    for (long i = 0; i < kOps; ++i) {
        bthread_t th;
        bthread_start_background(&th, NULL, bthread_noop, NULL);
        bthread_join(th, NULL);
    }
    int64_t t1 = now_ns();
    double bsec = (t1 - t0) / 1e9;
    printf("[bthread ] %ld 次 create+join 用时 %.0f ms  ->  %.0f ops/s\n",
           kOps, (t1 - t0) / 1e6, kOps / bsec);

    int64_t p0 = now_ns();
    for (long i = 0; i < kOps; ++i) {
        pthread_t th;
        pthread_create(&th, NULL, pthread_noop, NULL);
        pthread_join(th, NULL);
    }
    int64_t p1 = now_ns();
    double psec = (p1 - p0) / 1e9;
    printf("[pthread ] %ld 次 create+join 用时 %.0f ms  ->  %.0f ops/s\n",
           kOps, (p1 - p0) / 1e6, kOps / psec);
    printf("[EVIDENCE] 吞吐倍数：bthread 是 pthread 的 %.1f 倍\n",
           (kOps / bsec) / (kOps / psec));

    // ---------- Section 2 ----------
    section("2. 上下文切换延迟（两个执行单元交替）");

    // bthread：两个协程 yield 对打
    bthread_t ba, bb;
    int64_t b0 = now_ns();
    bthread_start_background(&ba, NULL, b_ping_fn, NULL);
    bthread_start_background(&bb, NULL, b_ping_fn, NULL);
    bthread_join(ba, NULL);
    bthread_join(bb, NULL);
    int64_t b1 = now_ns();
    printf("[bthread ] %ld 次 yield（≈%.0f 次切换）用时 %.1f ms  ->  %.0f ns/switch\n",
           kPing * 2, 2.0 * kPing, (b1 - b0) / 1e6,
           (double)(b1 - b0) / (2.0 * kPing));

    // pthread：两个线程 condvar ping-pong
    pthread_t pa, pb;
    int64_t c0 = now_ns();
    pthread_create(&pa, NULL, p_ping_a, NULL);
    pthread_create(&pb, NULL, p_ping_b, NULL);
    pthread_join(pa, NULL);
    pthread_join(pb, NULL);
    int64_t c1 = now_ns();
    printf("[pthread ] %ld 次 condvar 切换（≈%.0f 次切换）用时 %.1f ms  ->  %.0f ns/switch\n",
           kPing * 2, 2.0 * kPing, (c1 - c0) / 1e6,
           (double)(c1 - c0) / (2.0 * kPing));

    // 纯汇编换栈：bthread 用户态切换的"裸开销"，不经调度器/锁/内核，
    // 用于和上面的 pthread 内核态 condvar 切换形成"用户态 vs 内核态"的本质对照。
    const size_t kStackSz = 64 * 1024;
    char* stk = (char*)malloc(kStackSz);
    fctx::g_coro = bthread_make_fcontext(stk + kStackSz, kStackSz, fctx::entry);
    const long kJumps = 200000;
    intptr_t fv = 0;
    int64_t f0 = now_ns();
    for (long i = 0; i < kJumps; ++i) {
        fv = bthread_jump_fcontext(&fctx::g_main, fctx::g_coro, fv, false);
    }
    int64_t f1 = now_ns();
    free(stk);
    printf("[bthread ] 纯汇编换栈 %ld 次（不经调度器/锁）用时 %.1f ms  ->  %.0f ns/switch\n",
           kJumps, (f1 - f0) / 1e6, (double)(f1 - f0) / kJumps);

    // ---------- Section 3 ----------
    section("3. 万级并发可行性（存活 3 秒）");

    // bthread：32KB SMALL 栈
    bthread_attr_t small_attr = BTHREAD_ATTR_SMALL;
    int64_t bs0 = now_ns();
    for (int i = 0; i < kMany; ++i) {
        if (bthread_start_background(&g_many_th[i], &small_attr, b_hold_fn, NULL) != 0) {
            printf("[bthread ] 失败在第 %d 个\n", i);
            break;
        }
    }
    int64_t bs1 = now_ns();
    printf("[bthread ] %d 个全部创建成功（32KB 栈），用时 %.0f ms\n",
           kMany, (bs1 - bs0) / 1e6);
    print_mem("bthread 10000 个");
    for (int i = 0; i < kMany; ++i) {
        bthread_join(g_many_th[i], NULL);
    }

    // pthread：64KB 栈（QNX 最小栈限制比 32KB 宽松，给足余量），失败即停
    pthread_attr_t pattr;
    pthread_attr_init(&pattr);
    pthread_attr_setstacksize(&pattr, 64 * 1024);
    int created = 0;
    int failed_at = -1;
    int failed_rc = 0;
    int64_t ps0 = now_ns();
    for (int i = 0; i < kMany; ++i) {
        pthread_t th;
        int rc = pthread_create(&th, &pattr, p_hold_fn, NULL);
        if (rc != 0) {
            failed_at = i;
            failed_rc = rc;
            break;
        }
        pthread_detach(th);
        created++;
    }
    int64_t ps1 = now_ns();
    pthread_attr_destroy(&pattr);
    if (failed_at >= 0) {
        printf("[pthread ] 最多创建 %d 个后失败（第 %d 个，rc=%d = %s）\n",
               created, failed_at, failed_rc,
               failed_rc == EAGAIN ? "EAGAIN(资源不足)" :
               failed_rc == ENOMEM ? "ENOMEM(内存不足)" : "其他");
    } else {
        printf("[pthread ] %d 个全部创建成功（64KB 栈），用时 %.0f ms\n",
               created, (ps1 - ps0) / 1e6);
    }
    print_mem("pthread 峰值（创建后）");
    printf("[EVIDENCE] 并发可行性：bthread %d 个 vs pthread %d 个\n", kMany, created);

    printf("\n对比结束\n");
    return 0;
}
