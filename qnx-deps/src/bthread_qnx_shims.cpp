// QNX 移植补丁源文件：bthread 侧的两个缺失符号
//
// 1) bthread::FastPthreadMutex::lock/unlock
//    butex.cpp（Phase 2 必须编入，bthread_join 依赖 butex 等待）内部用
//    FastPthreadMutex 保护"等待者队列"。它的 lock/unlock 定义在上游
//    bthread/mutex.cpp 里，而 mutex.cpp 还包含整套 bthread_mutex/bthread_cond，
//    依赖 butil/iobuf、symbolize、bvar::Collector 等一大票组件——属于 Phase 3。
//    QNX 上未定义 BTHREAD_USE_FAST_PTHREAD_MUTEX，因此 mutex.h 里
//    internal::FastPthreadMutex 就是 butil::Mutex 的别名（普通 pthread mutex），
//    这里直接转发即可。
//
// 2) bthread::CheckBthreadScheSafety()
//    task_group.cpp 只是 `extern` 声明后调用（用于 BRPC_DEBUG_LOCK 时的
//    "持有 bthread_mutex 时不要做调度"检查），真正定义同样在 mutex.cpp 里。
//    Phase 2 不需要该检查，给一个空实现。
//
// TODO(Phase 3)：编入真正的 bthread/mutex.cpp 后，删除本文件中重复的符号实现。
//
// Phase 3 已编入 mutex.cpp（竞争分析器用垫片桩掉，见 qnx-deps/include/bvar/collector.h），
// 因此 FastPthreadMutex::lock/unlock 与 CheckBthreadScheSafety 由 mutex.cpp 提供。
// 构建脚本在编译 mutex.cpp 时会定义 QNX_HAVE_BTHREAD_MUTEX，二者不会重复定义。
#include "bthread/mutex.h"

namespace bthread {

#ifndef QNX_HAVE_BTHREAD_MUTEX
void FastPthreadMutex::lock() {
    _mutex.lock();
}

void FastPthreadMutex::unlock() {
    _mutex.unlock();
}

void CheckBthreadScheSafety() {}
#endif  // QNX_HAVE_BTHREAD_MUTEX

// TaskControl::stop_and_join() 会先停掉 epoll 事件循环线程。
// 本期移植不含 IO 事件循环（bthread/epoll.cpp 未编入），因此没有线程可停，
// 返回 0 即表示"成功"。注意它声明在 namespace bthread 内，必须定义在同一命名空间。
int stop_and_join_epoll_threads() {
    return 0;
}

}  // namespace bthread
