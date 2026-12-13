// context_smoke.cpp
//
// Phase 1 验证：bthread 上下文切换（context.h / context.cpp）在 QNX x86_64 上的正确性。
// 只依赖 bthread/context.h，不引入 butil / bthread 其它部分，便于独立交叉编译。
//
// 覆盖点：
//   1. make/jump 基本数据传递（vp 入、返回值出）
//   2. 大量往返切换（栈不被破坏、计数正确）
//   3. 协程栈落在给定区间内 + 协程内调用 printf（验证 16 字节栈对齐）
//   4. callee-saved 寄存器 rbx/rbp/r12-r15 跨切换保持
//   5. xmm6-xmm15 跨切换保持
//   6. preserve_fpu=true 时 MXCSR / x87 控制字被保存并恢复
//   7. preserve_fpu=false 时按设计不保存（值会“泄漏”，验证分支确实被走到）
//   8. 多上下文轮转调度
//
// 输出约定：逐项打印 [PASS]/[FAIL]，末尾打印 ALL_PASS 或 HAS_FAILURE。

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bthread/context.h"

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
// 汇编辅助函数
//   用途：在 C++ 无法可靠控制 callee-saved 寄存器 / xmm 寄存器的场景下，
//         用一小段汇编显式设置这些寄存器，再调用 bthread_jump_fcontext，
//         返回后把寄存器值取出，用于断言“切换前后保持一致”。
//   参数遵循 System V AMD64 ABI：rdi, rsi, rdx, rcx, r8
// ---------------------------------------------------------------------------
extern "C" {
// 设置 rbx/rbp/r12-r15 为 pats[0..5]，切换出去；回来后写入 out[0..5]
void ctx_probe_regs(void** ofc, void* nfc, intptr_t vp,
                    const int64_t* pats, int64_t* out);
// 设置 rbx/rbp/r12-r15 为 pats[0..5]，然后切换出去（不再返回）
void ctx_coro_set_regs(void** ofc, void* nfc, intptr_t vp, const int64_t* pats);
// 设置 xmm6-xmm15 为 pats[0..9]（每个 16 字节），切换出去；回来后写入 out
void ctx_probe_xmm(void** ofc, void* nfc, intptr_t vp,
                   const int64_t* pats, int64_t* out);
void ctx_coro_set_xmm(void** ofc, void* nfc, intptr_t vp, const int64_t* pats);
uint32_t ctx_get_mxcsr(void);
void ctx_set_mxcsr(uint32_t v);
uint32_t ctx_get_fcw(void);
void ctx_set_fcw(uint32_t v);
}

