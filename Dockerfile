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

# Pin the base image by digest AND the apt archive to a dated Ubuntu snapshot
# so release builds do not silently drift. Update both deliberately, rebuild
# without cache, and regenerate toolchain.lock in the same change.
#
# The snapshot timestamp is written into the image at /etc/novatos/apt-snapshot
# and into toolchain.lock by scripts/shell/tool-versions.sh.
FROM ubuntu:26.04@sha256:d66b366dac61b575bee2aef07e9c26e8070096fbe84a3d4d3eb0da069b5d76db

ARG UBUNTU_SNAPSHOT=20261206T152000Z
ARG UBUNTU_CODENAME=resolute

# Prevent interactive prompts during package install
ENV DEBIAN_FRONTEND=noninteractive

# The minimal base image ships no CA bundle, but the snapshot service is HTTPS.
# Bootstrap ca-certificates at a fixed version from the base image's release
# pocket over HTTP. Re-validate that version when the base digest changes;
# everything else below comes from the pinned snapshot.
RUN set -eux; \
    apt-get update; \
    apt-get install -y --no-install-recommends ca-certificates=20260223; \
    rm -rf /var/lib/apt/lists/*

# Install build dependencies from the pinned snapshot.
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
RUN set -eux; \
    case "$UBUNTU_SNAPSHOT" in \
        [0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]T[0-9][0-9][0-9][0-9][0-9][0-9]Z) ;; \
        *) echo "UBUNTU_SNAPSHOT must look like YYYYMMDDTHHMMSSZ" >&2; exit 1 ;; \
    esac; \
    mkdir -p /etc/novatos; \
    printf '%s\n' "$UBUNTU_SNAPSHOT" > /etc/novatos/apt-snapshot; \
    rm -f /etc/apt/sources.list /etc/apt/sources.list.d/*; \
    printf 'deb https://snapshot.ubuntu.com/ubuntu/%s %s main restricted universe multiverse\ndeb https://snapshot.ubuntu.com/ubuntu/%s %s-updates main restricted universe multiverse\ndeb https://snapshot.ubuntu.com/ubuntu/%s %s-security main restricted universe multiverse\n' \
        "$UBUNTU_SNAPSHOT" "$UBUNTU_CODENAME" \
        "$UBUNTU_SNAPSHOT" "$UBUNTU_CODENAME" \
        "$UBUNTU_SNAPSHOT" "$UBUNTU_CODENAME" \
        > /etc/apt/sources.list; \
    apt-get update; \
    apt-get install -y --no-install-recommends \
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
    ; \
    rm -rf /var/lib/apt/lists/*

# NovaT_OS builds with -ffreestanding -nostdlib, so the host gcc/binutils
# work directly as a bare-metal cross toolchain. No x86_64-elf-* symlinks
# are needed; toolchain.mk falls back to host gcc when no cross-compiler is
# found in PATH.

# Verify toolchain is functional and the snapshot pin is present
RUN test -s /etc/novatos/apt-snapshot && \
    gcc --version && \
    ld --version && \
    nasm --version && \
    qemu-system-x86_64 --version && \
    python3 --version

# Set working directory (mount your repo here with -v)
WORKDIR /src

# Default command: build the OS image
CMD ["make"]
