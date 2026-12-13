// QNX 移植垫片：gflags/gflags_declare.h
//
// 背景：brpc 依赖 google gflags 提供 DEFINE_xxx / DECLARE_xxx 宏。
//       QNX SDP 8.0 的 target 库里没有 gflags，本期也不需要"运行时解析命令行"，
//       因此提供一个**编译期等价、运行期极简**的替代头：
//         - FLAGS_xxx 就是普通的全局变量，默认值即 DEFINE 的默认值
//         - 不解析 argv，不支持 --flag=value（移植验证不需要）
//         - 校验器只登记、不参与赋值校验
//       这样 bthread/butil 的源码可以一字不改地编过。
//
// 用法与真 gflags 完全一致：DEFINE_xxx 定义、DECLARE_xxx 声明、直接用 FLAGS_xxx。
#ifndef QNX_GFLAGS_DECLARE_SHIM_H
#define QNX_GFLAGS_DECLARE_SHIM_H

#include <stdint.h>
#include <string>

// brpc 的代码里用 GFLAGS_NAMESPACE 引用 gflags 的函数（如 RegisterFlagValidator）。
// 真 gflags 会自己定义这个宏；这里显式定义成 gflags 命名空间。
#ifndef GFLAGS_NAMESPACE
#define GFLAGS_NAMESPACE gflags
#endif

namespace GFLAGS_NAMESPACE {

typedef int32_t int32;
typedef int64_t int64;
typedef uint64_t uint64;

// gflags 内部把不同默认值的变量放在同一个名字空间里，再 using 出来。
// 我们复刻这个结构：DEFINE 与 DECLARE 展开出同一符号名，多个 TU 之间才能链接上。

}  // namespace GFLAGS_NAMESPACE

// DECLARE 宏：只声明，不定义。注意展开后是 `namespace fLL { extern ... } using ...;`
// 这样即使用在自定义命名空间（如 butil::logging）里，符号的限定名也是稳定的。
#define DECLARE_VARIABLE(type, shorttype, name)          \
    namespace fL##shorttype {                            \
        extern type FLAGS_##name;                        \
    }                                                    \
    using fL##shorttype::FLAGS_##name

#define DECLARE_bool(name)   DECLARE_VARIABLE(bool, B, name)
#define DECLARE_int32(name)  DECLARE_VARIABLE(::GFLAGS_NAMESPACE::int32, I, name)
#define DECLARE_uint32(name) DECLARE_VARIABLE(uint32_t, U32, name)
#define DECLARE_int64(name)  DECLARE_VARIABLE(::GFLAGS_NAMESPACE::int64, I64, name)
#define DECLARE_uint64(name) DECLARE_VARIABLE(::GFLAGS_NAMESPACE::uint64, U64, name)
#define DECLARE_double(name) DECLARE_VARIABLE(double, D, name)
#define DECLARE_string(name) DECLARE_VARIABLE(std::string, S, name)

#endif  // QNX_GFLAGS_DECLARE_SHIM_H