__asm__(
    ".text\n"

    // ---- ctx_probe_regs(rdi=ofc, rsi=nfc, rdx=vp, rcx=pats, r8=out) ----
    ".globl ctx_probe_regs\n"
    ".type ctx_probe_regs,@function\n"
    ".align 16\n"
    "ctx_probe_regs:\n"
    "    pushq %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    subq  $24, %rsp\n"          // 6*8=48 已使 rsp%16==8，再减 24 对齐到 0
    "    movq  %r8, 0(%rsp)\n"        // 保存 out 指针
    "    movq  0(%rcx), %rbx\n"
    "    movq  8(%rcx), %rbp\n"
    "    movq  16(%rcx), %r12\n"
    "    movq  24(%rcx), %r13\n"
    "    movq  32(%rcx), %r14\n"
    "    movq  40(%rcx), %r15\n"
    "    xorl  %ecx, %ecx\n"          // preserve_fpu = false
    "    call  bthread_jump_fcontext\n"
    "    movq  0(%rsp), %rcx\n"       // 取回 out
    "    movq  %rbx, 0(%rcx)\n"
    "    movq  %rbp, 8(%rcx)\n"
    "    movq  %r12, 16(%rcx)\n"
    "    movq  %r13, 24(%rcx)\n"
    "    movq  %r14, 32(%rcx)\n"
    "    movq  %r15, 40(%rcx)\n"
    "    addq  $24, %rsp\n"
    "    popq  %r15\n"
    "    popq  %r14\n"
    "    popq  %r13\n"
    "    popq  %r12\n"
    "    popq  %rbx\n"
    "    popq  %rbp\n"
    "    ret\n"
    ".size ctx_probe_regs,.-ctx_probe_regs\n"

    // ---- ctx_coro_set_regs(rdi=ofc, rsi=nfc, rdx=vp, rcx=pats) ----
    ".globl ctx_coro_set_regs\n"
    ".type ctx_coro_set_regs,@function\n"
    ".align 16\n"
    "ctx_coro_set_regs:\n"
    "    pushq %rbp\n"
    "    pushq %rbx\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    subq  $8, %rsp\n"
    "    movq  0(%rcx), %rbx\n"
    "    movq  8(%rcx), %rbp\n"
    "    movq  16(%rcx), %r12\n"
    "    movq  24(%rcx), %r13\n"
    "    movq  32(%rcx), %r14\n"
    "    movq  40(%rcx), %r15\n"
    "    xorl  %ecx, %ecx\n"
    "    call  bthread_jump_fcontext\n"
    "    hlt\n"                        // 不应返回
    ".size ctx_coro_set_regs,.-ctx_coro_set_regs\n"

    // ---- ctx_probe_xmm(rdi=ofc, rsi=nfc, rdx=vp, rcx=pats, r8=out) ----
    ".globl ctx_probe_xmm\n"
    ".type ctx_probe_xmm,@function\n"
    ".align 16\n"
    "ctx_probe_xmm:\n"
    "    subq  $8, %rsp\n"
    "    movq  %r8, 0(%rsp)\n"
    "    movdqu 0x00(%rcx), %xmm6\n"
    "    movdqu 0x10(%rcx), %xmm7\n"
    "    movdqu 0x20(%rcx), %xmm8\n"
    "    movdqu 0x30(%rcx), %xmm9\n"
    "    movdqu 0x40(%rcx), %xmm10\n"
    "    movdqu 0x50(%rcx), %xmm11\n"
    "    movdqu 0x60(%rcx), %xmm12\n"
    "    movdqu 0x70(%rcx), %xmm13\n"
    "    movdqu 0x80(%rcx), %xmm14\n"
    "    movdqu 0x90(%rcx), %xmm15\n"
    "    xorl  %ecx, %ecx\n"
    "    call  bthread_jump_fcontext\n"
    "    movq  0(%rsp), %rcx\n"
    "    movdqu %xmm6,  0x00(%rcx)\n"
    "    movdqu %xmm7,  0x10(%rcx)\n"
    "    movdqu %xmm8,  0x20(%rcx)\n"
    "    movdqu %xmm9,  0x30(%rcx)\n"
    "    movdqu %xmm10, 0x40(%rcx)\n"
    "    movdqu %xmm11, 0x50(%rcx)\n"
    "    movdqu %xmm12, 0x60(%rcx)\n"
    "    movdqu %xmm13, 0x70(%rcx)\n"
    "    movdqu %xmm14, 0x80(%rcx)\n"
    "    movdqu %xmm15, 0x90(%rcx)\n"
    "    addq  $8, %rsp\n"
    "    ret\n"
    ".size ctx_probe_xmm,.-ctx_probe_xmm\n"

    // ---- ctx_coro_set_xmm(rdi=ofc, rsi=nfc, rdx=vp, rcx=pats) ----
    ".globl ctx_coro_set_xmm\n"
    ".type ctx_coro_set_xmm,@function\n"
    ".align 16\n"
    "ctx_coro_set_xmm:\n"
    "    subq  $8, %rsp\n"
    "    movdqu 0x00(%rcx), %xmm6\n"
    "    movdqu 0x10(%rcx), %xmm7\n"
    "    movdqu 0x20(%rcx), %xmm8\n"
    "    movdqu 0x30(%rcx), %xmm9\n"
    "    movdqu 0x40(%rcx), %xmm10\n"
    "    movdqu 0x50(%rcx), %xmm11\n"
    "    movdqu 0x60(%rcx), %xmm12\n"
    "    movdqu 0x70(%rcx), %xmm13\n"
    "    movdqu 0x80(%rcx), %xmm14\n"
    "    movdqu 0x90(%rcx), %xmm15\n"
    "    xorl  %ecx, %ecx\n"
    "    call  bthread_jump_fcontext\n"
    "    hlt\n"
    ".size ctx_coro_set_xmm,.-ctx_coro_set_xmm\n"

    // ---- MXCSR / x87 控制字读写 ----
    ".globl ctx_get_mxcsr\n"
    ".type ctx_get_mxcsr,@function\n"
    "ctx_get_mxcsr:\n"
    "    subq  $8, %rsp\n"
    "    stmxcsr 0(%rsp)\n"
    "    movl  0(%rsp), %eax\n"
    "    addq  $8, %rsp\n"
    "    ret\n"
    ".size ctx_get_mxcsr,.-ctx_get_mxcsr\n"

    ".globl ctx_set_mxcsr\n"
    ".type ctx_set_mxcsr,@function\n"
    "ctx_set_mxcsr:\n"
    "    subq  $8, %rsp\n"
    "    movl  %edi, 0(%rsp)\n"
    "    ldmxcsr 0(%rsp)\n"
    "    addq  $8, %rsp\n"
    "    ret\n"
    ".size ctx_set_mxcsr,.-ctx_set_mxcsr\n"

    ".globl ctx_get_fcw\n"
    ".type ctx_get_fcw,@function\n"
    "ctx_get_fcw:\n"
    "    subq  $8, %rsp\n"
    "    fnstcw 0(%rsp)\n"
    "    movzwl 0(%rsp), %eax\n"
    "    addq  $8, %rsp\n"
    "    ret\n"
    ".size ctx_get_fcw,.-ctx_get_fcw\n"

    ".globl ctx_set_fcw\n"
    ".type ctx_set_fcw,@function\n"
    "ctx_set_fcw:\n"
    "    subq  $8, %rsp\n"
    "    movw  %di, 0(%rsp)\n"
    "    fldcw 0(%rsp)\n"
    "    addq  $8, %rsp\n"
    "    ret\n"
    ".size ctx_set_fcw,.-ctx_set_fcw\n"

    ".section .note.GNU-stack,\"\",%progbits\n"
    ".previous\n"
);

