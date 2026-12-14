# QNX + QEMU execution environment setup guide

> Goal: a complete cross-compile → deploy → debug loop for the brpc bthread
> core scheduler on QEMU-emulated QNX x86_64.
> Baseline: QNX SDP 8.0 (free non-commercial license) · x86_64 · development
> host Windows (the original environment); Linux host commands are annotated
> alongside. The Chinese original of this document is
> `docs/02-执行资源配置手册.md`.

---

## 0. Resource inventory

| Category | Resource | Purpose | How obtained |
|----------|----------|---------|--------------|
| Dev host | Windows (original) / Linux | cross-compile host | existing / spare machine |
| RTOS SDK | QNX SDP 8.0 | toolchain + target libraries | myQNX account + free non-commercial license |
| Emulator | QEMU | run QNX x86_64 | installed (10.2.0) |
| Boot image | QNX QEMU BSP image | boot QNX under QEMU | bundled with QNX SDP / official |
| Build | CMake ≥3.15 | cross build | already available |
| Debug | ntox86_64-gdb | remote debugging | bundled with QNX SDP |

---

## 1. Development host preparation

- Disk: a full QNX SDP 8.0 install is **8 GB+**; 30 GB free recommended
- RAM: cross-compiling + running QEMU — **≥ 8 GB** recommended
- Operating system:
  - **WSL2 (recommended)**: the working machine has Ubuntu 26.04 + `/dev/kvm`;
    wins on BSP builds, QEMU acceleration, and path handling — see section 7
  - **Native Windows**: QNX SDP 8.0 ships a Windows-host edition that can
    cross-compile; good for quick toolchain sanity checks
  - **Standalone Linux machine**: equivalent to WSL2

> Sections 2–6 of this guide follow the Windows environment (completed and
> verified); section 7 gives the full WSL migration path. Both environments
> share the same source changes.

---

## 2. QNX SDP 8.0 installation and configuration

### 2.1 Obtaining it (free non-commercial license)

QNX SDP 8.0 offers a **free non-commercial license (no time limit)** for
hobbyists / students / individual developers — that is how this project
obtained it.

1. Register / log in to a myQNX account: https://www.qnx.com/account/
2. Open the official page **"Free Access to QNX SDP 8.0 for Non-Commercial
   Use"**
3. Accept the **non-commercial license terms** after logging in; you get the
   free license and the download entry point
4. Download the installer (`.exe` on Windows, `qnxsdp-8.0.sh` on Linux; exact
   filename may vary)

> Note: this license is **non-commercial** and still requires a myQNX account
> (not fully registration-free). Compared to the 30-day evaluation license of
> 7.1, its advantages are **free and no expiry**.

### 2.2 Installing

- **Windows**: run the installer and pick an install directory (this guide
  uses `C:\qnx800` as the example)
- **Linux**:
  ```bash
  chmod +x qnxsdp-8.0.sh
  ./qnxsdp-8.0.sh
  # follow the prompts to pick an install directory, e.g. ~/qnx800
  ```

### 2.3 Environment variables (critical)

After installation, QNX provides a one-shot environment script that sets
`QNX_HOST` / `QNX_TARGET` / `QNX_CONFIGURATION` /
`QNX_CONFIGURATION_EXCLUSIVE` and updates `PATH`.

- **Windows (run in every new terminal)**:
  ```bat
  C:\QNX\platform\qnxsdp-env.bat
  ```
- **Linux**:
  ```bash
  source ~/qnx800/qnxsdp-env.sh
  ```

Core variables set by the script (as measured on this machine):

| Variable | Value on this machine | Meaning |
|----------|------------------------|---------|
| `QNX_HOST` | `C:\QNX\platform\host\win64\x86_64` | host tools (compilers, gdb) |
| `QNX_TARGET` | `C:\QNX\platform\target\qnx` | target filesystem (headers, libs) |
| `QNX_CONFIGURATION` | `C:\QNX\config` | license config dir (moved here) |
| `QNX_CONFIGURATION_EXCLUSIVE` | `C:\QNX\config` | force exclusive use of that config dir |

