# QEMU 启动 QNX (x86_64) 及 gdb 远程调试模板
# 说明：具体镜像文件名需根据你下载的 QNX QEMU BSP 调整。

param(
    [string]$Image = "qnx.img",          # QNX 启动磁盘/IFS 镜像
    [int]$MemoryMB = 2048,
    [int]$CpuCount = 4,
    [switch]$Debug                        # 开启 gdb 远程调试 (端口 1234)
)

# 优先使用默认安装路径，其次依赖 PATH
$qemu = $null
$qemuCandidates = @(
    'C:\Program Files\qemu\qemu-system-x86_64.exe',
    'qemu-system-x86_64'
)
foreach ($c in $qemuCandidates) {
    if (Test-Path $c) {
        $qemu = $c
        break
    }
}
if (-not $qemu -and (Get-Command 'qemu-system-x86_64' -ErrorAction SilentlyContinue)) {
    $qemu = 'qemu-system-x86_64'
}
if (-not $qemu) {
    Write-Host "[ERROR] 未找到 qemu-system-x86_64" -ForegroundColor Red
    exit 1
}

$args = @(
    "-m", $MemoryMB,
    "-smp", $CpuCount,
    "-hda", $Image,
    "-net", "nic",
    "-net", "user"
)

# 调试模式：-S 启动即暂停，-gdb tcp::1234 开放 gdb 端口
if ($Debug) {
    $args += @("-S", "-gdb", "tcp::1234")
    Write-Host "[DEBUG] QEMU 以调试模式启动，gdb 连接方式：" -ForegroundColor Cyan
    Write-Host "        (gdb) target remote :1234" -ForegroundColor Yellow
    Write-Host "        (gdb) 使用 QNX 交叉 gdb: ntox86_64-gdb ./your_binary" -ForegroundColor Yellow
}

Write-Host "启动 QEMU: $qemu $($args -join ' ')"
& $qemu @args
