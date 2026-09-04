# NovaT_OS Dockerfile - Reproducible build environment
# Usage: docker build -t novatos-build .
#        docker run --rm -v $(pwd):/src novatos-build make

FROM ubuntu:24.04

# Prevent interactive prompts
ENV DEBIAN_FRONTEND=noninteractive

# Install build dependencies
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    nasm \
    qemu-system-x86 \
    qemu-utils \
    git \
    wget \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

# Build and install cross-compiler (x86_64-elf-gcc)
# Using GCC 14.x with newlib
ENV CROSS_PREFIX=/opt/cross
ENV TARGET=x86_64-elf
ENV PATH="${CROSS_PREFIX}/bin:${PATH}"

RUN mkdir -p /tmp/toolchain && cd /tmp/toolchain && \
    wget -q https://ftp.gnu.org/gnu/binutils/binutils-2.42.tar.gz && \
    tar xf binutils-2.42.tar.gz && \
    mkdir build-binutils && cd build-binutils && \
    ../binutils-2.42/configure --target=${TARGET} --prefix=${CROSS_PREFIX} --with-sysroot --disable-nls --disable-werror && \
    make -j$(nproc) && make install && \
    cd /tmp/toolchain && \
    wget -q https://ftp.gnu.org/gnu/gcc/gcc-15.3.0/gcc-15.3.0.tar.gz && \
    tar xf gcc-14.2.0.tar.gz && \
    cd gcc-14.2.0 && \
    ./contrib/download_prerequisites && \
    cd .. && \
    mkdir build-gcc && cd build-gcc && \
    ../gcc-14.2.0/configure --target=${TARGET} --prefix=${CROSS_PREFIX} --disable-nls --enable-languages=c --without-headers --with-newlib && \
    make -j$(nproc) all-gcc && make -j$(nproc) all-target-libgcc && \
    make install-gcc && make install-target-libgcc && \
    rm -rf /tmp/toolchain

# Verify toolchain
RUN ${TARGET}-gcc --version && \
    ${TARGET}-ld --version && \
    nasm --version && \
    qemu-system-x86_64 --version

# Set working directory
WORKDIR /src

# Default command
CMD ["make"]