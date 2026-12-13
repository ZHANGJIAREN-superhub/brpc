// QNX 移植垫片：bvar/utils/lock_timer.h
//
// 背景：bthread/mutex.h（被 bthread/bthread.h 无条件包含）里 include 了这个头，
//       但它提供的只是"给锁加延迟统计"的包装类（LockTimer / MutexWithLatency 等），
//       依赖 bvar 的 IntRecorder / LatencyRecorder 全套实现。
//
// 处理：本期只移植调度核心，不使用任何带统计的锁包装，因此垫片保持为空。
//       这样就不会把上游真实的 bvar/recorder.h 拉进来（否则会与本目录的
//       bvar/bvar.h 垫片产生 bvar::Variable 重复定义）。
//
// 注意：如果后续代码真的用到 LockTimer，需要在这里补齐实现或改为移植完整 bvar。
#ifndef QNX_BVAR_UTILS_LOCK_TIMER_SHIM_H
#define QNX_BVAR_UTILS_LOCK_TIMER_SHIM_H

#include "bvar/bvar.h"

namespace bvar {

// bthread/mutex.h 在文件末尾对这两个模板做了显式特化：
//   template <> struct MutexConstructor<bthread::Mutex> { ... };
// 因此垫片必须先把**主模板**定义出来，否则会报
// "'MutexConstructor' is not a class template"。
//
// 语义：MutexConstructor/MutexDestructor 负责"非 RAII 锁"的构造/析构，
//       由 LockTimer 之类的外层包装调用。本期不使用包装类，返回 true 即可。
template <typename Mutex>
struct MutexConstructor {
    bool operator()(Mutex*) const { return true; }
};

template <typename Mutex>
struct MutexDestructor {
    bool operator()(Mutex*) const { return true; }
};

}  // namespace bvar

#endif  // QNX_BVAR_UTILS_LOCK_TIMER_SHIM_H
