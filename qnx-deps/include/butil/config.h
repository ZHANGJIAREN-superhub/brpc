// QNX 移植垫片：butil/config.h
//
// 背景：brpc 的 butil/config.h 由 CMake 从 config.h.in 生成（configure_file），
//       上游源码树里没有这个文件。移植时我们用 q++ 直接编译、不走 CMake，
//       因此需要手工提供一份等价的最小配置头。
//
// 对应 config.h.in 的三个开关：
//   BRPC_WITH_GLOG          —— QNX 上没有 glog，使用 butil 自带 logging
//   BRPC_WITH_FLATBUFFERS   —— 本期不涉及 flatbuffers
//   BUTIL_USE_CPU_FREQUENCY —— 不读取 CPU 频率（QNX 上无对应文件）
#ifndef BUTIL_CONFIG_H
#define BUTIL_CONFIG_H

#define BRPC_WITH_GLOG 0
#define BRPC_WITH_FLATBUFFERS 0
#define BUTIL_USE_CPU_FREQUENCY 0

#endif  // BUTIL_CONFIG_H
