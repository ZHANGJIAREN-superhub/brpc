// QNX 移植垫片：butil::File 的最小桩实现
//
// 为什么需要：bthread/mutex.cpp 的竞争分析器写文件时用到 butil::File::Error
// 与 butil::CreateDirectoryAndGetError()（见 file_util.h 垫片）。
// 真实 butil::File 是一套跨平台文件句柄封装，本期不需要。
#ifndef QNX_BUTIL_FILE_SHIM_H
#define QNX_BUTIL_FILE_SHIM_H

#include <ostream>

namespace butil {

class File {
public:
    // 与上游同名同序号的错误码（桩实现只用到 FILE_ERROR_OK）。
    enum Error {
        FILE_ERROR_OK = 0,
        FILE_ERROR_FAILED = -1,
        FILE_ERROR_IN_USE = -2,
        FILE_ERROR_EXISTS = -3,
        FILE_ERROR_NOT_FOUND = -4,
        FILE_ERROR_ACCESS_DENIED = -5,
        FILE_ERROR_TOO_MANY_OPENED = -6,
        FILE_ERROR_NO_MEMORY = -7,
        FILE_ERROR_NO_SPACE = -8,
        FILE_ERROR_NOT_A_DIRECTORY = -9,
        FILE_ERROR_INVALID_OPERATION = -10,
        FILE_ERROR_SECURITY = -11,
        FILE_ERROR_ABORT = -12,
        FILE_ERROR_NOT_A_FILE = -13,
        FILE_ERROR_NOT_EMPTY = -14,
        FILE_ERROR_INVALID_URL = -15,
        FILE_ERROR_IO = -16,
        FILE_ERROR_MAX = -17
    };
};

inline std::ostream& operator<<(std::ostream& os, File::Error error) {
    static const char* kNames[] = {
        "FILE_ERROR_OK", "FILE_ERROR_FAILED", "FILE_ERROR_IN_USE",
        "FILE_ERROR_EXISTS", "FILE_ERROR_NOT_FOUND", "FILE_ERROR_ACCESS_DENIED",
        "FILE_ERROR_TOO_MANY_OPENED", "FILE_ERROR_NO_MEMORY",
        "FILE_ERROR_NO_SPACE", "FILE_ERROR_NOT_A_DIRECTORY",
        "FILE_ERROR_INVALID_OPERATION", "FILE_ERROR_SECURITY",
        "FILE_ERROR_ABORT", "FILE_ERROR_NOT_A_FILE", "FILE_ERROR_NOT_EMPTY",
        "FILE_ERROR_INVALID_URL", "FILE_ERROR_IO"
    };
    const int idx = -static_cast<int>(error);
    if (idx >= 0 && idx < static_cast<int>(sizeof(kNames) / sizeof(kNames[0]))) {
        return os << kNames[idx];
    }
    return os << "FILE_ERROR_UNKNOWN(" << static_cast<int>(error) << ')';
}

}  // namespace butil

#endif  // QNX_BUTIL_FILE_SHIM_H
