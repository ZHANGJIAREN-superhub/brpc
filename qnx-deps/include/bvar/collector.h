// QNX 移植垫片：bvar::Collector 采样框架的桩实现
//
// 为什么要这个文件：
//   bthread/mutex.cpp 里内嵌了一个「锁竞争采样分析器」（ContentionProfiler），
//   它依赖 bvar::Collector（采样 + 聚合 + 后台 dump）。这套机制与 bthread 的
//   锁语义完全无关，只影响 "能否导出竞争火焰图"，而它会把 bvar 的
//   Reducer/Sampler/Collector 整条依赖链拉进来。
//
// 桩行为（必须在文档中明示）：
//   is_collectable() 永远返回 INVALID_SAMPLING_RANGE → 采样永不开启，
//   ContentionProfilerStart() 之外的所有采样分支都不会进入；
//   Collected::submit() 直接 destroy()，对象回到 ObjectPool。
//
// 因此 bthread_mutex_* / FastPthreadMutex 的行为与上游**完全一致**
// （因为上游在采样关闭时走的就是同一批分支）。
#ifndef QNX_BVAR_COLLECTOR_SHIM_H
#define QNX_BVAR_COLLECTOR_SHIM_H

#include <stddef.h>
#include <stdint.h>

#include "butil/atomicops.h"            // butil::static_atomic
#include "butil/macros.h"               // BUTIL_STATIC_ATOMIC_INIT

namespace bvar {

static const size_t INVALID_SAMPLING_RANGE = 0;
static const size_t COLLECTOR_SAMPLING_BASE = 16384;

inline bool is_sampling_range_valid(size_t sampling_range) {
    return sampling_range > 0;
}

struct CollectorSpeedLimit {
    size_t sampling_range;
    bool ever_grabbed;
    butil::static_atomic<int> count_before_grabbed;
    int64_t first_sample_us;
};

#define BVAR_COLLECTOR_SPEED_LIMIT_INITIALIZER                          \
    { ::bvar::COLLECTOR_SAMPLING_BASE, false, BUTIL_STATIC_ATOMIC_INIT(0), 0 }

class Collected;

// 批处理钩子：桩实现不使用。
class CollectorPreprocessor {
public:
    virtual ~CollectorPreprocessor() = default;
};

// 采样对象基类：只保留 mutex.cpp 实际用到的虚接口。
// 注意：上游 Collected 继承 butil::LinkNode<Collected>（两个指针），
// mutex.cpp 里有 BAIDU_CASSERT(sizeof(SampledContention) == 256)，
// 因此垫片必须保留同样的 16 字节"前驱/后继"布局，否则尺寸断言会失败。
class Collected {
public:
    Collected() : _next(nullptr), _prev(nullptr) {}
    virtual ~Collected() {}

    // 上游实现是把样本挂到 Reducer 上等后台线程消费；桩实现直接回收。
    void submit(int64_t /*cpuwide_us*/) { destroy(); }
    void submit() { submit(0); }

    // 上游是纯虚函数，SampledContention 必须实现。
    virtual void dump_and_destroy(size_t round) = 0;
    virtual void destroy() = 0;
    virtual CollectorSpeedLimit* speed_limit() = 0;

private:
    // 对齐上游 butil::LinkNode<Collected> 的成员布局（仅用于尺寸断言）。
    Collected* _next;
    Collected* _prev;
};

// 采样关闭：直接告诉调用方"本次不采样"。
inline size_t is_collectable(CollectorSpeedLimit* /*speed_limit*/) {
    return INVALID_SAMPLING_RANGE;
}

}  // namespace bvar

#endif  // QNX_BVAR_COLLECTOR_SHIM_H
