# QNX bthread core-scheduler porting log (English summary)

> English summary of the implementation log. The full Chinese original
> (per-phase five-part records: goal / process / change list / verification /
> pitfalls, 772 lines) is [`03-移植实现记录.md`](03-移植实现记录.md).
> Appendix A of the original is a complete change table for review and
> rollback; the authoritative artifact for upstream changes is
> [`patches/brpc-src-qnx-port.patch`](patches/brpc-src-qnx-port.patch).

## 1. Porting strategy

Only the **core scheduling** slice was ported — no IO event loop:

```
bthread scheduling core   start_background / start_urgent / join
                          TaskControl(TC) / TaskGroup(TG) / TaskMeta(TM)
                          wait_task work stealing / sched_to stack switch
                          butex / ParkingLot / mutex / cond / timer
────────────────────────────────────────────────────────────────
butil platform layer      atomic / logging / thread_local / time /
                          resource_pool / thread / errno / string / hash ...
────────────────────────────────────────────────────────────────
QNX 8.0 x86_64            System V AMD64 ABI + POSIX (pthread/mmap/sem)
```

**Not ported**: `EventDispatcher` (epoll), `bthread/fd.cpp`,
`execution_queue`, `task_tracer`, `id.cpp`, and all of brpc's RPC layer.

Two principles guided every change:

1. **Where upstream already had a branch (macOS), reuse it** — many platform
   differences were already abstracted behind `OS_QNX` / `__QNXNTO__`
   conditions; those files needed zero changes.
2. **Where upstream had nothing, add the minimal platform branch** — e.g. the
   QNX assembly block in `context.cpp` is a copy of the `linux_x86_64` block
   with a changed macro condition, not a redesign.

Because QNX x86_64 shares the SysV AMD64 ABI, pthreads, and mmap with Linux,
the only genuinely new *design* is the futex emulation; everything else is
compile-level adaptation.

## 2. Layout conventions

| Path | Purpose |
|------|---------|
| `brpc-src/` | upstream brpc sources (minimally modified; every change tracked) |
| `qnx-deps/include/` | cross-platform shim headers (gflags / bvar / iobuf / config.h …), shadowing upstream headers via `-I` order |
| `qnx-deps/include-qnx/` | QNX-**only** shims (e.g. `sys/syscall.h`) — the Linux baseline must not pick these up |
| `qnx-deps/src/` | port source files (QNX platform implementations upstream lacks) |
| `tests/` | self-contained test programs |
| `scripts/` | build / deploy / run / regression scripts |
| `build-qnx/`, `build-linux/` | build artifacts and run logs (not committed) |

Build host: WSL2 Ubuntu + `~/qnx800` (QNX SDP 8.0) + `q++`.
Run environment: QEMU + the QNX 8.0 quickstart image.

## 3. Per-phase results

| Phase | Content | Result |
|-------|---------|--------|
| 0 | Environment & toolchain | minimal program runs on QNX under QEMU; deploy channel (FAT super-floppy) and gdb remote debug working |
| 1 | Context switching | `context_smoke` **8/8 ALL_PASS** — register/FPU/stack preservation, 200k round-trips, 8-context round-robin |
| 2 | Scheduler core | `bthread_core_smoke` **6/6** — 4 workers observed in parallel; create/join/urgent/nested/bulk |
| 3 | Synchronization | `bthread_mutex_cond_smoke` **6/6** — trylock/timedlock/timedwait/broadcast |
| 4 | Timers | `bthread_timer_smoke` **6/6** — usleep precision, timer add/del/order/parallel |
| 5 | Stress & acceptance | `bthread_stress` **4/4**; full regression **22/22 on both QNX and Linux** |

## 4. What was changed (summary of Appendix A)

Upstream changes: **11 files, +139/−7 lines** (Phase 1: 4, Phase 2: 5,
Phase 3: 1, Phase 5: 1) — all in `docs/patches/brpc-src-qnx-port.patch`:

| Change | Why |
|--------|-----|
| `context.h/.cpp`: `__QNXNTO__` branch + two QNX x86_64 assembly blocks | the context-switch body |
| `sys_futex.h/.cpp`: `OS_MACOSX \|\| OS_QNX` | reuse the proven pthread-based futex emulation |
| `compat.h`: `OS_QNX` branch (removes `#error`) | compiles without epoll |
| `bthread/errno.cpp`: `__get_errno_ptr()` | QNX has no `__errno_location()` |
| `butil/errno.cpp`: XSI `strerror_r` branch | QNX's returns `int` |
| `task_group.cpp`: `pthread_numeric_id()` | QNX has no `SYS_gettid` |
| `task_control.cpp`: missing include | symbol undeclared when compiled standalone |
| `mutex.cpp`: `#include <cmath>` | `ceil` not transitively included on QNX |
| `lock.h`: `HAS_PTHREAD_MUTEX_TIMEDLOCK` + `OS_QNX` | QNX natively has `pthread_mutex_timedlock` |

New files in this repository (upstream unaffected): 11 shim headers under
`qnx-deps/include{,-qnx}/`, 4 port sources under `qnx-deps/src/`
(`bthread_qnx_shims.cpp`, `butil_platform_thread_qnx.cpp`,
`butil_misc_qnx.cpp`, `butil_stack_trace_qnx.cpp` — QNX has no
`execinfo.h`), 5 test programs, the build/deploy/regression scripts, and the
CMake toolchain file.

