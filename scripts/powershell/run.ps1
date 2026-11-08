Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $repoRoot

# Prefer 64-bit QEMU; only fall back to i386 if x86_64 is missing
$qemuCmd = $null
if (Get-Command qemu-system-x86_64 -ErrorAction SilentlyContinue) {
    $qemuCmd = 'qemu-system-x86_64'
} elseif (Get-Command qemu-system-i386 -ErrorAction SilentlyContinue) {
    $qemuCmd = 'qemu-system-i386'
    Write-Warning 'qemu-system-i386 selected; 64-bit features may be limited. Install qemu-system-x86_64 if long mode fails.'
} else {
    Write-Error 'QEMU (qemu-system-x86_64 or qemu-system-i386) is not installed or not in PATH. Install from https://www.qemu.org/ and retry.'
}

$imgPath = Join-Path $repoRoot 'build/os.img'
if (-not (Test-Path $imgPath)) {
    Write-Error "Image not found: $imgPath. Run scripts/build.ps1 first."
}

Write-Host "[run] Launching QEMU ($qemuCmd) with 64-bit CPU support..."
# Use the same IDE disk and boot settings as the Makefile launcher.
& $qemuCmd -cpu qemu64 -drive "if=ide,media=disk,format=raw,file=$imgPath" -boot c -m 128M