Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $repoRoot

if (-not (Get-Command qemu-system-i386 -ErrorAction SilentlyContinue)) {
    Write-Error 'QEMU (qemu-system-i386) is not installed or not in PATH. Install from https://www.qemu.org/ and retry.'
}

$imgPath = Join-Path $repoRoot 'build/os.img'
if (-not (Test-Path $imgPath)) {
    Write-Error "Image not found: $imgPath. Run scripts/build.ps1 first."
}

Write-Host '[run] Launching QEMU...'
qemu-system-i386 -drive format=raw,file=$imgPath