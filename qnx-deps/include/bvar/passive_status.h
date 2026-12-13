// QNX 移植垫片：bvar/passive_status.h
// 上游把它做成独立头文件；垫片里实现集中在 bvar/bvar.h，这里只做转发，
// 以便 bthread 源码中的 #include "bvar/passive_status.h" 不用改。
#ifndef QNX_BVAR_PASSIVE_STATUS_SHIM_H
#define QNX_BVAR_PASSIVE_STATUS_SHIM_H
#include "bvar/bvar.h"
#endif  // QNX_BVAR_PASSIVE_STATUS_SHIM_H