> **Key pitfall**: on QNX 8.0, `license.dll` is only actually read when
> `QNX_CONFIGURATION_EXCLUSIVE` points at the license directory (the one
> containing `license\licenses`). If only `QNX_CONFIGURATION` is set, `qcc`
> fails real compilations with `license check failed` (while `qcc -V` merely
> lists variants and does no license check — easy to misread as "environment
> ready").
> The stock `qnxsdp-env.bat` hard-codes both to `%USERPROFILE%/.qnx`;
> **this machine edited lines 14–15 to point at `C:/QNX/config`**, so a new
> terminal + the script is enough to compile with `qcc`. After moving machines
> or reinstalling, the edit must be repeated.

### 2.4 Licensing

- Non-commercial license: bound automatically after accepting the terms in
  myQNX; no expiry
- Commercial: bind a commercial license key in QNX Software Center if needed
- Status on this machine (`qlicense -listLicenseKeys`):
  ```
  [2CYS-EUD1-36Z0-DRHY-T6XE] - Activated - QNX Software Development Platform 8.0 Education
  ```
- License directory layout (created after activation):
  `C:\QNX\config\license\{licenses, ownership, heartbeats}` plus
  corresponding `.signature` files

### 2.5 Verification

```bat
:: Windows (run qnxsdp-env.bat first; config dir must point at C:\QNX\config)
qcc -V
```
```bash
# Linux
qcc -V
```

Measured output (QNX SDP 8.0's qcc default variant is still gcc 12.2.0):

```
	12.2.0,gcc_ntoaarch64le
	12.2.0,gcc_ntoaarch64le_cxx
	12.2.0,gcc_ntoaarch64le_gpp
	12.2.0,gcc_ntox86_64	(default)
	12.2.0,gcc_ntox86_64_cxx
	12.2.0,gcc_ntox86_64_gpp
```

What actually proves the environment works is **compiling something for
real** (`qcc -V` does not validate the license):

```bat
qcc -V gcc_ntox86_64 -o hello hello.c
:: the artifact should be elf64-x86-64 (confirm with ntox86_64-objdump -f)
```

> Also note: intermediate build paths **must not contain non-ASCII
> characters**. On this machine the user directory has a Chinese name, and
> `cc1` fails with `No such file or directory` due to path encoding — build
> directories (e.g. `d:\task\brpc\build`) must live on pure-ASCII paths.

---

## 3. QEMU installation and the QNX boot image

### 3.1 Installing QEMU (done)

QEMU 10.2.0 installed at `C:\Program Files\qemu`. Verify:

```powershell
& 'C:\Program Files\qemu\qemu-system-x86_64.exe' --version
```

### 3.2 Preparing the QNX boot image (done)

Using the official QSC **QNX 8.0 QEMU Quickstart image**
(`com.qnx.qnx800.quickstart.qemu`), from the same download channel as the
Linux host tools:

1. QSC command-line download (Windows side; requires real network access):

```bat
qnxsoftwarecenter_clt.bat -installPackage com.qnx.qnx800.quickstart.qemu,com.qnx.qnx800.quickstart.qemu.0,com.qnx.qnx800.quickstart.qemu.1,com.qnx.qnx800.quickstart.qemu.2 -destination C:\qnx-staging -unmanaged
```

2. The image arrives as 3 split volumes
   (`images/qemu/qnx_sdp8.0_qemu_quickstart_20260902.tar.gz.{0,1,2}`, ~2.4 GB
   total); concatenate in order and unpack:

```bash
cat ...tar.gz.0 ...tar.gz.1 ...tar.gz.2 > qnx_quickstart.tar.gz
tar -xzf qnx_quickstart.tar.gz -C ~/qemu
```

3. Artifacts (under `~/qemu/qemu/output/`):

| File | Description |
|------|-------------|
| `ifs.bin` | 18 MB IFS boot image |
| `disk-qemu` | 51 GB raw disk (boot + system + data partitions) |
| `options` / `di.params` | image generation parameters (4 CPU / 4G RAM / headless / dhcp) |

> The raw image was converted to qcow2 to save space (see 7.6). `ifs.bin`
> alone boots the kernel, but `/usr` lives on the disk — the full system
> requires the disk attached.

### 3.3 Booting QEMU (done)

```bash
# First verification: run directly in WSL (KVM-accelerated)
cd ~/qemu/qemu/output
timeout 75 qemu-system-x86_64 -m 2048 -smp 4 -enable-kvm -cpu host \
        -nographic -drive file=disk-qemu.qcow2,format=qcow2,if=ide

# Day-to-day: this project's script
bash scripts/run_qemu.sh -i ~/qemu/qemu/output/disk-qemu.qcow2 -m 4096 -s 4
```

Boot result: the serial console prints the full boot log ending at `login:`;
because `-nographic` means no `/dev/screen`, graphics components
(screen/wm/demolauncher) are skipped as expected.

Key parameters:
- `-m 4096`: 4 GB RAM (image default is 4G)
- `-smp 4`: 4 cores (matches the bthread worker count)
- `-drive file=...,if=ide`: IDE controller, matching the image's partition
  layout
- `-nographic`: serial port is the console; `Ctrl-A` then `X` quits

---

## 4. Cross-compilation environment

### 4.1 Toolchain notes

| Item | Value |
|------|-------|
| C compiler | `qcc` (frontend) → clang |
| C++ compiler | `QCC` (frontend) → clang++ |
| Target triple | `x86_64-pc-nto-qnx8.0.0` (verify locally) |
| Debugger | `ntox86_64-gdb` |

> Notes:
> - QNX 8.0's `qcc` is backed by **clang/LLVM** (7.x was gcc).
> - C++ frontend: on Windows hosts it is `QCC` (uppercase); **on Linux/WSL
>   hosts it is `q++`** — there is no `QCC`.

### 4.2 Quick cross-compile check

```bat
:: Windows (assuming qnxsdp-env.bat has been sourced)
QCC -V <x86_64 variant> -o hello hello.cpp
:: find the variant name in the actual `qcc -V` output
```

### 4.3 Cross-compiling brpc bthread (CMake)

Using this project's toolchain file
`cmake/toolchain-qnx-x86_64.cmake`:

```powershell
cd d:\task\brpc\brpc-src
cmake -B build-qnx -DCMAKE_TOOLCHAIN_FILE=../cmake/toolchain-qnx-x86_64.cmake `
      -DBUILD_UNIT_TESTS=OFF -DWITH_GLOG=OFF -DWITH_THRIFT=OFF
cmake --build build-qnx -j
```

> The CMake trimming options needed for the bthread core port (disabling
> tcmalloc/glog/thrift and other Linux-specific dependencies) were determined
> incrementally from actual compile errors entering Phase 2; the above is the
> basic skeleton. The scripts under `scripts/` (used for the delivered
> regression) compile the source list directly with q++/qcc and do not depend
> on brpc's CMake build.

---

## 5. Deploy and debug loop

### 5.1 Deployment (done: FAT second disk; serial base64 as fallback)

Recorded up-front so nobody repeats the dead ends:

| Method | Measured result |
|--------|-----------------|
| Network (ftp/tftp/curl) | ✗ the image ships **no NIC driver at all** (`find / -name 'devnp*'` is empty, `ifconfig -a` shows only `lo0`); adding `e1000`/virtio to QEMU does not help |
| Second FAT disk (with partition table) | ✗ block device `/dev/hd1t14` visible, but `mount -tdos` fails with `Invalid argument` |
| **Second FAT disk (superfloppy, no partition table)** | ✓ **works** (preferred): the whole disk is FAT16, device is `/dev/hd1`, `mount -tdos /dev/hd1 /mnt` succeeds |
| Floppy image | ✗ the image has no floppy driver, no `/dev/fd*` |
| Serial + base64 | ✓ works (QNX ships `/usr/bin/base64`), but `^S/^Q` software-flow-control bytes appear and long transfers risk dropped characters — fallback only |

> The key: the image ships `fs-dos.so` (`ls /lib/dll/fs-*.so`), so FAT itself
> is fine; **the failures came from the partition-table scheme**. Formatting
> the image as a "superfloppy" (`mkfs.vfat` on the whole disk, no partition
> table) makes it mountable.

This is wrapped in a script, so day-to-day deployment is one command (it
builds the FAT image, boots QEMU, logs in, copies, and runs):

```bash
# build
bash scripts/build_context_test.sh

# deploy + run + capture output (FAT channel)
python3 scripts/qnx_run.py -b build-qnx/context_smoke

# run a single diagnostic command
python3 scripts/qnx_run.py -c "mount -tdos /dev/hd1 /mnt; ls /mnt"

# fall back to serial base64
python3 scripts/qnx_run.py -b build-qnx/context_smoke --transport serial
```

Equivalent guest-side commands (guest account `root` / `root`):

```sh
mount -tdos /dev/hd1 /mnt
cp /mnt/CTX.BIN /tmp/ctx && chmod +x /tmp/ctx && /tmp/ctx
```

Measured: a 15952-byte QNX x86_64 ELF copied in via the FAT disk executes
normally (dynamically linked against `libc++.so.2 / libm.so.3 / libc.so.6 /
libgcc_s.so.1`, all present in the image).

> Serial-fallback caveat: when terminating `base64 -d > file` with Ctrl-D
> (VEOF), if the preceding newline was swallowed by flow control, Ctrl-D only
> flushes the line instead of producing EOF — it looks like a hang. The FAT
> channel has no such issue.

### 5.2 Remote debugging with gdb (done)

1. Boot QEMU in debug mode (`-S` pauses at start + opens port 1234):

```bash
cd ~/qemu/qemu/output
qemu-system-x86_64 -m 2048 -smp 4 -enable-kvm -cpu host \
    -display none -serial file:/tmp/qemu_serial.log \
    -drive file=disk-qemu.qcow2,format=qcow2,if=ide \
    -S -gdb tcp::1234 &
```

2. On the host, connect with QNX's cross gdb:

```bash
. ~/qnx800/qnxsdp-env.sh
ntox86_64-gdb -ex 'set confirm off' -ex 'target remote :1234' \
              -ex 'info registers rip' -ex 'detach'
```

Measured output:

```
0x000000000000fff0 in ?? ()
rip            0xfff0
```

i.e. connected to QEMU and stopped at the BIOS reset vector — the debug
channel works.

> Dependency pitfall: QNX 8's `ntox86_64-gdb` links the system
> `libpython3.13.so.1.0`; in WSL run `sudo apt install -y libpython3.13`
> first, otherwise gdb fails at startup with a missing shared library.

---

## 6. Readiness checklist (environment gate)

All boxes ticked → proceed to Phase 1 (context-switch port validation):

- [x] `qcc -V` lists the x86_64 variants (clang-based)
- [x] `qemu-system-x86_64 --version` works (10.2.1)
- [x] QEMU boots the QNX image, serial console shows a login prompt (KVM
  accelerated)
- [x] a cross-compiled hello program runs on QNX inside QEMU (prints
  `HELLO_FROM_QNX`)
- [x] `ntox86_64-gdb` can `target remote` into QEMU and read registers
  (rip=0xfff0)

> Phase 0 complete; Phase 1 (context-switch assembly validation) can start.

### 6.1 Phase 1: context-switch validation (done, 8/8 passing)

Goal: prove that the `qnx_x86_64` assembly in `bthread/context.cpp`
(`bthread_make_fcontext` / `bthread_jump_fcontext`) is semantically correct
on QNX x86_64.

Test file: `tests/context_smoke.cpp` (depends only on `bthread/context.h`;
pulls in no other butil/bthread modules). The register-class assertions use
small inline-assembly helpers (`ctx_probe_regs` / `ctx_probe_xmm` /
`ctx_get_mxcsr`, etc.).

Measured result (QEMU + KVM, `-smp 2`):

```
== context_smoke (QNX x86_64) ==
[PASS] basic: vp 传入正确、回传值 = vp+1
[PASS] loop: 200000 次往返，计数正确
[PASS] stack: 协程栈落在给定区间、协程内 printf 正常
[PASS] callee-saved: rbx/rbp/r12-r15 跨切换保持
[PASS] xmm: xmm6-xmm15 跨切换保持
[PASS] fpu: preserve_fpu=true 恢复 MXCSR 与 x87 控制字
[PASS] fpu: preserve_fpu=false 不恢复（符合设计）
[PASS] multi: 8 个上下文轮转 40000 次，各自计数正确
RESULT: 8 passed, 0 failed
ALL_PASS
```

(Check labels kept from the original run log; translation: basic = vp
passed in correctly, return value = vp+1; loop = 200000 round-trips, count
correct; stack = coroutine stack within given bounds, printf inside the
coroutine works; callee-saved/xmm = preserved across switches;
fpu = MXCSR and x87 control word restored with preserve_fpu=true, not
restored with preserve_fpu=false (by design); multi = 8 contexts round-robin
40000 times, each count correct.)

Coverage and conclusions:

| Test | What it verifies | Conclusion |
|------|------------------|------------|
| basic | first jump after `make`, `vp` in and return value out | context entry/return path correct |
| loop | 200000 round-trip switches | no drift in per-switch stack save/restore |
| stack | coroutine locals within `[stk, stk+size)`, variadic `printf` inside coroutine | stack-top computation and 16-byte alignment match the SysV ABI |
| callee-saved | `rbx/rbp/r12-r15` restored after coroutine clobbers them | the 6 GP registers' push/pop correct |
| xmm | `xmm6-xmm15` restored after clobbering | `movups` save/restore correct |
| fpu=true | MXCSR / x87 CW set by the main context restored after the coroutine changes them | `%rcx` (4th arg) branch and `stmxcsr/fnstcw/ldmxcsr/fldcw` correct |
| fpu=false | coroutine's MXCSR / CW changes "leak" back to the main context | the skip-save branch is really taken |
| multi | 8 contexts on independent stacks, 40000 round-robins | contexts do not interfere (multi-TC/TG scenario) |

Implementation notes (matching the `context.cpp` assembly):

- In `bthread_make_fcontext(sp, size, fn)`, `sp` is the **stack top (high
  address)**; `size` is unused (the caller guarantees stack size). The
  assembly does `andq $-16, %rax; leaq -0xe8(%rax), %rax`, stores `fn` at
  `0xd8` (the return-address slot) and `finish` at `0xe0` (the pseudo return
  address for when `fn` returns normally; `finish` calls `_exit`).
- On entering `fn`, `%rsp = rax + 0xe0`, so `%rsp % 16 == 8` — matching the
  ABI state right after a `call`, hence `printf` works directly inside the
  coroutine.
- In `bthread_jump_fcontext(ofc, nfc, vp, preserve_fpu)` the 4th argument
  lands in `%rcx`: when 0, MXCSR/x87 CW save/restore is skipped;
  `xmm6-xmm15` are **always** saved/restored. `vp` is written to both `%rax`
  and `%rdi`, then `jmp *%r8` (`r8` holds the context's return-address slot).

> Conclusion: bthread context switching works stably on QNX x86_64. Phase 1
> complete; Phase 2 (butil platform layer + scheduler core) can start.

---

## 7. Full WSL migration path (recommended)

> Conclusion: if the goal is the full "port + QEMU debug" workflow, do it
> directly in WSL — less friction than a Windows host. The differences are
> confined to build scripts and virtualization; source changes carry over
> untouched.

### 7.1 Measured starting point

| Item | Measured |
|------|----------|
| WSL | Ubuntu 26.04 LTS, WSL2, 32 cores, 923 GB free on root |
| `/dev/kvm` | present (user must be in the `kvm` group for read/write) |
| Preinstalled | gcc/g++/make yes; **qemu and cmake no** |
| Existing QNX install | `C:\QNX\platform\host\linux` held only gdb resources, **no Linux-host compilers**; solved by downloading the Linux-host packages via the QSC command line (see 7.3) |

### 7.2 Base WSL environment (done)

```bash
sudo apt update && sudo apt install -y build-essential cmake git \
     qemu-system-x86 qemu-utils gdb
sudo usermod -aG kvm $USER      # takes effect after re-login, else QEMU falls back to TCG
```

Measured: QEMU 10.2.1, CMake 4.2.3, user in the `kvm` group, `/dev/kvm`
readable/writable.

### 7.3 Installing Linux-host QNX SDP 8.0 (done)

No Linux GUI installer was used. Instead, the **Windows-side QSC command
line downloaded the Linux-host packages, which were then unpacked inside
WSL** — no myQNX login needed on the Linux side:

1. QSC command-line prep (one-time, Windows side):
   - the CLT crashes if its default `user.home` contains non-ASCII; create an
     ASCII alias with an NTFS junction:
     `mklink /J C:\qnxhome "C:\Users\<your Windows profile>"`
   - add `-Duser.home=C:\qnxhome` to the `-vmargs` in
     `qnxsoftwarecenter.ini`
   - set `USERPROFILE=C:\qnxhome` when running; **a real network connection
     is required** (a sandbox will block it)
2. Sync metadata and download the Linux-host dependency closure:

```bat
qnxsoftwarecenter_clt.bat -mirror
qnxsoftwarecenter_clt.bat -installPackage <25 packages, comma-separated> -destination C:\qnx-linux -unmanaged
```

   `-unmanaged` skips the host filter — the key to installing Linux packages
   on Windows; it also skips dependency resolution, so the closure must be
   expanded manually from `content.xml` (25 packages on this machine, plus
   `liblicense`).
3. Unpack inside WSL (`.qpkg` files are actually tar.xz; symlinks and
   permissions survive):

```bash
find /mnt/c/qnx-linux/downloads -name '*.qpkg' \
     -exec tar -xJf {} -C ~/qnx800 --exclude='.packages/*' ';'
chmod +x ~/qnx800/host/linux/x86_64/usr/bin/*
```

4. The `target` directory is host-independent — reuse the Windows install:

```bash
cp -a /mnt/c/QNX/platform/target/qnx/. ~/qnx800/target/qnx/
```

Final layout: `~/qnx800/{host/linux/x86_64, target/qnx, qnxsdp-env.sh}`,
about 4.3 GB (ext4).

> Note: the Linux-host C++ frontend is `q++`, not `QCC` (`QCC` exists only on
> Windows hosts).

### 7.4 Licensing (done; no migration needed)

The non-commercial Education license reuses the Windows license files
directly, **no Deactivate on Windows required**:

```bash
mkdir -p ~/.qnx/license
cp /mnt/c/QNX/config/license/* ~/.qnx/license/
qlicense -listLicenseKeys        # [2CYS-EUD1-36Z0-DRHY-T6XE] - Activated
qcc -V gcc_ntox86_64 -o /tmp/hello hello.c && file /tmp/hello
# /tmp/hello: ELF 64-bit LSB pie executable, x86-64, interpreter /usr/lib/ldqnx-64.so.2
```

### 7.5 Source and build directory layout

- QNX: `~/qnx800` (ext4)
- Sources: `~/work/brpc-src` (ext4); **do not build directly on `/mnt/d`** —
  the 9p filesystem is several times slower for a many-small-files build like
  brpc's
- Sync method: `git clone /mnt/d/task/brpc/brpc-src ~/work/brpc-src` (carries
  the modified sys_futex and context along)
- `d:\task\brpc` remains the documentation & delivery area

### 7.6 Using this project's scripts

```bash
bash scripts/check_env.sh          # environment health check (real compile probe + license + KVM)
bash scripts/run_qemu.sh -i qnx.img              # KVM-accelerated boot
bash scripts/run_qemu.sh -k ifs.bin -d           # load the IFS directly, pause for gdb
ntox86_64-gdb ./your_binary -ex 'target remote :1234'
```

> Files on `/mnt/d` carry no execute bit — always invoke via
> `bash scripts/xxx.sh`.

### 7.7 Windows host vs WSL/Linux host, summarized

| Item | Windows host | WSL/Linux host |
|------|--------------|----------------|
| Source changes | none | none |
| Path issues | no non-ASCII, forward slashes | none |
| BSP → IFS | needs MSYS2/WSL | native make/bash/mkifs |
| QEMU acceleration | WHPX/TCG | KVM (`/dev/kvm` available here) |
| C++ frontend | `QCC` | `q++` |
| Environment state | usable (compiling only) | **ready; `check_env.sh` all green** |

---

## Appendix: configuration artifacts shipped in this repo

| File | Purpose |
|------|---------|
| `scripts/check_env.ps1` | Windows environment check |
| `scripts/run_qemu.ps1` | Windows QEMU boot + gdb debug template |
| `scripts/check_env.sh` | **WSL/Linux environment check** (compile probe, license, KVM) |
| `scripts/run_qemu.sh` | **WSL/Linux QEMU boot** (auto-enables KVM) |
| `cmake/toolchain-qnx-x86_64.cmake` | CMake cross toolchain (Windows/Linux, depends on QNX_HOST) |
| `scripts/prepare_upstream.sh` | clone upstream brpc at the pinned commit + apply the port patch |
