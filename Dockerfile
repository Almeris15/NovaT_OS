# NovaT_OS Dockerfile - Reproducible build environment
#
# Build the image:
#   docker build -t novatos-build .
#
# Build the OS image:
#   docker run --rm -v $(pwd):/src novatos-build make
#
# Build and test in QEMU (headless, foreground - recommended for Docker):
#   docker run --rm -v $(pwd):/src novatos-build make run-serial
#
# Bounded smoke test (exits 0 when the [shell] ready marker is seen):
#   docker run --rm -v $(pwd):/src novatos-build make smoke-test
#
# UEFI image + test:
#   docker run --rm -v $(pwd):/src novatos-build make uefi-image
#   docker run --rm -v $(pwd):/src novatos-build make uefi-smoke-test OVMF=/usr/share/qemu/OVMF.fd

# Pin the base image by digest so release builds do not silently drift.
# Update the digest deliberately and regenerate toolchain.lock.
FROM ubuntu:26.04@sha256:d66b366dac61b575bee2aef07e9c26e8070096fbe84a3d4d3eb0da069b5d76db

# Prevent interactive prompts during package install
ENV DEBIAN_FRONTEND=noninteractive

# Install build dependencies
#   build-essential  - gcc, make, libc headers (host tools for UEFI loader build)
#   binutils         - host binutils (symlinked to x86_64-elf-*)
#   nasm             - assembler for kernel/bootloader asm
#   qemu-system-x86  - QEMU emulator (provides qemu-system-x86_64)
#   qemu-utils       - disk image utilities
#   git, wget        - source fetching
#   ca-certificates  - HTTPS for wget
#   python3          - UEFI image helper scripts (create-uefi-image.py, etc.)
#   parted           - UEFI disk image partitioning (uefi-img target)
#   dosfstools       - mkfs.fat for UEFI ESP partition (uefi-img target)
#   procps           - ps command used by smoke-test.sh
#   xorriso          - ISO image creation (make iso)
#   ovmf             - UEFI firmware for uefi-smoke-test
#   sbsigntool       - sbsign/sbverify for the Secure Boot gate (T0)
#   python3-virt-firmware - virt-fw-vars OVMF variable enrollment (T0)
#   openssl          - PK/KEK/db key generation for the Secure Boot gate (T0)
#   swtpm            - software TPM backend for the T1 TPM driver gate
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    binutils \
    nasm \
    qemu-system-x86 \
    qemu-utils \
    ovmf \
    git \
    wget \
    ca-certificates \
    python3 \
    parted \
    dosfstools \
    procps \
    xorriso \
    sbsigntool \
    python3-virt-firmware \
    openssl \
    swtpm \
    && rm -rf /var/lib/apt/lists/*

# NovaT_OS builds with -ffreestanding -nostdlib, so the host gcc/binutils
# work directly as a bare-metal cross toolchain. No x86_64-elf-* symlinks
# are needed; toolchain.mk falls back to host gcc when no cross-compiler is
# found in PATH.

# Verify toolchain is functional
RUN gcc --version && \
    ld --version && \
    nasm --version && \
    qemu-system-x86_64 --version && \
    python3 --version

# Set working directory (mount your repo here with -v)
WORKDIR /src

# Default command: build the OS image
CMD ["make"]
