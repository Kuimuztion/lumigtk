# SPDX-License-Identifier: GPL-3.0-only
# LumiGTK Windows 可选依赖轻量安装引导脚本 (yt-dlp + ffmpeg)
param(
    [switch]$NoPause
)

$ErrorActionPreference = 'Continue'
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

function Test-ToolAvailable {
    param([string]$Name)
    if (Get-Command $Name -ErrorAction SilentlyContinue) {
        return $true
    }
    $wgLink = Join-Path $env:LOCALAPPDATA "Microsoft\WinGet\Links\$Name.exe"
    return (Test-Path $wgLink)
}

Write-Host '==================================================' -ForegroundColor Cyan
Write-Host '  LumiGTK 在线导入与音频体积优化依赖安装向导' -ForegroundColor Cyan
Write-Host '==================================================' -ForegroundColor Cyan
Write-Host ''

$hasYtdlp  = Test-ToolAvailable 'yt-dlp'
$hasFfmpeg = Test-ToolAvailable 'ffmpeg'

if ($hasYtdlp -and $hasFfmpeg) {
    Write-Host '[已就绪] 检测到系统已安装 yt-dlp 与 ffmpeg，无需重复安装。' -ForegroundColor Green
    if (-not $NoPause) {
        Write-Host ''
        Read-Host '按 Enter 键关闭窗口'
    }
    exit 0
}

$winget = Get-Command 'winget' -ErrorAction SilentlyContinue
if (-not $winget) {
    Write-Host '[提示] 当前系统未检测到 winget（应用安装程序）。' -ForegroundColor Yellow
    Write-Host '请手动安装以下工具并确保加入系统 PATH：'
    if (-not $hasYtdlp) {
        Write-Host '  - yt-dlp : https://github.com/yt-dlp/yt-dlp/releases'
    }
    if (-not $hasFfmpeg) {
        Write-Host '  - ffmpeg : https://www.gyan.dev/ffmpeg/builds/'
    }
    if (-not $NoPause) {
        Write-Host ''
        Read-Host '按 Enter 键关闭窗口'
    }
    exit 1
}

$allOk = $true

if (-not $hasYtdlp) {
    Write-Host '[1/2] 正在通过 winget 安装 yt-dlp ...' -ForegroundColor Yellow
    & winget install --id yt-dlp.yt-dlp -e --accept-package-agreements --accept-source-agreements
    if ($LASTEXITCODE -ne 0) {
        Write-Host '[警告] yt-dlp 安装未能自动完成，可稍后重试。' -ForegroundColor Red
        $allOk = $false
    } else {
        Write-Host '[完成] yt-dlp 安装成功。' -ForegroundColor Green
    }
} else {
    Write-Host '[跳过] yt-dlp 已安装。' -ForegroundColor Green
}

if (-not $hasFfmpeg) {
    Write-Host '[2/2] 正在通过 winget 安装 ffmpeg (Essentials 精简版) ...' -ForegroundColor Yellow
    & winget install --id Gyan.FFmpeg.Essentials -e --accept-package-agreements --accept-source-agreements
    if ($LASTEXITCODE -ne 0) {
        Write-Host '[警告] ffmpeg 安装未能自动完成，可稍后重试。' -ForegroundColor Red
        $allOk = $false
    } else {
        Write-Host '[完成] ffmpeg 安装成功。' -ForegroundColor Green
    }
} else {
    Write-Host '[跳过] ffmpeg 已安装。' -ForegroundColor Green
}

Write-Host ''
if ($allOk) {
    Write-Host '全部依赖已就绪！若 LumiGTK 已在运行，请重启软件以加载新的系统 PATH。' -ForegroundColor Green
} else {
    Write-Host '部分依赖安装未完成，请检查网络连接后再次运行安装目录中的 install_deps.ps1。' -ForegroundColor Yellow
}

if (-not $NoPause) {
    Write-Host ''
    Read-Host '按 Enter 键关闭窗口'
}
exit $(if ($allOk) { 0 } else { 1 })