Notable "unchanged" facts: upstream `butil/build_config.h` already maps
`__QNXNTO__` to `OS_QNX`; `platform_thread_posix.cc`, `stack.cpp`'s
`MAP_ANONYMOUS` handling, and `compat.h`'s `pthread_numeric_id()` already
support QNX — zero changes needed there.

## 5. Verification & acceptance

One-shot regression `scripts/run_all_qnx.sh`: 4 programs / 22 checks,
**ALL_PASS on QNX 8.0 (QEMU, 2 vCPU, 8 bthread workers)**. The same sources
built natively and run on Linux (WSL2) via
`scripts/build_linux_baseline.sh`: **22/22 ALL_PASS as well**.

| Metric | QNX (QEMU, 2 vCPU) | Linux (WSL2) | Conclusion |
|--------|--------------------|--------------|------------|
| Correctness (scheduler/sync/timer) | 22/22 | 22/22 | **identical** |
| create+join throughput (100k) | 67,077 ops/s | 19,588 ops/s | 3.4× — counter-intuitive, see below |
| Mixed workload 32×2000 lock ops | 18 ms | 10 ms | same order |
| `bthread_usleep(20ms)` measured | 20 ms | 20 ms | identical |
| 4 parallel `usleep(20ms)` wall time | 22 ms | 20 ms | both ≪ serial 80 ms |
| Timer ordering / uniqueness | correct | correct | identical |

Stress details (QNX): 100k create+join; mixed 32×2000 with counter exactly
64000/64000; fan-out 100 parents × 4 children; 500-timer storm, 500 fired /
0 duplicates / 0 lost.

**The throughput anomaly is recorded honestly**: QEMU-QNX being 3.4× faster
than native Linux is counter-intuitive. Same compiler flags, same worker
count, same test code. Suspected causes (unverified, not used as an
acceptance criterion): on QNX, `bthread_join` waits via the userspace
SimuFutex (pthread mutex+cond, wakeup in userspace), while Linux takes real
`FUTEX_WAIT/WAKE` syscalls that carry virtualization overhead on WSL2.
Follow-up method noted in the Chinese original (§8.4): `perf record -g` on
the Linux side, `tracelogger` on the QNX side.

**bthread vs native pthread — same-host comparison** (`tests/bthread_vs_pthread.cpp`,
run inside one QNX process, QEMU 2 vCPU):

| Metric | bthread | pthread | Conclusion |
|--------|---------|---------|------------|
| create+join throughput (10,000 ops) | 67,097 ops/s | 12,315 ops/s | **5.4× faster** |
| raw user-space switch (`fcontext` asm) | **7 ns** | n/a (pthread always traps to kernel) | architectural win |
| full yield / condvar sync | 13,767 ns | 2,672 ns | pthread faster — futex-emulation cost |
| 10,000 concurrent creation (32 KB vs 64 KB stack) | 106 ms | 899 ms | **8.5× faster** |
| thread stack reservation (`pidin mem` stack) | 1.75 M | **626 M** | M:N vs 1:1 |

The **7 ns raw switch** is the architectural headline: a user-space stack swap
needs no kernel trap, whereas every pthread context switch crosses into the
kernel (the 2,672 ns condvar round-trip above is still ~380× slower than 7 ns).
The full `bthread_yield` (13.8 µs) being slower than pthread condvar is the
known cost of emulating `SYS_futex` with pthread condition variables — QNX has
no native futex — not a scheduler-algorithm regression.

Acceptance verdict: **core scheduling successfully ported to QNX x86_64;
22 checks identical across platforms; milestone goal met.**

## 6. Known limitations (delivered with the port)

| Limitation | Reason | Impact / follow-up |
|------------|--------|--------------------|
| No IO event loop (`fd.cpp`, `execution_queue.cpp` not built) | scope | bthread cannot do IO-blocking wakeup yet; port epoll→QNX later |
| `pthread_mutex_*` not hooked (`NO_PTHREAD_MUTEX_HOOK`) | upstream hook code only recognizes Linux/macOS; hooking it wrongly causes infinite recursion | blocking pthread mutexes inside bthread occupy a worker |
| Lock-contention profiler unavailable | stubbed via shims (never activates) | only affects flame-graph export, not lock correctness |
| Stack traces without symbol names | QNX has no `execinfo.h` | raw addresses in logs; libbacktrace is an option |
| `rwlock` / semaphore not built | scope | add `rwlock.cpp` / `semaphore.cpp` (same butex-based algorithms) |
| gflags / bvar are stubs | dependency containment | no command-line flags / metric export |

## 7. Reading guide for the full Chinese log

The original records each phase in five parts (goal → process → change list
→ verification → pitfalls). The most reviewer-valuable sections:

- §5.5 — Phase 2 pitfalls, classified by compile-time / link-time / semantic
- §6.5 — Phase 3's four pitfalls, all in places that "look like they should
  compile" (including the self-recursive `pthread_mutex_lock` hook that
  segfaults at startup)
- §8.4 — the throughput anomaly, recorded as-is with follow-up directions
- Appendix A — the complete change table, designed for review and one-command
  rollback (`git checkout -- src/bthread src/butil`)
