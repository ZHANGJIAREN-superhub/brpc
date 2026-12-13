// QNX 移植垫片：butil/third_party/symbolize/symbolize.h 的空桩
//
// 上游该头文件会 include 同目录的 utilities.h / config.h 与 glog，
// 并依赖 __ELF__ + <elf.h> + <link.h>；QNX 上这条路径既编不过也用不上
// （符号化由 qnx-deps/src/butil_stack_trace_qnx.cpp 自己兜底）。
//
// mutex.cpp 只是 include 它，并没有调用任何 Symbolize*，所以空桩足够。
#ifndef QNX_BUTIL_SYMBOLIZE_SHIM_H
#define QNX_BUTIL_SYMBOLIZE_SHIM_H

#include <stdint.h>

namespace google {

inline bool Symbolize(void* /*pc*/, char* /*out*/, int /*out_size*/) {
    return false;
}

inline bool SymbolizeAddress(void* /*pc*/, uint64_t* /*out*/) {
    return false;
}

}  // namespace google

#endif  // QNX_BUTIL_SYMBOLIZE_SHIM_H
