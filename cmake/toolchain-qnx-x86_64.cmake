# QNX x86_64 交叉编译工具链文件
# 用途：配合 CMake 交叉编译 bthread 到 QNX。
# 用法：cmake -B build -DCMAKE_TOOLCHAIN_FILE=../cmake/toolchain-qnx-x86_64.cmake
#
# 前置条件：
#   - 已安装 QNX SDP 8.0，并设置 QNX_HOST / QNX_TARGET 环境变量
#   - qcc / QCC 已加入 PATH（QNX_HOST/usr/bin）
#
# 说明：QNX 8.0 的 qcc/QCC 底层为 clang/LLVM（7.x 为 gcc）。CMake 平台模块
#       （CMake 内置对 QNX 的支持）会根据 CMAKE_SYSTEM_NAME=QNX 自动定位
#       qcc/QCC，本文件在此基础上补齐交叉工具与查找路径配置。

set(CMAKE_SYSTEM_NAME QNX)
set(CMAKE_SYSTEM_VERSION 8.0.0)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_CROSSCOMPILING TRUE)

# 编译器前端：QNX 中 qcc 是 C 编译器；C++ 前端在 Windows host 上为 QCC，
# 在 Linux/WSL host 上为 q++。8.0 底层为 clang/LLVM。
# 若不在 PATH 中，可改为绝对路径，例如：
#   set(CMAKE_C_COMPILER   "$ENV{QNX_HOST}/usr/bin/qcc")
find_program(QNX_C_COMPILER   NAMES qcc REQUIRED)
find_program(QNX_CXX_COMPILER NAMES QCC q++ REQUIRED)
set(CMAKE_C_COMPILER   "${QNX_C_COMPILER}")
set(CMAKE_CXX_COMPILER "${QNX_CXX_COMPILER}")
set(CMAKE_ASM_COMPILER "${QNX_C_COMPILER}")

# 交叉工具链（前缀 ntox86_64-）
set(QNX_BIN "$ENV{QNX_HOST}/usr/bin")
set(CMAKE_AR       "${QNX_BIN}/ntox86_64-ar")
set(CMAKE_RANLIB   "${QNX_BIN}/ntox86_64-ranlib")
set(CMAKE_OBJCOPY  "${QNX_BIN}/ntox86_64-objcopy")
set(CMAKE_STRIP    "${QNX_BIN}/ntox86_64-strip")

# 只从 QNX 目标文件系统中查找库/头文件，避免误用宿主机文件
set(CMAKE_FIND_ROOT_PATH "$ENV{QNX_TARGET}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# bthread 核心移植需裁剪的依赖（本工具链文件仅做提示，实际以 CMake 选项控制）
#   - 禁用 tcmalloc / glog（QNX 无，降级为 butil 内置 logging）
#   - 禁用 IO 事件循环相关（epoll / EventDispatcher，本期不涉及）