// ---------------------------------------------------------------------------
// 1. 基本数据传递
// ---------------------------------------------------------------------------
namespace t1 {
static bthread_fcontext_t g_main;
static bthread_fcontext_t g_coro;
static intptr_t g_in = -1;
static int g_resumed = 0;

static void entry(intptr_t vp) {
    g_in = vp;
    bthread_jump_fcontext(&g_coro, g_main, vp + 1, false);
    g_resumed = 1;  // 若被再次调度说明逻辑异常
}

static void run() {
    const size_t SZ = 128 * 1024;
    char* stk = (char*)malloc(SZ);
    g_coro = bthread_make_fcontext(stk + SZ, SZ, entry);
    intptr_t r = bthread_jump_fcontext(&g_main, g_coro, 42, false);
    report(g_in == 42 && r == 43 && !g_resumed,
           "basic: vp 传入正确、回传值 = vp+1");
    free(stk);
}
}  // namespace t1

// ---------------------------------------------------------------------------
// 2. 200000 次往返
// ---------------------------------------------------------------------------
namespace t2 {
static bthread_fcontext_t g_main;
static bthread_fcontext_t g_coro;

static void entry(intptr_t vp) {
    intptr_t v = vp;
    for (;;) {
        v = bthread_jump_fcontext(&g_coro, g_main, v + 1, false);
    }
}

static void run() {
    const size_t SZ = 64 * 1024;
    char* stk = (char*)malloc(SZ);
    g_coro = bthread_make_fcontext(stk + SZ, SZ, entry);
    const int N = 200000;
    intptr_t v = 0;
    for (int i = 0; i < N; ++i) {
        v = bthread_jump_fcontext(&g_main, g_coro, v, false);
    }
    report(v == (intptr_t)N, "loop: 200000 次往返，计数正确");
    free(stk);
}
}  // namespace t2

