# QNX 移植环境检测脚本
# 用途：检查本机是否具备「克隆/编译 bthread 到 QNX」所需的工具链，并给出缺失项安装提示。
# 用法：在 PowerShell 中执行  .\scripts\check_env.ps1

$ErrorActionPreference = 'SilentlyContinue'

function Test-Command($name) {
    return $null -ne (Get-Command $name -ErrorAction SilentlyContinue)
}

Write-Host "========== QNX 移植环境检测 ==========" -ForegroundColor Cyan

# ---- 基础构建工具 ----
$items = @(
    @{ Name = 'git';   Hint = '安装 Git for Windows: https://git-scm.com/' },
    @{ Name = 'cmake'; Hint = '安装 CMake(>=3.15): https://cmake.org/download/' }
)
foreach ($it in $items) {
    if (Test-Command $it.Name) {
        Write-Host ("[OK]   {0}" -f $it.Name) -ForegroundColor Green
    } else {
        Write-Host ("[MISS] {0}  ->  {1}" -f $it.Name, $it.Hint) -ForegroundColor Red
    }
}

# ---- QNX SDP 工具链 ----
Write-Host ""
Write-Host "---- QNX SDP 工具链 ----" -ForegroundColor Cyan
$qnxHost = $env:QNX_HOST
$qnxTarget = $env:QNX_TARGET
$qnxConfig = $env:QNX_CONFIGURATION

if ([string]::IsNullOrEmpty($qnxHost)) {
    Write-Host "[MISS] QNX_HOST 环境变量未设置" -ForegroundColor Red
    Write-Host "       -> 需安装 QNX SDP 8.0 (免费非商业许可，需 myQNX 账号)，见 https://blackberry.qnx.com/" -ForegroundColor Yellow
} else {
    Write-Host ("[OK]   QNX_HOST = {0}" -f $qnxHost) -ForegroundColor Green
}
if ([string]::IsNullOrEmpty($qnxTarget)) {
    Write-Host "[MISS] QNX_TARGET 环境变量未设置" -ForegroundColor Red
} else {
    Write-Host ("[OK]   QNX_TARGET = {0}" -f $qnxTarget) -ForegroundColor Green
}

# 配置目录：本机实际放在 C:\QNX\config（内含 license\licenses），未设置时自动探测
if ([string]::IsNullOrEmpty($qnxConfig)) {
    if (Test-Path 'C:\QNX\config\license\licenses') {
        $qnxConfig = 'C:\QNX\config'
        $env:QNX_CONFIGURATION = $qnxConfig
    } elseif (Test-Path (Join-Path $env:USERPROFILE '.qnx\license\licenses')) {
        $qnxConfig = Join-Path $env:USERPROFILE '.qnx'
        $env:QNX_CONFIGURATION = $qnxConfig
    }
}
if ([string]::IsNullOrEmpty($qnxConfig)) {
    Write-Host "[MISS] 未找到 QNX 配置目录（需包含 license\licenses）" -ForegroundColor Red
} else {
    Write-Host ("[OK]   QNX_CONFIGURATION = {0}" -f $qnxConfig) -ForegroundColor Green
    # QNX 8.0 若不声明 EXCLUSIVE，qcc 会忽略该目录，表现为 license check failed
    if ([string]::IsNullOrEmpty($env:QNX_CONFIGURATION_EXCLUSIVE)) {
        $env:QNX_CONFIGURATION_EXCLUSIVE = $qnxConfig
        Write-Host ("[INFO] 本次检测临时设置 QNX_CONFIGURATION_EXCLUSIVE = {0}" -f $qnxConfig) -ForegroundColor Yellow
    } else {
        Write-Host ("[OK]   QNX_CONFIGURATION_EXCLUSIVE = {0}" -f $env:QNX_CONFIGURATION_EXCLUSIVE) -ForegroundColor Green
    }
}

