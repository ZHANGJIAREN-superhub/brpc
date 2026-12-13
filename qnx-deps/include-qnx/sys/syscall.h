// QNX 移植垫片：sys/syscall.h
//
// 背景：QNX 没有提供 Linux 那套 <sys/syscall.h>（也不鼓励用户态直接发系统调用）。
//       brpc 里用到它的地方只有一种用途：`syscall(SYS_gettid)` 取"数值型线程 ID"，
//       用于日志里的 tid、bvar 变量名后缀等，与调度逻辑无关。
//
// 处理：把 SYS_gettid 映射到 QNX 的 pthread_self()。
//       QNX 的 pthread_t 本身就是线程标识（数值语义），等价于 Linux 的 tid。
//
// 兼容范围：只覆盖 "syscall(SYS_gettid)" 这一种调用。
//           futex 的系统调用在 bthread/sys_futex.h 里已被 OS_LINUX 分支隔离，
//           走不到这里。
#ifndef QNX_SYS_SYSCALL_SHIM_H
#define QNX_SYS_SYSCALL_SHIM_H

#include <pthread.h>
#include <stdint.h>

// 仅作为 syscall() 的"编号"占位，没有真实含义。
#define SYS_gettid 0

// 形参与 glibc 的 syscall(2) 对齐（long syscall(long number, ...)），
// 这样 brpc 源码里的调用点无需改动。
static inline long syscall(long /*number*/, ...) {
    return (long)(intptr_t)pthread_self();
}

#endif  // QNX_SYS_SYSCALL_SHIM_H
