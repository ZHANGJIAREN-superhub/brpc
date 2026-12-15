#!/usr/bin/env python3
"""在 QNX(QEMU) 中通过串口 base64 传输并运行一个可执行文件。

背景：该 quickstart 镜像无网卡驱动、无法挂载 FAT、无软驱，串口是唯一可用通道。
工作流：boot -> 自动登录的 root shell -> base64 逐行灌入 + Ctrl-D(VEOF) 结束
        -> cksum 校验 -> 运行 -> 抓取输出。

用法:
    python3 scripts/qnx_run.py -b build-qnx/context_smoke
"""

import argparse
import base64
import os
import socket
import subprocess
import sys
import threading
import time

SOCK = "/tmp/qnx-console.sock"
PROMPT = b"]# "


class Console:
    """后台持续读串口并落盘，避免 QEMU 写 socket 阻塞导致 guest 输出丢失。"""

    def __init__(self, sock, log_path=None):
        self.sock = sock
        self.buf = bytearray()
        self.lock = threading.Lock()
        self.alive = True
        self.log = open(log_path, "wb") if log_path else None
        self.thread = threading.Thread(target=self._reader, daemon=True)
        self.thread.start()

    def _reader(self):
        while self.alive:
            try:
                data = self.sock.recv(65536)
            except OSError:
                break
            if not data:
                break
            with self.lock:
                self.buf += data
            if self.log is not None:
                try:
                    self.log.write(data)
                    self.log.flush()
                except OSError:
                    pass

    def snapshot(self):
        with self.lock:
            return bytes(self.buf)

    def size(self):
        with self.lock:
            return len(self.buf)

    def text(self, start=0):
        return self.snapshot()[start:].decode("utf-8", "replace").replace("\r", "")

    def wait_bytes(self, needle, timeout, start=0):
        if isinstance(needle, str):
            needle = needle.encode()
        end = time.time() + timeout
        while time.time() < end:
            if self.snapshot().find(needle, start) >= 0:
                return True
            time.sleep(0.02)
        return False

    def wait_line(self, line, timeout, start=0):
        """等待某一整行（strip 后）等于 line，避免命中屏幕回显。"""
        end = time.time() + timeout
        while time.time() < end:
            for ln in self.text(start).split("\n"):
                if ln.strip() == line:
                    return True
            time.sleep(0.02)
        return False

    def wait_line_prefix(self, prefix, timeout, start=0):
        end = time.time() + timeout
        while time.time() < end:
            for ln in self.text(start).split("\n"):
                if ln.strip().startswith(prefix):
                    return True
            time.sleep(0.02)
        return False

    def send(self, data):
        if isinstance(data, str):
            data = data.encode()
        self.sock.sendall(data)

    def close(self):
        self.alive = False
        if self.log is not None:
            try:
                self.log.close()
            except OSError:
                pass


def wait_socket(path, proc, timeout=30.0):
    end = time.time() + timeout
    while time.time() < end:
        if os.path.exists(path):
            return True
        if proc.poll() is not None:
            return False
        time.sleep(0.1)
    return False


def send_lines(con, lines, per_line_delay=0.01):
    total = len(lines)
    for i, line in enumerate(lines):
        con.send(line + "\n")
        time.sleep(per_line_delay)
        if (i + 1) % 100 == 0 or i + 1 == total:
            print("  [host] sent %d/%d lines" % (i + 1, total), flush=True)


def make_fat_image(files, img):
    """生成 32MB FAT16 超级软盘镜像（无分区表）。

    files: [(宿主路径, 盘上 8.3 文件名), ...]
    """
    with open(img, "wb") as f:
        f.truncate(32 * 1024 * 1024)
    subprocess.run(["mkfs.vfat", "-F", "16", "-n", "QNXSHARE", img],
                   check=True, capture_output=True)
    for path, name in files:
        subprocess.run(["mcopy", "-o", "-i", img, path, "::" + name],
                       check=True, capture_output=True)


