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

Write-Host '[build] Attempting optional kernel build (requires i686-elf toolchain)...'

$haveGcc = Get-Command i686-elf-gcc -ErrorAction SilentlyContinue
$haveLd  = Get-Command i686-elf-ld  -ErrorAction SilentlyContinue

if ($haveGcc -and $haveLd) {
    $kerDir = Join-Path $repoRoot 'kernel'
    $kerEntry = Join-Path $kerDir 'kernel_entry.asm'
    $kerC = Join-Path $kerDir 'kernel.c'
    $ldScript = Join-Path $kerDir 'linker.ld'

    $kerEntryObj = Join-Path $buildDir 'kernel_entry.o'
    $kerObj = Join-Path $buildDir 'kernel.o'
    $kerElf = Join-Path $buildDir 'kernel.elf'

    Write-Host '[build] Assembling kernel entry (NASM elf32)'
    nasm -f elf32 $kerEntry -o $kerEntryObj

    Write-Host '[build] Compiling kernel.c (i686-elf-gcc)'
    i686-elf-gcc -m32 -ffreestanding -fno-pic -fno-builtin -nostdlib -c $kerC -o $kerObj

    Write-Host '[build] Linking kernel.elf (i686-elf-ld)'
    i686-elf-ld -m elf_i386 -T $ldScript -o $kerElf $kerEntryObj $kerObj

    Write-Host "[build] Kernel built: $kerElf"
} else {
    Write-Host '[build] Skipping kernel build (i686-elf-gcc/ld not found). See PREREQS.md.'
}

Write-Host "[build] Done. Image created at: $imgPath"
Write-Host '[build] Next: run scripts/run.ps1 to boot in QEMU.'