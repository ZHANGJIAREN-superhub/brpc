// QNX 移植垫片：IOBuf / IOBufBuilder / IOPortal 的桩实现
//
// 为什么要这个文件：
//   bthread/mutex.cpp 只在「锁竞争分析器把结果写文件」这段代码里用到 IOBuf。
//   真正的 butil/iobuf 是一个高性能零拷贝缓冲（Block、BlockRef、IOBufBuilder、
//   IOPortal……），移植它等于把 butil 的 IO 层整体搬过来，远超本期范围。
//
// 桩行为（必须在文档中明示）：
//   只做"能编译 + 不崩溃"。append/operator<< 丢弃数据，cut_into_file_descriptor
//   返回 0（表示写完），empty() 恒为 true，append_from_file_descriptor 返回 0。
//   由于采样永不开启（见 bvar/collector.h），这些函数实际不会被执行。
#ifndef QNX_BUTIL_IOBUF_SHIM_H
#define QNX_BUTIL_IOBUF_SHIM_H

#include <stddef.h>
#include <sys/types.h>

#include <ostream>
#include <sstream>
#include <string>

namespace butil {

class IOBuf {
public:
    IOBuf() {}
    void append(const char* /*data*/) {}
    void append(const std::string& /*data*/) {}
    void append(const IOBuf& /*buf*/) {}
    bool empty() const { return true; }
    size_t size() const { return 0; }
    void clear() {}
    ssize_t cut_into_file_descriptor(int /*fd*/, size_t /*size*/ = 0) { return 0; }
};

// 逐块读取 fd 的缓冲：桩实现直接报告 EOF。
class IOPortal : public IOBuf {
public:
    ssize_t append_from_file_descriptor(int /*fd*/, size_t /*size*/ = 0) {
        return 0;
    }
};

class IOBufBuilder {
public:
    IOBufBuilder() : _buf(new IOBuf) {}
    ~IOBufBuilder() { delete _buf; }

    template <typename T>
    IOBufBuilder& operator<<(const T& v) {
        _os << v;
        return *this;
    }

    std::string data() const { return _os.str(); }
    // 上游返回引用（IOBuf&），mutex.cpp 里写作 _disk_buf.append(os.buf())。
    IOBuf& buf() { return *_buf; }

private:
    std::ostringstream _os;
    IOBuf* _buf;
};

}  // namespace butil

#endif  // QNX_BUTIL_IOBUF_SHIM_H