if (Test-Command 'qcc') {
    Write-Host "[OK]   qcc (C 编译器)" -ForegroundColor Green
} else {
    Write-Host "[MISS] qcc 不在 PATH 中（QNX SDP 安装后其 host/usr/bin 需加入 PATH）" -ForegroundColor Red
}
if (Test-Command 'QCC') {
    Write-Host "[OK]   QCC (C++ 编译器)" -ForegroundColor Green
} else {
    Write-Host "[MISS] QCC 不在 PATH 中（注意：Linux 主机区分大小写，C++ 前端是大写 QCC）" -ForegroundColor Red
}

# ---- QNX 许可证 ----
Write-Host ""
Write-Host "---- QNX 许可证 ----" -ForegroundColor Cyan
if ([string]::IsNullOrEmpty($qnxHost)) {
    Write-Host "[SKIP] QNX_HOST 未设置，跳过许可证查询" -ForegroundColor Yellow
} else {
    $qlicense = Join-Path $qnxHost 'usr\bin\qlicense.exe'
    if (Test-Path $qlicense) {
        $licOut = (& $qlicense -listLicenseKeys 2>&1 | Out-String)
        $licLine = ($licOut -split "`r?`n" | Where-Object { $_ -match 'Activated' } | Select-Object -First 1)
        if (-not [string]::IsNullOrEmpty($licLine)) {
            Write-Host ("[OK]   {0}" -f $licLine.Trim()) -ForegroundColor Green
        } elseif ($licOut -match 'Missing license file') {
            Write-Host "[MISS] 找不到许可文件：确认 QNX_CONFIGURATION / QNX_CONFIGURATION_EXCLUSIVE 指向含 license\licenses 的目录" -ForegroundColor Red
        } else {
            Write-Host "[WARN] 许可证状态异常：" -ForegroundColor Yellow
            Write-Host $licOut.Trim()
        }
    } else {
        Write-Host "[SKIP] 未找到 qlicense.exe" -ForegroundColor Yellow
    }
}

# ---- QEMU ----
Write-Host ""
Write-Host "---- QEMU (模拟硬件) ----" -ForegroundColor Cyan
if ((Test-Path 'C:\Program Files\qemu\qemu-system-x86_64.exe') -or (Test-Command 'qemu-system-x86_64')) {
    Write-Host "[OK]   qemu-system-x86_64" -ForegroundColor Green
} else {
    Write-Host "[MISS] qemu-system-x86_64 未安装" -ForegroundColor Red
    Write-Host "       -> Windows: https://qemu.weilnetz.de/w64/ 或 winget install qemu" -ForegroundColor Yellow
    Write-Host "       -> Linux:   sudo apt install qemu-system-x86" -ForegroundColor Yellow
}

# ---- QNX 交叉 gdb ----
Write-Host ""
Write-Host "---- 交叉调试 ----" -ForegroundColor Cyan
$gdbFound = $false
foreach ($g in @('ntox86_64-gdb','gdb')) {
    if (Test-Command $g) {
        Write-Host ("[OK]   {0}" -f $g) -ForegroundColor Green
        $gdbFound = $true
        break
    }
}
if (-not $gdbFound) {
    Write-Host "[MISS] 未找到 QNX 交叉 gdb（随 QNX SDP 提供，名为 ntox86_64-gdb 或 x86_64-unknown-nto-gdb）" -ForegroundColor Yellow
}

Write-Host ""
Write-Host "========== 检测完成 ==========" -ForegroundColor Cyan
Write-Host "下一步："
Write-Host "  1) 确认 qnxsdp-env.bat 中 QNX_CONFIGURATION(_EXCLUSIVE) 指向 C:\QNX\config"
Write-Host "  2) 准备 QNX x86_64 启动镜像（QNX 官方 QEMU BSP 或预构建镜像）"
Write-Host "  3) 构建目录放在纯 ASCII 路径（如 d:\task\brpc\build），进入 Phase 1 汇编验证"
