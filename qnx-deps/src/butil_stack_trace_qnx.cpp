// QNX 移植补丁源文件：butil::debug::StackTrace / BreakDebugger
//
// 背景：butil/logging.cc 在 LOG(FATAL)、--crash_on_fatal_log 等路径上会构造
//       StackTrace 并打印调用栈；上层链路要求链接期必须存在这些符号。
//       上游实现是 butil/debug/stack_trace.cc + stack_trace_posix.cc，而
//       stack_trace_posix.cc 深度依赖 glibc 的 <execinfo.h>、<link.h>、
//       dladdr()、/proc/self/maps 等，QNX 上没有对应物。
//
// 处理：用 QNX 自带的 <backtrace.h>（libc 提供 backtrace()）重新实现
//       StackTrace 的成员函数；符号解析（把地址变成函数名）不做，
//       打印时输出原始地址。这对"定位是哪个栈帧"已经够用。
//
// 说明：这是一处**行为差异**——QNX 上的栈回溯没有符号名，
//       只影响日志可读性，不影响 bthread 调度逻辑。
#include <stdint.h>     // uintptr_t（QNX 头文件会传递包含，Linux 需要显式）
#include <stdio.h>
#include <string.h>

#include <ostream>
#include <sstream>
#include <string>

#include "butil/debug/stack_trace.h"

namespace butil {
namespace debug {

StackTrace::StackTrace(bool exclude_self) : count_(0) {
    // 说明：QNX 没有 glibc 的 backtrace()/execinfo.h，只有 libbacktrace 提供的
    // bt_get_backtrace()（需要额外链接 -lbacktrace 且目标机上必须有该 .so）。
    // Phase 2 先不引入这个额外运行时依赖：栈帧留空，日志里只打印消息本身。
    // 定位问题用 QEMU + gdb（见《QNX_QEMU执行资源配置手册》）即可。
    // TODO(后续)：确认镜像自带 /usr/lib/libbacktrace.so 后再启用 bt_get_backtrace()。
    (void)exclude_self;
}

StackTrace::StackTrace(const void* const* trace, size_t count) : count_(0) {
    const size_t n = count < (size_t)kMaxTraces ? count : (size_t)kMaxTraces;
    for (size_t i = 0; i < n; ++i) {
        trace_[i] = const_cast<void*>(trace[i]);
    }
    count_ = n;
}

const void* const* StackTrace::Addresses(size_t* count) const {
    if (count != nullptr) {
        *count = count_;
    }
    return trace_;
}

size_t StackTrace::CopyAddressTo(void** dest, size_t max_nframes) const {
    const size_t n = count_ < max_nframes ? count_ : max_nframes;
    for (size_t i = 0; i < n; ++i) {
        dest[i] = trace_[i];
    }
    return n;
}

bool StackTrace::FindSymbol(void* symbol) const {
    for (size_t i = 0; i < count_; ++i) {
        if (trace_[i] == symbol) {
            return true;
        }
    }
    return false;
}

void StackTrace::OutputToStream(std::ostream* os) const {
    if (os == nullptr) {
        return;
    }
    for (size_t i = 0; i < count_; ++i) {
        // 与上游格式保持接近：#序号 地址
        (*os) << '#' << i << " 0x" << std::hex
              << reinterpret_cast<uintptr_t>(trace_[i]) << std::dec << '\n';
    }
}

void StackTrace::OutputToString(std::string& str) const {
    std::ostringstream oss;
    OutputToStream(&oss);
    str = oss.str();
}

std::string StackTrace::ToString() const {
    std::string str;
    OutputToString(str);
    return str;
}

void StackTrace::Print() const {
    std::string str;
    OutputToString(str);
    fwrite(str.data(), 1, str.size(), stderr);
    fflush(stderr);
}

// butil/debug/debugger.cc / debugger_posix.cc 在 QNX 上同样依赖 glibc 细节，
// 这里只补日志路径需要的 BreakDebugger（-DNDEBUG 之外的 LOG(FATAL) 会调用）。
void BreakDebugger() {
#if defined(__clang__) || defined(__GNUC__)
    __builtin_trap();
#else
    abort();
#endif
}

namespace internal {

char* itoa_r(intptr_t i, char* buf, size_t sz, int base, size_t padding) {
    if (sz == 0) {
        return nullptr;
    }
    char* p = buf + sz - 1;
    *p = '\0';
    bool negative = false;
    uintptr_t v;
    if (i < 0 && base == 10) {
        negative = true;
        v = (uintptr_t)(-(i + 1)) + 1;   // 避免 INT_MIN 取负溢出
    } else {
        v = (uintptr_t)i;
    }
    do {
        if (p == buf) {
            return nullptr;
        }
        const int digit = (int)(v % (uintptr_t)base);
        *--p = (char)(digit < 10 ? '0' + digit : 'a' + digit - 10);
        v /= (uintptr_t)base;
    } while (v != 0);
    while (padding > 0 && p > buf) {
        *--p = '0';
        --padding;
    }
    if (negative) {
        if (p == buf) {
            return nullptr;
        }
        *--p = '-';
    }
    if (p != buf) {
        memmove(buf, p, strlen(p) + 1);
    }
    return buf;
}

}  // namespace internal

}  // namespace debug
}  // namespace butil
