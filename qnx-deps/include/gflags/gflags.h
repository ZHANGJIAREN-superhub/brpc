// QNX 移植垫片：gflags/gflags.h
//
// 与 gflags_declare.h 配套：把 DEFINE_xxx 展开成"普通全局变量 + using 引子"，
// 并给出 RegisterFlagValidator 的空实现（只登记，不做校验）。
//
// 设计约束（照搬真 gflags 的展开结构，保证与 brpc 源码兼容）：
//   1. DEFINE 与 DECLARE 必须展开出**同一个限定名**，否则跨 TU 链接不上；
//   2. FLAGS_xxx 必须是变量本身（不是引用），因为 brpc 的 BUTIL_VALIDATE_GFLAG
//      对 decltype(FLAGS_xxx) 做模板推导；
//   3. 支持在命名空间内使用（brpc 在 namespace bthread / namespace logging 里都定义了 flag）。
#ifndef QNX_GFLAGS_SHIM_H
#define QNX_GFLAGS_SHIM_H

#include <stdint.h>
#include <string>

#include "gflags/gflags_declare.h"

namespace GFLAGS_NAMESPACE {

// 真 gflags 的校验器接口；移植期只保存函数指针，不做实际校验。
// 说明：brpc 的 BUTIL_VALIDATE_GFLAG 用它把 flag 标记为"可动态修改"，
//       我们不需要该能力，因此永远返回 true。
template <typename T>
inline bool RegisterFlagValidator(const T* /*flag*/,
                                  bool (*validate_fn)(const char*, T)) {
    return validate_fn != nullptr;
}

// logging.cc 里直接对 string flag 注册了校验器（形参是 const std::string&），
// 与上面的模板签名不同，需要单独处理。
inline bool RegisterFlagValidator(const std::string* /*flag*/,
                                  bool (*validate_fn)(const char*,
                                                      const std::string&)) {
    return validate_fn != nullptr;
}

// 命令行解析：移植期不支持，保留符号以便上层代码可编过。
inline void ParseCommandLineFlags(int* /*argc*/, char*** /*argv*/,
                                  bool /*remove_flags*/) {}

inline void AllowCommandLineReparsing() {}

}  // namespace GFLAGS_NAMESPACE

// DEFINE 宏：定义 + 导出（展开形式与 gflags_declare.h 的 DECLARE 对齐）
#define DEFINE_VARIABLE(type, shorttype, name, value) \
    namespace fL##shorttype {                         \
        type FLAGS_##name = (value);                  \
    }                                                 \
    using fL##shorttype::FLAGS_##name

#define DEFINE_bool(name, value, help)   DEFINE_VARIABLE(bool, B, name, value)
#define DEFINE_int32(name, value, help)  \
    DEFINE_VARIABLE(::GFLAGS_NAMESPACE::int32, I, name, value)
#define DEFINE_uint32(name, value, help) DEFINE_VARIABLE(uint32_t, U32, name, value)
#define DEFINE_int64(name, value, help)  \
    DEFINE_VARIABLE(::GFLAGS_NAMESPACE::int64, I64, name, value)
#define DEFINE_uint64(name, value, help) \
    DEFINE_VARIABLE(::GFLAGS_NAMESPACE::uint64, U64, name, value)
#define DEFINE_double(name, value, help) DEFINE_VARIABLE(double, D, name, value)
#define DEFINE_string(name, value, help) \
    DEFINE_VARIABLE(std::string, S, name, std::string(value))

#endif  // QNX_GFLAGS_SHIM_H
