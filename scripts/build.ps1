Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

Write-Host '[build] Starting build...'

$repoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $repoRoot

if (-not (Get-Command nasm -ErrorAction SilentlyContinue)) {
    Write-Error 'NASM is not installed or not in PATH. Install from https://www.nasm.us/ and retry.'
}

$buildDir = Join-Path $repoRoot 'build'
New-Item -ItemType Directory -Path $buildDir -Force | Out-Null

$bootAsm = Join-Path $repoRoot 'bootloader/boot.asm'
$bootBin = Join-Path $buildDir 'boot.bin'
$imgPath = Join-Path $buildDir 'os.img'

Write-Host '[build] Assembling bootloader (boot.asm -> boot.bin)'
nasm -f bin $bootAsm -o $bootBin

Write-Host '[build] Creating 1.44MB floppy image (os.img)'
$size = 1474560 # 1.44MB
$bytes = New-Object byte[] $size
[IO.File]::WriteAllBytes($imgPath, $bytes)

Write-Host '[build] Writing boot sector into os.img'
$boot = [IO.File]::ReadAllBytes($bootBin)
$img = [IO.File]::ReadAllBytes($imgPath)
[Array]::Copy($boot, 0, $img, 0, [Math]::Min(512, $boot.Length))
[IO.File]::WriteAllBytes($imgPath, $img)

Write-Host "[build] Done. Image created at: $imgPath"
Write-Host '[build] Next: run scripts/run.ps1 to boot in QEMU.'