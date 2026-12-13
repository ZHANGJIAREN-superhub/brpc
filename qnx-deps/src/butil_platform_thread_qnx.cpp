// QNX 移植补丁源文件：butil::PlatformThread 的平台相关部分
//
// 背景：上游把 PlatformThread 拆成 platform_thread_posix.cc（通用逻辑）+
//       platform_thread_linux.cc / _freebsd.cc / _mac.mm（平台相关部分）。
//       QNX 没有对应实现，但只有三个函数是平台相关的：
//         SetName / SetNameSimple / SetThreadPriority
//       其中 GetName 已经在 posix.cc 里实现（读 TLS 名字），不需要重写。
//
// QNX 提供的等价能力：
//   pthread_setname_np(pthread_t, const char*)  —— 直接给线程命名
//   （Linux 用的是 prctl(PR_SET_NAME)，QNX 没有 prctl）
//
// 注意：QNX 的线程名上限是 _NTO_THREAD_NAME_MAX（15 字符 + '\0'），
//       超长部分会被截断，这与 Linux 的行为一致，不影响功能。
#include <pthread.h>
#include <string.h>

#include "butil/threading/platform_thread.h"

namespace butil {

namespace {

// 与 posix.cc 的 GetName() 约定一致：线程名存在 TLS 里。
// 这里只用于 "GetName() 能读回自己设的名字"，真实名字已交给内核。
__thread char g_tls_thread_name[64] = {0};

}  // namespace

// static
void PlatformThread::SetName(const char* name) {
    SetNameSimple(name);
}

// static
void PlatformThread::SetNameSimple(const char* name) {
    if (name == nullptr) {
        name = "";
    }
    strncpy(g_tls_thread_name, name, sizeof(g_tls_thread_name) - 1);
    g_tls_thread_name[sizeof(g_tls_thread_name) - 1] = '\0';
    // 返回值忽略：某些环境下不允许改名（如权限受限），不影响调度。
    pthread_setname_np(pthread_self(), g_tls_thread_name);
}

// static
void PlatformThread::SetThreadPriority(PlatformThreadHandle /*handle*/,
                                       ThreadPriority /*priority*/) {
    // QNX 的线程优先级通过 pthread_setschedparam / SchedSet 设置，
    // 语义与 Linux 的 setpriority(nice) 不同；本期移植不涉及优先级调优，
    // 这里保持空实现（bthread 核心调度不使用该接口）。
}

// 以下三个函数在 Linux 版本里也是空/常量实现，QNX 直接对齐：
//   InitThreading()      —— 进程级一次性初始化（Linux 为空）
//   InitOnThread()       —— 每个新线程的初始化（Linux 为空）
//   GetDefaultThreadStackSize() —— 返回 0 表示用系统默认栈大小
void InitThreading() {}
void InitOnThread() {}
void TerminateOnThread() {}

size_t GetDefaultThreadStackSize(const pthread_attr_t& /*attributes*/) {
    return 0;
}

}  // namespace butil