// ---------------------------------------------------------------------------
// 3. 栈区间 + 协程内 printf（栈对齐）
// ---------------------------------------------------------------------------
namespace t3 {
static bthread_fcontext_t g_main;
static bthread_fcontext_t g_coro;
static uintptr_t g_lo = 0, g_hi = 0;
static int g_in_range = 0;

static void entry(intptr_t vp) {
    // 强制产生真实栈帧
    char local[64];
    memset(local, (int)(vp & 0xff), sizeof(local));
    uintptr_t p = (uintptr_t)&local;
    g_in_range = (p >= g_lo && p < g_hi);
    // 9 个变参，迫使 printf 使用栈上的变参区；若 %rsp 未按 16 字节对齐会崩溃
    printf("  coro: vp=%ld local=%p range=[%p,%p)\n",
           (long)vp, (void*)p, (void*)g_lo, (void*)g_hi);
    printf("  coro: varargs %d %d %d %d %d %d %d %d %d\n",
           1, 2, 3, 4, 5, 6, 7, 8, 9);
    bthread_jump_fcontext(&g_coro, g_main, 99, false);
}

static void run() {
    const size_t SZ = 64 * 1024;
    char* stk = (char*)malloc(SZ);
    g_lo = (uintptr_t)stk;
    g_hi = (uintptr_t)(stk + SZ);
    g_coro = bthread_make_fcontext(stk + SZ, SZ, entry);
    intptr_t r = bthread_jump_fcontext(&g_main, g_coro, 7, false);
    report(g_in_range && r == 99,
           "stack: 协程栈落在给定区间、协程内 printf 正常");
    free(stk);
}
}  // namespace t3

// ---------------------------------------------------------------------------
// 4. callee-saved 寄存器 rbx/rbp/r12-r15
// ---------------------------------------------------------------------------
namespace t4 {
static bthread_fcontext_t g_main;
static bthread_fcontext_t g_coro;
static int g_called = 0;
static int64_t g_pats[6] = {
    0x1111111111111111LL, 0x2222222222222222LL, 0x3333333333333333LL,
    0x4444444444444444LL, 0x5555555555555555LL, 0x6666666666666666LL,
};

static void entry(intptr_t) {
    g_called = 1;
    int64_t dead[6];
    for (int i = 0; i < 6; ++i) {
        dead[i] = (int64_t)0xDEAD000000000000LL + (i + 1);
    }
    bthread_fcontext_t scratch;
    ctx_coro_set_regs(&scratch, g_main, 0, dead);
}

static void run() {
    const size_t SZ = 64 * 1024;
    char* stk = (char*)malloc(SZ);
    g_coro = bthread_make_fcontext(stk + SZ, SZ, entry);
    int64_t out[6] = {0};
    ctx_probe_regs(&g_main, g_coro, 0, g_pats, out);
    int bad = 0;
    for (int i = 0; i < 6; ++i) {
        if (out[i] != g_pats[i]) {
            ++bad;
            printf("  reg[%d]: got %016llx want %016llx\n", i,
                   (unsigned long long)out[i], (unsigned long long)g_pats[i]);
        }
    }
    report(g_called && bad == 0,
           "callee-saved: rbx/rbp/r12-r15 跨切换保持");
    free(stk);
}
}  // namespace t4

