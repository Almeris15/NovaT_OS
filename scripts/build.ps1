Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

Write-Host '[build] Starting 64-bit build...'

$repoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location $repoRoot

# Setup MSYS64 toolchain path
$msysBin = "C:\msys64\ucrt64\bin"
if (Test-Path $msysBin) {
    $env:PATH = "$msysBin;$env:PATH"
    Write-Host "[build] Added MSYS64 to PATH: $msysBin"
}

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

Write-Host '[build] Attempting 64-bit kernel build (requires x86_64-elf toolchain)...'

$haveGcc = Get-Command x86_64-elf-gcc -ErrorAction SilentlyContinue
$haveLd  = Get-Command x86_64-elf-ld  -ErrorAction SilentlyContinue

if (-not $haveGcc -or -not $haveLd) {
    Write-Host "[build] x86_64-elf toolchain not found in PATH" -ForegroundColor Yellow
    Write-Host "[build] Run: .\scripts\setup-toolchain.ps1" -ForegroundColor Yellow
    Write-Host "[build] Then retry: .\scripts\build.ps1" -ForegroundColor Yellow
    Write-Host ""
    Write-Host "[build] Bootloader completed. Kernel build skipped." -ForegroundColor Cyan
    exit 0
}

$kerDir = Join-Path $repoRoot 'kernel'
$kerEntry = Join-Path $kerDir 'kernel_entry.asm'
    $kerC = Join-Path $kerDir 'kernel.c'
    $consoleC = Join-Path $kerDir 'console.c'
    $framebufferC = Join-Path $kerDir 'framebuffer.c'
    $debugC = Join-Path $kerDir 'debug.c'
    $pagingC = Join-Path $kerDir 'paging.c'
    $timerC = Join-Path $kerDir 'timer.c'
    $heapC = Join-Path $kerDir 'heap.c'
    $keyboardC = Join-Path $kerDir 'keyboard.c'
    $taskC = Join-Path $kerDir 'task.c'
    $ipcC = Join-Path $kerDir 'ipc.c'
    $syncC = Join-Path $kerDir 'sync.c'
    $serialC = Join-Path $kerDir 'serial.c'
    $panicC = Join-Path $kerDir 'panic.c'
    $syscallC = Join-Path $kerDir 'syscall.c'
    $vmmC = Join-Path $kerDir 'vmm.c'
    $usermodeC = Join-Path $kerDir 'usermode.c'
    $stringC = Join-Path $kerDir 'string.c'
    $ipcC = Join-Path $kerDir 'ipc.c'
    $gdtC = Join-Path $kerDir 'gdt.c'
    $gdtAsm = Join-Path $kerDir 'gdt.asm'
    $idtC = Join-Path $kerDir 'idt.c'
    $idtAsm = Join-Path $kerDir 'idt.asm'
    $syscallAsm = Join-Path $kerDir 'syscall.asm'
    $shellC = Join-Path $kerDir 'shell.c'
    $blockC = Join-Path $kerDir 'block.c'
    $ataC = Join-Path $kerDir 'drivers/ata.c'
    $vfsC = Join-Path $kerDir 'fs/vfs.c'
    $btrfsC = Join-Path $kerDir 'fs/btrfs.c'
    $btrfsTreeC = Join-Path $kerDir 'fs/btrfs_tree.c'
    $elfC = Join-Path $kerDir 'elf.c'
    $libcC = Join-Path $kerDir 'libc.c'
    $ldScript = Join-Path $kerDir 'linker.ld'

    $kerEntryObj = Join-Path $buildDir 'kernel_entry.o'
    $kerObj = Join-Path $buildDir 'kernel.o'
    $consoleObj = Join-Path $buildDir 'console.o'
    $framebufferObj = Join-Path $buildDir 'framebuffer.o'
    $debugObj = Join-Path $buildDir 'debug.o'
    $pagingObj = Join-Path $buildDir 'paging.o'
    $timerObj = Join-Path $buildDir 'timer.o'
    $heapObj = Join-Path $buildDir 'heap.o'
    $keyboardObj = Join-Path $buildDir 'keyboard.o'
    $taskObj = Join-Path $buildDir 'task.o'
    $ipcObj = Join-Path $buildDir 'ipc.o'
    $syncObj = Join-Path $buildDir 'sync.o'
    $serialObj = Join-Path $buildDir 'serial.o'
    $panicObj = Join-Path $buildDir 'panic.o'
    $syscallCObj = Join-Path $buildDir 'syscall.o'
    $syscallAsmObj = Join-Path $buildDir 'syscall_asm.o'
    $vmmObj = Join-Path $buildDir 'vmm.o'
    $usermodeObj = Join-Path $buildDir 'usermode.o'
    $stringObj = Join-Path $buildDir 'string.o'
    $ipcObj = Join-Path $buildDir 'ipc.o'
    $gdtCObj = Join-Path $buildDir 'gdt.o'
    $gdtAsmObj = Join-Path $buildDir 'gdt_asm.o'
    $idtCObj = Join-Path $buildDir 'idt.o'
    $idtAsmObj = Join-Path $buildDir 'idt_asm.o'
    $shellObj = Join-Path $buildDir 'shell.o'
    $blockObj = Join-Path $buildDir 'block.o'
    $ataObj = Join-Path $buildDir 'ata.o'
    $vfsObj = Join-Path $buildDir 'vfs.o'
    $btrfsObj = Join-Path $buildDir 'btrfs.o'
    $btrfsTreeObj = Join-Path $buildDir 'btrfs_tree.o'
    $elfObj = Join-Path $buildDir 'elf.o'
    $libcObj = Join-Path $buildDir 'libc.o'
    $kerElf = Join-Path $buildDir 'kernel.elf'
    $kerBin = Join-Path $buildDir 'kernel.bin'

    Write-Host '[build] Assembling kernel entry (NASM elf64)'
    nasm -f elf64 $kerEntry -o $kerEntryObj

    Write-Host '[build] Assembling GDT assembly (NASM elf64)'
    nasm -f elf64 $gdtAsm -o $gdtAsmObj

    Write-Host '[build] Assembling IDT assembly (NASM elf64)'
    nasm -f elf64 $idtAsm -o $idtAsmObj

    Write-Host '[build] Assembling syscall assembly (NASM elf64)'
    nasm -f elf64 $syscallAsm -o $syscallAsmObj

    Write-Host '[build] Compiling kernel.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $kerC -o $kerObj

    Write-Host '[build] Compiling console.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $consoleC -o $consoleObj

    Write-Host '[build] Compiling framebuffer.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $framebufferC -o $framebufferObj

    Write-Host '[build] Compiling debug.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $debugC -o $debugObj

    Write-Host '[build] Compiling paging.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $pagingC -o $pagingObj

    Write-Host '[build] Compiling timer.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $timerC -o $timerObj

    Write-Host '[build] Compiling heap.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $heapC -o $heapObj

    Write-Host '[build] Compiling keyboard.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $keyboardC -o $keyboardObj

    Write-Host '[build] Compiling task.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $taskC -o $taskObj

    Write-Host '[build] Compiling ipc.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $ipcC -o $ipcObj

    Write-Host '[build] Compiling sync.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $syncC -o $syncObj

    Write-Host '[build] Compiling serial.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $serialC -o $serialObj

    Write-Host '[build] Compiling panic.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $panicC -o $panicObj

    Write-Host '[build] Compiling syscall.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $syscallC -o $syscallCObj

    Write-Host '[build] Compiling vmm.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $vmmC -o $vmmObj

    Write-Host '[build] Compiling usermode.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $usermodeC -o $usermodeObj

    Write-Host '[build] Compiling string.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $stringC -o $stringObj

    Write-Host '[build] Compiling shell.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -I $kerDir -c $shellC -o $shellObj

    Write-Host '[build] Compiling block.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $blockC -o $blockObj

    Write-Host '[build] Compiling drivers/ata.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $ataC -o $ataObj

    Write-Host '[build] Compiling fs/vfs.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $vfsC -o $vfsObj

    Write-Host '[build] Compiling fs/btrfs.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -I $kerDir -c $btrfsC -o $btrfsObj

    Write-Host '[build] Compiling fs/btrfs_tree.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -I $kerDir -c $btrfsTreeC -o $btrfsTreeObj

    Write-Host '[build] Compiling gdt.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $gdtC -o $gdtCObj

    Write-Host '[build] Compiling idt.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $idtC -o $idtCObj

    Write-Host '[build] Compiling elf.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -I $kerDir -c $elfC -o $elfObj

    Write-Host '[build] Compiling libc.c (x86_64-elf-gcc)'
    x86_64-elf-gcc -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib -mno-red-zone -mcmodel=kernel -c $libcC -o $libcObj

    Write-Host '[build] Linking kernel.elf (x86_64-elf-ld)'
    x86_64-elf-ld -n -T $ldScript -o $kerElf `
        $kerEntryObj $kerObj $consoleObj $framebufferObj $debugObj $pagingObj $timerObj $heapObj $keyboardObj $taskObj $ipcObj $syncObj `
        $serialObj $panicObj $syscallCObj $syscallAsmObj $vmmObj $usermodeObj $stringObj $gdtCObj $gdtAsmObj $idtCObj $idtAsmObj `
        $blockObj $ataObj $vfsObj $btrfsObj $btrfsTreeObj $shellObj $elfObj $libcObj

    Write-Host '[build] Converting kernel.elf to flat binary'
    x86_64-elf-objcopy -O binary $kerElf $kerBin

    Write-Host '[build] Writing kernel to disk image (sector 2+)'
    $kernel = [IO.File]::ReadAllBytes($kerBin)
    $img = [IO.File]::ReadAllBytes($imgPath)
    [Array]::Copy($kernel, 0, $img, 512, $kernel.Length)
    [IO.File]::WriteAllBytes($imgPath, $img)

Write-Host "[build] Kernel built: $kerElf" -ForegroundColor Green

Write-Host "[build] Done. Image created at: $imgPath" -ForegroundColor Green
Write-Host '[build] Next: run .\scripts\run.ps1 to boot in QEMU.' -ForegroundColor Cyan