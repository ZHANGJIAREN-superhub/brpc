# Project plan: porting the bthread core scheduler to QNX

> English summary of the plan document. The full Chinese original is
> [`01-企划书.md`](01-企划书.md). This file summarizes scope, technical
> approach, phased plan, and acceptance criteria.

## 1. Background and goal

brpc's core competitive strength is **bthread** — an M:N coroutine (user-space
threading) runtime. It lets applications create huge numbers of concurrent
execution units at very low cost and load-balances them across cores via
**work stealing**. On Linux, bthread depends heavily on platform-specific
facilities: the `futex` syscall and x86_64 context-switch assembly.

QNX is a hard real-time microkernel RTOS for automotive and industrial
control; its ecosystem lacks a comparable high-performance M:N coroutine
library. Porting bthread's core scheduling to QNX gives upper-layer
applications a lightweight concurrency model equivalent to Linux's.

**Goal** — make bthread's core scheduling usable on QNX (QEMU-emulated
x86_64):

1. bthread create / schedule / exit (`bthread_start_background` /
   `bthread_start_urgent` / `bthread_join`)
2. M:N scheduling and work stealing (TaskControl / TaskGroup / TaskMeta)
3. Context switching (`bthread_make_fcontext` / `bthread_jump_fcontext`
   assembly)
4. Synchronization primitives (butex / ParkingLot / bthread_mutex /
   bthread_cond)
5. Timers (`bthread_timer_add` / `bthread_timer_del`)

**Out of scope** (this milestone): IO event loop (epoll / EventDispatcher),
bthread IO methods (`bthread_read` etc.), the RPC protocol stack.

## 2. Why this is tractable

| Dimension | Linux x86_64 | QNX 8.0 x86_64 | Compatible? |
|-----------|--------------|----------------|-------------|
| Calling convention | System V AMD64 | System V AMD64 | yes |
| Threads | pthread | pthread | yes |
| Memory mapping | mmap | mmap | mostly (`MAP_ANON` naming) |
| Synchronization wait | futex (syscall) | no public futex | **no — must be emulated** |
| Event notification | epoll | ionotify/dispatch | no — out of scope this round |
| Thread naming | `prctl(PR_SET_NAME)` | `pthread_setname_np` | differs, non-critical path |

The only piece that requires real *design* is the **futex replacement**
(a userspace emulation with mutex+condvar and per-address hashed wait
queues, following brpc's existing, proven macOS implementation). Everything
else is compile-level adaptation. QNX x86_64 shares the System V AMD64 ABI
with Linux, so the context-switch assembly is reused with only macro
conditions changed.

## 3. Phased plan (each phase gated by verifiable deliverables)

| Phase | Content | Gate / deliverable | Result |
|-------|---------|--------------------|--------|
| 0 | Environment: QNX SDP 8.0 + QEMU + deploy + gdb loop | minimal C/C++ program runs on QNX under QEMU | done — `HELLO_FROM_QNX` |
| 1 | Context switch (`context.h/.cpp`, qnx_x86_64 assembly) | register/stack/FPU preservation tests pass | done — 8/8 |
| 2 | Scheduler core (butil platform layer, TC/TG/TM, work stealing, butex) | `start_background`/`join`/`start_urgent` usable, multiple workers | done — 6/6, 4 workers observed |
| 3 | Synchronization (full `OS_QNX` futex branch, parking_lot, mutex, cond) | mutex/cond/butex concurrency-correct under stress | done — 6/6 |
| 4 | Timers (`timer_thread`) | `timer_add`/`timer_del` accurate | done — 6/6 |
| 5 | Integration & acceptance | full regression vs. Linux baseline; stress; no deadlock/leak | done — 22/22 both platforms |

## 4. Acceptance criteria (as planned)

1. Core APIs (create/join/urgent/timer/mutex/cond) behave identically to the
   Linux baseline
2. Work stealing migrates tasks correctly across workers — no races, no
   deadlocks, no leaks
3. Context switching preserves registers, stack, and FPU environment
4. Long-running stress stable, no crashes

All four were met; see the acceptance table in
[`03-porting-log.md`](03-porting-log.md) §5.

## 5. Risks considered up front

- QNX assembler compatibility with Linux assembly directives → resolved in
  Phase 1 with a minimal validation first
- futex emulation correctness (requeue, wake-N semantics) → reused the
  proven macOS-pattern implementation + stress tests
- bvar/gflags dependency weight → stubbed via shim headers, keeping mutex
  semantics identical (the stubbed analyzer never activates)
- clang (qcc) vs gcc behavioral differences → `-std=gnu++14`, per-file
  compilation; details in the porting log
- No ThreadSanitizer on QNX → stress testing + code review
