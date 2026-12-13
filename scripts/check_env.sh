#!/usr/bin/env bash
# QNX 移植环境检测脚本（Linux / WSL 版）
# 用法：bash scripts/check_env.sh
# 说明：检测交叉编译、QNX 许可、QEMU(KVM)、交叉 gdb 是否就绪。

set -u

green()  { printf '\033[32m%s\033[0m\n' "$*"; }
red()    { printf '\033[31m%s\033[0m\n' "$*"; }
yellow() { printf '\033[33m%s\033[0m\n' "$*"; }
ok()     { green "[OK]   $*"; }
miss()   { red   "[MISS] $*"; }
warn()   { yellow "[WARN] $*"; }

FAIL=0
no() { miss "$*"; FAIL=$((FAIL + 1)); }

echo "========== QNX 移植环境检测（Linux / WSL）=========="

echo
echo "---- 基础构建工具 ----"
for c in git cmake gcc g++ make; do
    if command -v "$c" >/dev/null 2>&1; then
        ok "$c"
    else
        no "$c 未安装 -> sudo apt install -y build-essential cmake git"
    fi
done

echo
echo "---- QNX SDP 工具链 ----"
# 未设置时尝试加载常见安装位置的环境脚本
if [ -z "${QNX_HOST:-}" ]; then
    for f in "$HOME/qnx800/qnxsdp-env.sh" "$HOME/qnx/qnxsdp-env.sh"; do
        if [ -f "$f" ]; then
            # shellcheck disable=SC1090
            . "$f" >/dev/null 2>&1
            ok "已自动加载 $f"
            break
        fi
    done
fi

if [ -n "${QNX_HOST:-}" ]; then
    ok "QNX_HOST=$QNX_HOST"
else
    no "QNX_HOST 未设置（安装 Linux 版 SDP 8.0 后 source ~/qnx800/qnxsdp-env.sh）"
fi
if [ -n "${QNX_TARGET:-}" ]; then
    ok "QNX_TARGET=$QNX_TARGET"
else
    no "QNX_TARGET 未设置"
fi

if command -v qcc >/dev/null 2>&1; then
    ok "qcc: $(command -v qcc)"
else
    no "qcc 不在 PATH（需把 QNX_HOST/usr/bin 加入 PATH）"
fi
if command -v QCC >/dev/null 2>&1; then
    ok "QCC: $(command -v QCC)"
elif command -v q++ >/dev/null 2>&1; then
    ok "q++: $(command -v q++)（Linux 版 C++ 前端）"
else
    no "未找到 C++ 前端（应为 QCC 或 q++）"
fi

echo
echo "---- QNX 许可证 ----"
if command -v qlicense >/dev/null 2>&1; then
    LIC_OUT=$(qlicense -listLicenseKeys 2>&1 || true)
    if printf '%s' "$LIC_OUT" | grep -q 'Activated'; then
        ok "$(printf '%s' "$LIC_OUT" | grep 'Activated' | head -1)"
    elif printf '%s' "$LIC_OUT" | grep -q 'Missing license file'; then
        no "找不到许可文件：确认 QNX_CONFIGURATION 指向含 license/licenses 的目录"
    else
        warn "许可状态异常："
        printf '%s\n' "$LIC_OUT"
        FAIL=$((FAIL + 1))
    fi
else
    warn "未找到 qlicense（QNX SDP 未安装？）"
fi

echo
echo "---- 实际编译探针（qcc -V 不校验许可，必须真编译）----"
if command -v qcc >/dev/null 2>&1; then
    TMPD=$(mktemp -d)
    printf 'int main(void){return 0;}\n' > "$TMPD/t.c"
    if qcc -V gcc_ntox86_64 -o "$TMPD/t" "$TMPD/t.c" >/dev/null 2>&1; then
        if command -v file >/dev/null 2>&1; then
            ok "交叉编译通过：$(file -b "$TMPD/t" | cut -d, -f1)"
        else
            ok "交叉编译通过"
        fi
    else
        no "交叉编译失败（多为许可问题，可运行 qlicense -listLicenseKeys 排查）"
    fi
    # C++ 前端：Linux host 为 q++，Windows host 为 QCC
    CXXBIN=$(command -v q++ 2>/dev/null || command -v QCC 2>/dev/null || true)
    if [ -n "$CXXBIN" ]; then
        printf 'int main(){return 0;}\n' > "$TMPD/t.cpp"
        if "$CXXBIN" -V gcc_ntox86_64 -o "$TMPD/tcpp" "$TMPD/t.cpp" >/dev/null 2>&1; then
            ok "C++ 交叉编译通过（$(basename "$CXXBIN")）"
        else
            no "C++ 交叉编译失败"
        fi
    fi
    rm -rf "$TMPD"
fi

echo
echo "---- QEMU 与虚拟化 ----"
if command -v qemu-system-x86_64 >/dev/null 2>&1; then
    ok "qemu-system-x86_64: $(command -v qemu-system-x86_64)"
else
    no "qemu-system-x86_64 未安装 -> sudo apt install -y qemu-system-x86"
fi
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ok "/dev/kvm 可读写（可用 -enable-kvm 硬件加速）"
else
    warn "/dev/kvm 不可读写 -> sudo usermod -aG kvm \$USER 后重新登录；否则只能 TCG 软件模拟"
fi

echo
echo "---- 交叉调试 ----"
if command -v ntox86_64-gdb >/dev/null 2>&1; then
    ok "ntox86_64-gdb: $(command -v ntox86_64-gdb)"
else
    warn "未找到 ntox86_64-gdb（随 QNX SDP 提供）"
fi

echo
if [ "$FAIL" -eq 0 ]; then
    green "========== 检测完成：环境就绪 =========="
else
    red "========== 检测完成：$FAIL 项缺失，见上方 MISS =========="
fi
exit "$FAIL"
