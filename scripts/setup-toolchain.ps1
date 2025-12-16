# Setup x86_64-elf toolchain for NovaT OS build
# Requires MSYS2 to be installed at C:\msys64

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$msysRoot = "C:\msys64"
$ucrtBin = "$msysRoot\ucrt64\bin"

Write-Host "=== NovaT OS Toolchain Setup ===" -ForegroundColor Cyan

# Check if MSYS2 is installed
if (-not (Test-Path $msysRoot)) {
    Write-Host "MSYS2 not found at $msysRoot" -ForegroundColor Red
    Write-Host "Please install MSYS2 from https://www.msys2.org/" -ForegroundColor Yellow
    exit 1
}

Write-Host "✓ MSYS2 found at $msysRoot" -ForegroundColor Green

# Check if x86_64-elf-gcc is already installed
$elfGcc = "$ucrtBin\x86_64-elf-gcc.exe"
if (Test-Path $elfGcc) {
    Write-Host "✓ x86_64-elf-gcc already installed" -ForegroundColor Green
    & $elfGcc --version | Select-Object -First 1
    exit 0
}

Write-Host "x86_64-elf-gcc not found. Installing..." -ForegroundColor Yellow

# Create build script for MSYS2
$buildScript = @'
#!/bin/bash
set -e

echo "[toolchain] Setting up build environment..."

pacman -Sy --noconfirm wget tar gzip diffutils make

cd /tmp
mkdir -p nocovim-build
cd nocovim-build

# Download and build binutils
echo "[toolchain] Building binutils-2.41..."
wget -q https://ftp.gnu.org/gnu/binutils/binutils-2.41.tar.xz 2>/dev/null || {
    echo "Failed to download binutils"
    exit 1
}
tar xf binutils-2.41.tar.xz
cd binutils-2.41
./configure --target=x86_64-elf --prefix=/usr/local --disable-nls --disable-werror --disable-sframe > /dev/null 2>&1
make -j$(nproc) > /dev/null 2>&1
make install > /dev/null 2>&1
cd ..
echo "[toolchain] ✓ binutils installed"

# Download and build GCC
echo "[toolchain] Building gcc-13.2.0..."
wget -q https://ftp.gnu.org/gnu/gcc/gcc-13.2.0/gcc-13.2.0.tar.xz 2>/dev/null || {
    echo "Failed to download GCC"
    exit 1
}
tar xf gcc-13.2.0.tar.xz
cd gcc-13.2.0
./configure --target=x86_64-elf --prefix=/usr/local --disable-nls --enable-languages=c --without-headers > /dev/null 2>&1
make -j$(nproc) all-gcc > /dev/null 2>&1
make install-gcc > /dev/null 2>&1
cd ..
echo "[toolchain] ✓ GCC installed"

echo "[toolchain] Setup complete!"
'@

$scriptPath = "$env:TEMP\setup-elf-toolchain.sh"
$buildScript | Out-File -FilePath $scriptPath -Encoding UTF8 -Force

Write-Host "Running MSYS2 build (this may take 10-15 minutes)..." -ForegroundColor Yellow

# Run the build script in MSYS2 UCRT64
$msysExe = "$msysRoot\ucrt64.exe"
if (Test-Path $msysExe) {
    & $msysExe -defterm -here -no-start -c "bash $scriptPath"
} else {
    Write-Host "Error: Could not find MSYS2 executable" -ForegroundColor Red
    exit 1
}

# Verify installation
if (Test-Path $elfGcc) {
    Write-Host "✓ Toolchain installation complete!" -ForegroundColor Green
    & $elfGcc --version | Select-Object -First 1
} else {
    Write-Host "✗ Installation failed" -ForegroundColor Red
    exit 1
}

Write-Host ""
Write-Host "You can now run: .\scripts\build.ps1" -ForegroundColor Cyan
