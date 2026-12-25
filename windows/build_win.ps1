# SPDX-License-Identifier: GPL-3.0-only
# Windows 原生单文件构建与发布脚本（PowerShell 5.1+）
[CmdletBinding()]
param(
        [ValidateSet("Release", "Debug")]
        [string]$Config = "Release",
        [switch]$Clean,
        [switch]$Package
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Push-Location $root
try {
        $makeArgs = @()
        if ($Config -eq "Debug") {
                $makeArgs += "DEBUG=1"
        }
        if ($Clean) {
                & mingw32-make clean
                if ($LASTEXITCODE -ne 0) {
                        throw "mingw32-make clean 失败"
                }
        }
        & mingw32-make @makeArgs
        if ($LASTEXITCODE -ne 0) {
                throw "mingw32-make 编译失败"
        }
        $exe = Get-Item -LiteralPath (Join-Path $root "lumigtk.exe")
        Write-Host ("编译完成: {0} ({1}, {2:N0} 字节)" -f `
                $exe.FullName, $Config, $exe.Length)

        if (-not $Package) {
                return
        }

        $distDir = Join-Path $root "dist\lumigtk"
        if (Test-Path -LiteralPath $distDir) {
                Remove-Item -LiteralPath $distDir -Recurse -Force
        }
        New-Item -ItemType Directory -Path $distDir -Force | Out-Null

        Copy-Item -LiteralPath $exe.FullName `
                -Destination (Join-Path $distDir "lumigtk.exe") -Force
        $licPath = Join-Path $root "..\LICENSE"
        if (-not (Test-Path -LiteralPath $licPath)) {
                $licPath = Join-Path $root "LICENSE"
        }
        Copy-Item -LiteralPath $licPath `
                -Destination (Join-Path $distDir "LICENSE") -Force
        Copy-Item -LiteralPath (Join-Path $root "README.md") `
                -Destination $distDir -Force

        Write-Host ("打包完成（单文件零外部 GUI DLL）: {0}" -f $distDir)
} finally {
        Pop-Location
}