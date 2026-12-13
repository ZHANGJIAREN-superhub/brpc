# bthread 核心调度 → QNX x86_64 移植

把 [Apache brpc](https://github.com/apache/brpc) 的 **bthread**（M:N 协程运行时）核心调度能力移植到 **QNX 8.0 x86_64**，在 **QEMU 模拟硬件** 上完成交叉编译、部署、运行与验证。

> 一句话：不改调度算法，只做平台适配——上游源码仅改动 **11 个文件 / 139 行**，其余全部通过垫片与平台补丁文件隔离。

---

## 1. 成果

| 指标 | 结果 |
|------|------|
| 测试项通过率 | **22 / 22**（QNX 与 Linux 结果完全一致） |
| 上下文切换 | 8 / 8（x86_64 汇编，`bthread_jump_fcontext` / `make_fcontext`） |
| 调度核心 | 6 / 6，实测 4 个 worker 并行，`bthread_start_background` / `join` / `start_urgent` 可用 |
| 同步原语 | 6 / 6，`bthread_mutex_*` / `bthread_cond_*`（含 trylock / timedlock / timedwait） |
| 定时器 | 6 / 6，`bthread_usleep` / `bthread_timer_add` / `bthread_timer_del` |
| 压测 | 10 万次 bthread 创建+join（约 6.7 万 ops/s）、500 定时器风暴零丢失 |
| 上游改动量 | 11 文件 / +139 / -7 行（见 `docs/patches/`） |

| 指标 | QNX 8.0 (QEMU, 2 vCPU) | Linux (WSL2) |
|------|------------------------|--------------|
| 全部检查 | 22/22 | 22/22 |
| create+join 吞吐 | 67,077 ops/s | 19,588 ops/s |
| 混合负载 32×2000 锁操作 | 18 ms | 10 ms |
| `bthread_usleep(20ms)` 实测 | 20 ms | 20 ms |

> QNX 吞吐高于原生 Linux 属反直觉差异，已在实现记录 §8.4 如实记录并给出待查方向，不作为验收依据。

---

## 2. 目录结构

```text
.
├── docs/                              # 全部文档（建议按 01→02→03 顺序阅读）
│   ├── 01-企划书.md                    # 计划：范围界定、阶段划分、验收标准
│   ├── 02-执行资源配置手册.md           # 环境：QNX SDP 安装、QEMU 镜像、部署通道
│   ├── 03-移植实现记录.md               # 实施：每阶段流程 / 改了什么 / 为何改 / 如何验证
│   ├── patches/brpc-src-qnx-port.patch # 上游源码 11 个文件的完整 diff
│   └── reference/bthread是协程吗.docx   # 最初的参考资料
├── brpc-src/                          # brpc 上游源码（master, commit 728fc10, v1.18.0）
├── qnx-deps/                          # 移植专用（不修改上游即可编过）
│   ├── include/                       #   跨平台垫片：gflags / bvar / iobuf / config.h
│   ├── include-qnx/                   #   仅 QNX 生效的垫片：sys/syscall.h
│   └── src/                           #   上游缺失的 QNX 平台实现（4 个 .cpp）
├── tests/                             # 5 个自测程序（不依赖 brpc 其他模块）
├── scripts/                           # 构建 / 部署 / 运行 / 回归脚本
├── cmake/toolchain-qnx-x86_64.cmake   # CMake 工具链文件
├── build-qnx/                         # QNX 产物与运行日志（证据）
└── build-linux/                       # Linux 基线产物与日志（对比用）
```

---

## 3. 快速复现

前置：WSL2 Ubuntu + QNX SDP 8.0（安装到 `~/qnx800`）+ `qemu-system-x86_64` + QNX 8.0 x86_64 QEMU 镜像。
环境搭建完整步骤见 [docs/02-执行资源配置手册.md](docs/02-执行资源配置手册.md)。

```bash
# 1) 一键回归：交叉编译 → 依次在 QEMU/QNX 上运行 4 个测试程序
bash scripts/run_all_qnx.sh

# 2) 单步：只编译 / 只运行
bash scripts/build_bthread_core.sh
python3 scripts/qnx_run.py -b build-qnx/bthread_core_smoke

# 3) Linux 基线（同一批源码，用于对比）
bash scripts/build_linux_baseline.sh
```

`qnx_run.py` 自动完成：生成 FAT 超级软盘 → 启动 QEMU → 登录（root/root）→ 挂载 `/dev/hd1` 部署程序 → 运行并抓取串口输出。

---

## 4. 验证证据

| 程序 | 阶段 | 日志 |
|------|------|------|
| 4 个程序全量回归（22/22） | Phase 5 | `build-qnx/run_all_final.log` |
| `bthread_timer_smoke` | Phase 4 | `build-qnx/run_timer1.log` |
| `bthread_stress` | Phase 5 | `build-qnx/run_stress1.log` |
| Linux 基线（22/22） | Phase 5 | `build-linux/baseline5.log` |

---

## 5. 移植做了什么（摘要）

| 类别 | 内容 |
|------|------|
| **条件编译适配（11 文件）** | 上下文切换汇编 `context.cpp/.h`；futex 模拟 `sys_futex.cpp/.h`；`compat.h` 去掉未知平台 `#error`；`errno` 用 `__get_errno_ptr()`；`strerror_r` 走 XSI 分支；`pthread_numeric_id` 取 tid；`mutex.cpp` 补 `<cmath>`；`lock.h` 的 timedlock 宏；`task_control.cpp` 补 include |
| **垫片头文件（11 个）** | `gflags` / `bvar` / `butil/config.h` / `iobuf` 等桩实现，避免引入整套依赖 |
| **平台补丁源文件（4 个）** | `FastPthreadMutex`、`PlatformThread`、`my_hostname`、`StackTrace`（QNX 无 `execinfo.h`） |
| **构建** | 逐文件 `-c` 再链接（规避 q++ 同名 `errno.o` 覆盖）；`-std=gnu++14`（QNX 声明可见性 + brpc 标准） |

逐条原因、踩坑与修复过程见 [docs/03-移植实现记录.md](docs/03-移植实现记录.md)，附录 A 为可直接回滚的修改总表。

---

## 6. 范围与已知限制

**范围内**：TC/TG/TM 调度、工作窃取、上下文切换、butex/ParkingLot、mutex/cond、定时器、栈管理。

**范围外 / 限制**（详见实现记录 §8.6）：

- 不含 IO 事件循环（`fd.cpp` / `execution_queue.cpp` 未编入），bthread 暂不能做 IO 阻塞唤醒；
- `pthread_mutex_*` 不被 bthread 接管（`NO_PTHREAD_MUTEX_HOOK`）；
- gflags 命令行解析、bvar 指标导出、锁竞争分析、栈回溯符号名为桩实现；
- `rwlock` / `semaphore` 未编入（算法同 mutex/cond，追加源文件即可）。

---

## 7. 上游与许可

- 上游：`https://github.com/apache/brpc.git`，`master`，commit `728fc108ea1f5c07aeae5167546462a05edcf47e`（`BRPC_VERSION 1.18.0`）
- 本仓库对上游的全部修改见 `docs/patches/brpc-src-qnx-port.patch`，可用
  `git apply --ignore-whitespace docs/patches/brpc-src-qnx-port.patch` 复现
- brpc 采用 Apache License 2.0；本项目的补丁与新增文件沿用同一许可