def upload_and_verify(con, binary, lines, tries=2):
    host_ck = subprocess.run(["cksum", binary], capture_output=True, text=True)
    fields = host_ck.stdout.split()
    host_crc = fields[0] if len(fields) >= 2 else ""
    host_size = fields[1] if len(fields) >= 2 else ""

    for attempt in range(1, tries + 1):
        print("[host] upload attempt %d/%d (%d lines)"
              % (attempt, tries, len(lines)), flush=True)
        # 关掉回显与流控，减少串口双向压力
        con.send("stty -echo -ixon 2>/dev/null; rm -f /tmp/ctx\n")
        time.sleep(0.5)
        mark = con.size()
        con.send("base64 -d > /tmp/ctx\n")  # 不等待提示符：base64 在等 stdin
        time.sleep(0.3)
        send_lines(con, lines)
        con.send(b"\x04")                    # VEOF：结束 base64 的标准输入
        if not con.wait_bytes(PROMPT, 90, start=mark):
            print("[host] base64 未返回提示符，重试", file=sys.stderr)
            con.send(b"\x04")
            time.sleep(1.0)
            continue
        time.sleep(0.3)

        mark = con.size()
        con.send("echo VB_MARK; cksum /tmp/ctx; ls -l /tmp/ctx; echo VE_MARK\n")
        if not con.wait_line("VE_MARK", 30, start=mark):
            print("[host] verify timeout", file=sys.stderr)
            continue
        time.sleep(0.2)
        raw = con.text(mark)
        region = raw.split("VB_MARK")[-1].split("VE_MARK")[0]
        print("[host] guest verify:%s" % "".join(
            "\n    " + ln for ln in region.strip().splitlines()), flush=True)
        if host_crc and host_crc in region and host_size in region:
            print("[host] checksum match (%s %s)" % (host_crc, host_size), flush=True)
            return True
        print("[host] checksum mismatch (host %s %s)" % (host_crc, host_size),
              flush=True)
    return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-b", "--binary")
    ap.add_argument("-c", "--command")
    ap.add_argument("--hdb", help="作为第二块 IDE 盘(-hdb)附加的镜像文件")
    ap.add_argument("--transport", choices=["fat", "serial"], default="fat",
                    help="部署通道：fat=第二块 FAT 盘（默认），serial=串口 base64")
    ap.add_argument("-i", "--image",
                    default=os.path.expanduser("~/qemu/qemu/output/disk-qemu.qcow2"))
    ap.add_argument("--boot-timeout", type=int, default=240)
    ap.add_argument("--run-timeout", type=int, default=600)
    ap.add_argument("-m", "--memory", default="2048")
    ap.add_argument("-s", "--smp", default="2")
    ap.add_argument("--session-log",
                    default=os.path.expanduser("~/qnx-session.log"))
    # 录屏相关：--display 打开 QEMU 图形窗口（需要 WSLg / X11）；
    #           --serial vc 把串口重定向到图形窗口内的文本控制台（手动演示用，
    #           此时脚本不再能注入命令，进入"手动模式"）。
    ap.add_argument("--display", choices=["none", "gtk", "sdl"], default="none")
    ap.add_argument("--serial", choices=["socket", "vc"], default="socket")
    ap.add_argument("--pause", type=float, default=0,
                    help="登录后、运行程序前停顿的秒数，方便边讲边录")
    ap.add_argument("--stage", action="append", default=[], metavar="NAME=PATH",
                    help="额外放进共享 FAT 盘的程序（可重复），盘上文件名用 NAME。"
                         "配合 --serial vc 可在同一个虚拟机里手动敲命令多次运行，"
                         "例如 --stage DEMO=build-qnx/bthread_demo")
    args = ap.parse_args()

    # 解析 --stage NAME=PATH
    staged = []
    for spec in args.stage:
        if "=" not in spec:
            print("--stage 需要 NAME=PATH 形式: %s" % spec, file=sys.stderr)
            return 2
        name, path = spec.split("=", 1)
        path = os.path.abspath(os.path.expanduser(path))
        if not os.path.exists(path):
            print("--stage 文件不存在: %s" % path, file=sys.stderr)
            return 2
        staged.append((path, name.upper()))

    binary = None
    lines = []
    if args.binary:
        binary = os.path.abspath(os.path.expanduser(args.binary))
        if not os.path.exists(binary):
            print("binary not found: %s" % binary, file=sys.stderr)
            return 2
        with open(binary, "rb") as f:
            payload = base64.b64encode(f.read()).decode()
        lines = [payload[i:i + 76] for i in range(0, len(payload), 76)]
    elif not args.command and args.serial != "vc":
        print("需要 -b/--binary 或 -c/--command（--serial vc 手动模式除外）",
              file=sys.stderr)
        return 2

    if os.path.exists(SOCK):
        os.unlink(SOCK)

    fat_img = None
    if (binary or staged) and args.transport == "fat":
        fat_img = "/tmp/qnx-share.img"
        files = ([(binary, "CTX.BIN")] if binary else []) + staged
        make_fat_image(files, fat_img)
        print("[host] FAT image ready: %s（%d 个文件）"
              % (fat_img, len(files)), flush=True)
        for path, name in files:
            print("[host]   %-10s <- %s (%d bytes)"
                  % (name, path, os.path.getsize(path)), flush=True)

    if args.display != "none" and not os.environ.get("DISPLAY"):
        # WSLg 的 X socket 在 /tmp/.X11-unix/X0，直接指定即可弹窗
        os.environ["DISPLAY"] = ":0"

    qemu_cmd = [
        "qemu-system-x86_64",
        "-m", args.memory, "-smp", args.smp,
        "-enable-kvm", "-cpu", "host",
        "-display", args.display,
        "-drive", "file=%s,format=qcow2,if=ide" % args.image,
        "-no-reboot",
    ]
    if args.serial == "vc":
        # 串口输出渲染到 QEMU 窗口里的文本控制台（手动输入用）
        qemu_cmd += ["-serial", "vc"]
    else:
        qemu_cmd += ["-serial", "unix:%s,server=on,wait=off" % SOCK]
    if args.hdb:
        qemu_cmd += ["-hdb", os.path.abspath(os.path.expanduser(args.hdb))]
    elif fat_img:
        qemu_cmd += ["-hdb", fat_img]
    print("[host] qemu: %s" % " ".join(qemu_cmd), flush=True)
    qlog = open("/tmp/qemu-qnx.log", "wb")
    proc = subprocess.Popen(qemu_cmd, stdout=qlog, stderr=subprocess.STDOUT)

    sock = None
    con = None
    rc = 1

    if args.serial == "vc":
        print("[host] 手动模式：QEMU 窗口已打开，串口控制台显示在窗口内。", flush=True)
        print("[host] 在窗口里输入 root 登录（密码也是 root）。", flush=True)
        if staged:
            print("[host] 这次虚拟机里已放入以下程序（在窗口里按顺序敲）:", flush=True)
            print("    mount -tdos /dev/hd1 /mnt", flush=True)
            print("    ls -l /mnt", flush=True)
            for _, name in staged:
                target = name.lower()
                print("    cp /mnt/%s /tmp/%s; chmod +x /tmp/%s; /tmp/%s"
                      % (name, target, target, target), flush=True)
        print("[host] 关闭窗口或在此按 Ctrl+C 结束。", flush=True)
        try:
            proc.wait()
        except KeyboardInterrupt:
            proc.terminate()
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.kill()
        finally:
            qlog.close()
        return 0

    try:
        if not wait_socket(SOCK, proc):
            print("[host] qemu 未能创建串口 socket，见 /tmp/qemu-qnx.log", file=sys.stderr)
            # 最常见原因：上一个 QEMU 还开着，qcow2 磁盘被它锁住，
            # 新实例启动即退出。把 qemu 自己的报错打出来，省得去翻日志。
            try:
                with open("/tmp/qemu-qnx.log", "r", errors="replace") as f:
                    tail = f.read()[-800:]
                if tail.strip():
                    print("[host] qemu 输出：\n%s" % tail.strip(), file=sys.stderr)
                if 'write" lock' in tail or "write lock" in tail:
                    print("[host] 提示：磁盘镜像被另一个 QEMU 占用，"
                          "先执行 pkill -f qemu-system-x86_64 再重试", file=sys.stderr)
            except OSError:
                pass
            return 3
        sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        sock.connect(SOCK)
        con = Console(sock, args.session_log)
        print("[host] session log -> %s" % args.session_log, flush=True)

        pos = 0
        deadline = time.time() + args.boot_timeout
        ready = False
        while time.time() < deadline:
            buf = con.snapshot()
            if buf.find(PROMPT, pos) >= 0:
                ready = True
                break
            i = buf.find(b"login:", pos)
            if i >= 0:
                pos = i + len(b"login:")
                print("[host] login prompt, sending root", flush=True)
                con.send("root\n")
                time.sleep(1.2)
                j = con.snapshot().find(b"Password:", pos)
                if j >= 0:
                    pos = j + len(b"Password:")
                    print("[host] password prompt, sending root", flush=True)
                    con.send("root\n")
                    time.sleep(1.2)
                continue
            time.sleep(0.2)
        if not ready:
            print("[host] 等待 root shell 超时，末尾输出如下：", file=sys.stderr)
            print(con.text()[-1500:], file=sys.stderr)
            return 4
        print("[host] root shell ready", flush=True)
        time.sleep(1.0)  # 等残余启动日志输出完
        if args.pause > 0:
            print("[host] pause %.1fs（录屏讲解用）..." % args.pause, flush=True)
            time.sleep(args.pause)

        run_cmd = args.command
        if binary:
            # 允许 -b 与 -c 同时使用：先把程序部署到 /tmp/ctx，再用 -c 指定的
            # shell 命令运行它（例如后台跑 + 同时调 pidin 看内核线程表）。
            run_cmd = args.command or "/tmp/ctx"
            used_fat = False
            if fat_img:
                mark = con.size()
                con.send("mkdir -p /mnt; mount -tdos /dev/hd1 /mnt 2>/dev/null; "
                         "echo MOUNT_RC=$?\n")
                if con.wait_line_prefix("MOUNT_RC=", 20, start=mark) and \
                        "MOUNT_RC=0" in con.text(mark):
                    used_fat = True
                else:
                    print("[host] FAT 挂载失败，回退串口传输", flush=True)
            if used_fat:
                con.send("cp /mnt/CTX.BIN /tmp/ctx && chmod +x /tmp/ctx "
                         "&& wc -c /tmp/ctx\n")
                time.sleep(0.6)
                print("[host] deployed via FAT (/dev/hd1)", flush=True)
            else:
                good = upload_and_verify(con, binary, lines)
                if not good:
                    print("[host] WARN: 传输校验失败，仍尝试运行", flush=True)
                con.send("chmod +x /tmp/ctx\n")
                time.sleep(0.5)
        mark = con.size()
        tag = "RUN%d" % int(time.time() % 100000)
        con.send("echo %s_BEGIN\n" % tag)
        con.send("%s; echo %s_RC=$?\n" % (run_cmd, tag))
        if not con.wait_line_prefix("%s_RC=" % tag, args.run_timeout, start=mark):
            print("[host] 程序运行超时", file=sys.stderr)
            return 7
        time.sleep(0.3)
        raw = con.text(mark)
        body = raw.split("%s_BEGIN" % tag)[-1].rsplit("%s_RC=" % tag, 1)[0]
        print("\n===== QNX PROGRAM OUTPUT =====")
        print(body.strip("\n"))
        print("===== END OUTPUT =====")
        rc_line = [ln.strip() for ln in raw.split("\n")
                   if ln.strip().startswith("%s_RC=" % tag)]
        rc_str = rc_line[-1].split("=", 1)[1].strip() if rc_line else "?"
        print("[host] guest exit code: %s" % rc_str, flush=True)
        try:
            rc = 0 if int(rc_str) == 0 else 6
        except ValueError:
            rc = 6
        if "ALL_PASS" in body:
            print("[host] ALL_PASS detected", flush=True)
    finally:
        if con is not None:
            con.close()
        if sock is not None:
            try:
                sock.close()
            except OSError:
                pass
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        qlog.close()
        if os.path.exists(SOCK):
            os.unlink(SOCK)
    return rc


if __name__ == "__main__":
    sys.exit(main())