// ---------------------------------------------------------------------------
// 5. xmm6 - xmm15
// ---------------------------------------------------------------------------
namespace t5 {
static bthread_fcontext_t g_main;
static bthread_fcontext_t g_coro;
static int g_called = 0;
static int64_t g_pats[20] = {
    0x0111111111111111LL, 0x0222222222222222LL,
    0x0333333333333333LL, 0x0444444444444444LL,
    0x0555555555555555LL, 0x0666666666666666LL,
    0x0777777777777777LL, 0x0888888888888888LL,
    0x0999999999999999LL, 0x0AAAAAAAAAAAAAAALL,
    0x0BBBBBBBBBBBBBBBLL, 0x0CCCCCCCCCCCCCCCLL,
    0x0DDDDDDDDDDDDDDDLL, 0x0EEEEEEEEEEEEEEELL,
    0x0FFFFFFFFFFFFFFFLL, 0x0FEDCBA987654321LL,
    0x0123456789ABCDEFLL, 0x00000000DEADBEEFLL,
    0x00000000CAFEBABELL, 0x0000000012345678LL,
};
static int64_t g_dead[20] = {
    0x0DEAD00000000001LL, 0x0DEAD00000000002LL,
    0x0DEAD00000000003LL, 0x0DEAD00000000004LL,
    0x0DEAD00000000005LL, 0x0DEAD00000000006LL,
    0x0DEAD00000000007LL, 0x0DEAD00000000008LL,
    0x0DEAD00000000009LL, 0x0DEAD0000000000ALL,
    0x0DEAD0000000000BLL, 0x0DEAD0000000000CLL,
    0x0DEAD0000000000DLL, 0x0DEAD0000000000ELL,
    0x0DEAD0000000000FLL, 0x0DEAD00000000010LL,
    0x0DEAD00000000011LL, 0x0DEAD00000000012LL,
    0x0DEAD00000000013LL, 0x0DEAD00000000014LL,
};

static void entry(intptr_t) {
    g_called = 1;
    bthread_fcontext_t scratch;
    ctx_coro_set_xmm(&scratch, g_main, 0, g_dead);
}

static void run() {
    const size_t SZ = 64 * 1024;
    char* stk = (char*)malloc(SZ);
    g_coro = bthread_make_fcontext(stk + SZ, SZ, entry);
    int64_t out[20];
    memset(out, 0, sizeof(out));
    ctx_probe_xmm(&g_main, g_coro, 0, g_pats, out);
    int bad = 0;
    for (int i = 0; i < 20; ++i) {
        if (out[i] != g_pats[i]) {
            ++bad;
            printf("  xmm[%d]: got %016llx want %016llx\n", i,
                   (unsigned long long)out[i], (unsigned long long)g_pats[i]);
        }
    }
    report(g_called && bad == 0, "xmm: xmm6-xmm15 跨切换保持");
    free(stk);
}
}  // namespace t5

// ---------------------------------------------------------------------------
// 6. preserve_fpu = true
// ---------------------------------------------------------------------------
namespace t6 {
static bthread_fcontext_t g_main;
static bthread_fcontext_t g_coro;
static const uint32_t MY_MX = 0x1F80u | (2u << 13);  // 向上取整
static const uint32_t MY_FCW = 0x0F7Fu;              // RC=11（向零取整）

static void entry(intptr_t) {
    // 协程改成另一组值，jump 回来时若正确恢复，主上下文应看到 MY_MX/MY_FCW
    ctx_set_mxcsr(0x1F80u);
    ctx_set_fcw(0x037Fu);
    bthread_jump_fcontext(&g_coro, g_main, 0, true);
}

static void run() {
    uint32_t old_mx = ctx_get_mxcsr();
    uint32_t old_fcw = ctx_get_fcw();
    const size_t SZ = 64 * 1024;
    char* stk = (char*)malloc(SZ);
    g_coro = bthread_make_fcontext(stk + SZ, SZ, entry);

    ctx_set_mxcsr(MY_MX);
    ctx_set_fcw(MY_FCW);
    bthread_jump_fcontext(&g_main, g_coro, 0, true);
    uint32_t mx = ctx_get_mxcsr();
    uint32_t fcw = ctx_get_fcw();

    int ok = (mx == MY_MX) && ((fcw & 0xFFFFu) == MY_FCW);
    if (!ok) {
        printf("  mxcsr: got 0x%08x want 0x%08x\n", mx, MY_MX);
        printf("  fcw  : got 0x%04x   want 0x%04x\n", fcw & 0xFFFFu, MY_FCW);
    }
    report(ok, "fpu: preserve_fpu=true 恢复 MXCSR 与 x87 控制字");

    ctx_set_mxcsr(old_mx);
    ctx_set_fcw(old_fcw);
    free(stk);
}
}  // namespace t6

