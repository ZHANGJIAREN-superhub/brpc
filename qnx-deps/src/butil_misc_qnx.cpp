// QNX 移植补丁源文件：butil::my_hostname()
//
// 背景：butil/logging.cc 在拼日志头（L<level> ... host=xxx）时会调用 my_hostname()。
//       上游该函数定义在 butil/endpoint.cpp 里——那是一个网络地址相关的文件，
//       会引入 endpoint 解析、socket 等一大票依赖，明显超出"核心调度"的移植范围。
//
// 处理：这里用 gethostname(2) 给出等价实现（endpoint.cpp 内部也是 gethostname）。
//       返回值是静态缓冲，进程内有效；只在日志格式化时使用。
#include <string.h>
#include <unistd.h>

namespace butil {

const char* my_hostname() {
    static char s_hostname[256] = {0};
    if (s_hostname[0] == '\0') {
        if (gethostname(s_hostname, sizeof(s_hostname)) != 0) {
            strcpy(s_hostname, "unknown");
        }
        s_hostname[sizeof(s_hostname) - 1] = '\0';
    }
    return s_hostname;
}

}  // namespace butil
