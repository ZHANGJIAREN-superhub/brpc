// QNX 移植垫片：butil::FilePath 的最小桩实现
//
// 为什么需要：竞争分析器用 FilePath 求父目录后再 CreateDirectory。
// 真实 butil::FilePath 是 Chromium 风格的路径对象（几十个方法），本期不需要。
#ifndef QNX_BUTIL_FILE_PATH_SHIM_H
#define QNX_BUTIL_FILE_PATH_SHIM_H

#include <string>

namespace butil {

class FilePath {
public:
    FilePath() {}
    explicit FilePath(const std::string& path) : _path(path) {}

    // 只实现 mutex.cpp / logging.cc 用到的方法。
    FilePath DirName() const {
        const std::string::size_type pos = _path.find_last_of("/\\");
        if (pos == std::string::npos) {
            return FilePath();
        }
        return FilePath(_path.substr(0, pos));
    }

    FilePath BaseName() const {
        const std::string::size_type pos = _path.find_last_of("/\\");
        if (pos == std::string::npos) {
            return FilePath(_path);
        }
        return FilePath(_path.substr(pos + 1));
    }

    const std::string& value() const { return _path; }
    const char* c_str() const { return _path.c_str(); }
    bool empty() const { return _path.empty(); }

private:
    std::string _path;
};

}  // namespace butil

#endif  // QNX_BUTIL_FILE_PATH_SHIM_H