// ---------------------------------------------------------------------------
// 7. preserve_fpu = false（按设计不保存，值会泄漏）
// ---------------------------------------------------------------------------
namespace t7 {
static bthread_fcontext_t g_main;
static bthread_fcontext_t g_coro;
static const uint32_t MY_MX = 0x1F80u | (3u << 13);  // 向零取整
static const uint32_t MY_FCW = 0x037Fu;

static void entry(intptr_t) {
    ctx_set_mxcsr(0x1F80u);
    ctx_set_fcw(0x037Fu);
    bthread_jump_fcontext(&g_coro, g_main, 0, false);  // 不恢复
}

static void run() {
    uint32_t old_mx = ctx_get_mxcsr();
    uint32_t old_fcw = ctx_get_fcw();
    const size_t SZ = 64 * 1024;
    char* stk = (char*)malloc(SZ);
    g_coro = bthread_make_fcontext(stk + SZ, SZ, entry);

    ctx_set_mxcsr(MY_MX);
    ctx_set_fcw(MY_FCW);
    bthread_jump_fcontext(&g_main, g_coro, 0, false);
    uint32_t mx = ctx_get_mxcsr();
    uint32_t fcw = ctx_get_fcw();

    // preserve_fpu=false 时协程设置的值应“泄漏”回主上下文
    int ok = ((mx & 0xFFC0u) == (0x1F80u & 0xFFC0u)) &&
             ((fcw & 0x0F3Fu) == (0x037Fu & 0x0F3Fu));
    if (!ok) {
        printf("  mxcsr: got 0x%08x want 0x%08x\n", mx, 0x1F80u);
        printf("  fcw  : got 0x%04x   want 0x%04x\n", fcw & 0xFFFFu, 0x037Fu);
    }
    report(ok, "fpu: preserve_fpu=false 不恢复（符合设计）");

    ctx_set_mxcsr(old_mx);
    ctx_set_fcw(old_fcw);
    free(stk);
}
}  // namespace t7

// ---------------------------------------------------------------------------
// 8. 多上下文轮转
// ---------------------------------------------------------------------------
namespace t8 {
struct Arg {
    int id;
    long count;
};

static const int NC = 8;
static const int ROUNDS = 5000;
static bthread_fcontext_t g_ctx[NC];
static bthread_fcontext_t g_sched;
static Arg g_args[NC];

static void entry(intptr_t vp) {
    Arg* a = (Arg*)vp;
    for (;;) {
        a->count++;
        bthread_jump_fcontext(&g_ctx[a->id], g_sched, vp, false);
    }
}

static void run() {
    const size_t SZ = 64 * 1024;
    static char* stacks[NC];
    for (int i = 0; i < NC; ++i) {
        stacks[i] = (char*)malloc(SZ);
        g_args[i].id = i;
        g_args[i].count = 0;
        g_ctx[i] = bthread_make_fcontext(stacks[i] + SZ, SZ, entry);
    }
    for (int r = 0; r < ROUNDS; ++r) {
        for (int i = 0; i < NC; ++i) {
            bthread_jump_fcontext(&g_sched, g_ctx[i], (intptr_t)&g_args[i], false);
        }
    }
    int ok = 1;
    for (int i = 0; i < NC; ++i) {
        if (g_args[i].count != ROUNDS) {
            ok = 0;
            printf("  ctx[%d]: count=%ld want %d\n", i, g_args[i].count, ROUNDS);
        }
    }
    report(ok, "multi: 8 个上下文轮转 40000 次，各自计数正确");
    for (int i = 0; i < NC; ++i) free(stacks[i]);
}
}  // namespace t8

int main() {
    printf("== context_smoke (QNX x86_64) ==\n");
    fflush(stdout);

    t1::run();
    t2::run();
    t3::run();
    t4::run();
    t5::run();
    t6::run();
    t7::run();
    t8::run();

    printf("RESULT: %d passed, %d failed\n", g_pass, g_fail);
    printf("%s\n", g_fail == 0 ? "ALL_PASS" : "HAS_FAILURE");
    fflush(stdout);
    return g_fail == 0 ? 0 : 1;
}
