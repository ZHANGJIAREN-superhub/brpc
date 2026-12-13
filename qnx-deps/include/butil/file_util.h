// QNX 移植垫片：butil/file_util.h 的最小桩实现
//
// 只提供竞争分析器写文件前需要的 CreateDirectoryAndGetError()。
// 桩行为：直接返回 true（认为目录可用），因为采样永不开启，
// 这条路径实际不会执行。详见 bvar/collector.h 的说明。
#ifndef QNX_BUTIL_FILE_UTIL_SHIM_H
#define QNX_BUTIL_FILE_UTIL_SHIM_H

#include "butil/files/file.h"
#include "butil/files/file_path.h"

namespace butil {

inline bool CreateDirectoryAndGetError(const FilePath& /*directory*/,
                                       File::Error* error) {
    if (error != nullptr) {
        *error = File::FILE_ERROR_OK;
    }
    return true;
}

}  // namespace butil

#endif  // QNX_BUTIL_FILE_UTIL_SHIM_H
