# Porting the bthread core scheduler to QNX x86_64

This project ports the **bthread** M:N coroutine runtime (the core scheduling
capability of [Apache brpc](https://github.com/apache/brpc)) to **QNX 8.0
x86_64**, completing cross-compilation, deployment, execution, and
verification on **QEMU-emulated hardware**.

> In one sentence: the scheduling algorithm is untouched — this is a platform
> adaptation only. Upstream sources are modified in **11 files / 139 lines**;
> everything else is isolated behind shim headers and port source files.

---

## 1. Results

| Metric | Result |
|--------|--------|
| Regression checks passing | **22 / 22** (QNX and Linux results identical) |
| Scheduler core | 6 / 6 — 4 workers observed running in parallel; `bthread_start_background` / `join` / `start_urgent` working |
| Synchronization primitives | 6 / 6 — `bthread_mutex_*` / `bthread_cond_*` (incl. trylock / timedlock / timedwait) |
| Timers | 6 / 6 — `bthread_usleep` / `bthread_timer_add` / `bthread_timer_del` |
| Stress | 4 / 4 — 100k bthread create+join (~67k ops/s), 500-timer storm with zero losses |
| Context switching | 8 / 8 (validated separately by `context_smoke`: x86_64 assembly `bthread_jump_fcontext` / `make_fcontext`, register and FPU state preservation) |
| Upstream changes | 11 files / +139 / −7 lines (see `docs/patches/`) |

The regression suite above (22 checks) is the four programs run by
`scripts/run_all_qnx.sh`; `context_smoke` is an additional standalone
program (see Quick reproduction).

| Metric | QNX 8.0 (QEMU, 2 vCPU) | Linux (WSL2) |
|--------|------------------------|--------------|
| All checks | 22/22 | 22/22 |
| create+join throughput | 67,077 ops/s | 19,588 ops/s |
| Mixed workload, 32×2000 lock ops | 18 ms | 10 ms |
| `bthread_usleep(20ms)` measured | 20 ms | 20 ms |

> The QNX throughput being higher than native Linux is a counter-intuitive
> result; it is recorded as-is in the implementation log (§8.4) with follow-up
> directions, and is **not** used as an acceptance criterion.

## 2. Repository layout

```text
.
├── docs/                              # All documentation (read in 01→02→03 order)
│   ├── 01-plan.md                     # Plan: scope, phases, acceptance criteria
│   ├── 02-environment-and-setup.md    # Environment: QNX SDP install, QEMU image, deploy channel
│   ├── 03-porting-log.md              # Implementation: per-phase what/how/why + verification
│   ├── 01-企划书.md / 02-执行资源配置手册.md / 03-移植实现记录.md
│   │                                  #   Chinese originals (03 is the full detailed log)
│   ├── patches/brpc-src-qnx-port.patch# Complete diff of the 11 upstream files
│   └── reference/                     # Background reference material
├── brpc-src/                          # NOT COMMITED — cloned locally by scripts/prepare_upstream.sh
├── qnx-deps/                          # Port-specific code (upstream stays untouched where possible)
│   ├── include/                       #   Cross-platform shims: gflags / bvar / iobuf / config.h
│   ├── include-qnx/                   #   QNX-only shims: sys/syscall.h
│   └── src/                           #   QNX platform implementations missing upstream (4 .cpp)
├── tests/                             # 5 self-contained test programs (no other brpc modules needed)
├── scripts/                           # Build / deploy / run / regression scripts
├── cmake/toolchain-qnx-x86_64.cmake   # CMake toolchain file for the QNX cross toolchain
├── build-qnx/                         # NOT COMMITTED — QNX build artifacts and run logs (generated)
└── build-linux/                       # NOT COMMITTED — Linux baseline artifacts (generated)
```

## 3. Quick reproduction

Prerequisites: WSL2 Ubuntu + QNX SDP 8.0 (installed at `~/qnx800`) +
`qemu-system-x86_64` + the QNX 8.0 x86_64 QEMU quickstart image.
Full environment setup is covered in
[docs/02-environment-and-setup.md](docs/02-environment-and-setup.md).

```bash
# 0) One-time: fetch upstream brpc at the pinned commit and apply the port patch
#    (clones apache/brpc into brpc-src/ — gitignored; safe to re-run)
bash scripts/prepare_upstream.sh

# 1) One-shot regression: cross-compile, then run all 4 test programs on QEMU/QNX
bash scripts/run_all_qnx.sh        # also invokes step 0 automatically if needed

# 2) Individual steps: build only / run only
bash scripts/build_bthread_core.sh
python3 scripts/qnx_run.py -b build-qnx/bthread_core_smoke

# 3) Context-switching validation (the separate 8/8 program)
bash scripts/build_context_test.sh
python3 scripts/qnx_run.py -b build-qnx/context_smoke

# 4) Linux baseline (same sources, for comparison)
bash scripts/build_linux_baseline.sh
```

`qnx_run.py` automates deployment and execution: it builds a FAT super-floppy
image, boots QEMU, logs into the auto-login root shell, mounts `/dev/hd1`,
deploys the binary, runs it, and captures the serial-console output.

## 4. Verification

The full suite passes **22/22 on QNX 8.0 (QEMU)** and **22/22 on Linux**,
with identical results on both platforms. A demonstration video showing the
regression running on QNX 8.0 under QEMU is part of the hackathon submission.
The checks per program:

- `bthread_core_smoke` (6): create/join, N-thread concurrent accumulation,
  `start_urgent` priority, multi-worker distribution, nested creation,
  bulk create/destroy
- `bthread_mutex_cond_smoke` (6): basic mutex, mutual exclusion (8 bthreads ×
  5000 non-atomic increments), trylock/EBUSY, timedlock/ETIMEDOUT,
  cond broadcast wakeup, cond timedwait timeout
- `bthread_timer_smoke` (6): `usleep` precision, `timer_add` callback,
  `timer_del` cancellation, 10/20/30ms ordering, parallel `usleep`, `usleep(0)`
- `bthread_stress` (4): create+join throughput, mixed lock workload,
  fan-out, 500-timer storm
- `context_smoke` (8, standalone): data passing via `make/jump`, 200k
  round-trips, stack bounds and 16-byte alignment, rbx/rbp/r12–r15
  preservation, xmm6–xmm15 preservation, MXCSR/x87 control word with
  `preserve_fpu` on and off, multi-context round-robin

## 5. QNX evidence (for reviewers)

Where the port touches QNX specifically:

| Area | Files |
|------|-------|
| QNX platform implementations | `qnx-deps/src/bthread_qnx_shims.cpp`, `butil_platform_thread_qnx.cpp` (uses `pthread_setname_np`), `butil_misc_qnx.cpp`, `butil_stack_trace_qnx.cpp` (QNX libc `backtrace()` — QNX has no `execinfo.h`) |
| QNX-only shim headers | `qnx-deps/include-qnx/sys/syscall.h` (QNX lacks this header) |
| Upstream modifications | `docs/patches/brpc-src-qnx-port.patch` — 11 files, `__QNXNTO__` / `OS_QNX` branches, `__get_errno_ptr()` for errno, XSI `strerror_r`, tid via `pthread_numeric_id` |
| Cross toolchain | `cmake/toolchain-qnx-x86_64.cmake`; build scripts compile per-file with `q++`/`qcc` and inspect with `ntox86_64-readelf` |
| QNX deployment & run | `scripts/qnx_run.py` (QEMU boot, serial console, FAT16 super-floppy, `/dev/hd1` mount on QNX), `scripts/run_qemu.sh` |
| Verification on QNX 8.0 | `scripts/run_all_qnx.sh` drives the 22-check regression on QNX 8.0 x86_64 under QEMU; see also the demo video |

## 6. What the port does (summary)

| Category | Content |
|----------|---------|
| **Conditional-compilation adaptation (11 files)** | context-switch assembly `context.cpp/.h`; futex emulation `sys_futex.cpp/.h`; `compat.h` unknown-platform `#error` removed; errno via `__get_errno_ptr()`; `strerror_r` XSI branch; `pthread_numeric_id` uses tid; `mutex.cpp` adds `<cmath>`; `lock.h` timedlock macro; `task_control.cpp` include fix |
| **Shim headers (11)** | stub implementations for `gflags` / `bvar` / `butil/config.h` / `iobuf` and friends, avoiding a full dependency pull-in |
| **QNX platform sources (4)** | `FastPthreadMutex`, `PlatformThread`, `my_hostname`, `StackTrace` (QNX lacks `execinfo.h`) |
| **Build** | per-file `-c` then link (avoids q++ same-name `errno.o` overwrite); `-std=gnu++14` (QNX declaration visibility + brpc standard) |

Per-item rationale, pitfalls, and fixes are in
[docs/03-porting-log.md](docs/03-porting-log.md) (Appendix A is a
rollable-back change table).

## 7. Scope and known limitations

**In scope**: TC/TG/TM scheduling, work stealing, context switching,
butex/ParkingLot, mutex/cond, timers, stack management.

**Out of scope / limitations** (implementation log §8.6):

- No IO event loop (`fd.cpp` / `execution_queue.cpp` not compiled in);
  bthread cannot yet do IO-blocking wakeup;
- `pthread_mutex_*` is not hooked by bthread (`NO_PTHREAD_MUTEX_HOOK`);
- gflags command-line parsing, bvar metric export, lock-contention analysis,
  and stack-trace symbol names are stubs;
- `rwlock` / semaphore not compiled in (same algorithm as mutex/cond;
  adding the source files is sufficient).

## 8. Upstream and license

- Upstream: `https://github.com/apache/brpc.git`, `master`, commit
  `728fc108ea1f5c07aeae5167546462a05edcf47e` (`BRPC_VERSION 1.18.0`)
- All modifications to upstream are in
  `docs/patches/brpc-src-qnx-port.patch`, reproducible via
  `bash scripts/prepare_upstream.sh`
  (which runs `git apply --ignore-whitespace` at the pinned commit)
- brpc is Apache License 2.0; the patches and new files in this repository
  carry the same license (see `LICENSE`)
