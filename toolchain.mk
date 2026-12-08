# toolchain.mk - Cross-compiler auto-detection and configuration
# Include this in both root Makefile and user_prog/Makefile
#
# Detection priority:
# 1. Explicit CROSS_COMPILE environment variable
# 2. x86_64-elf-* in PATH (standard cross-compiler)
# 3. x86_64-linux-* in PATH (Linux cross-compiler)
# 4. Hardcoded fallback path (original location)

# Allow override via environment or command line.
# CROSS_COMPILE is a path prefix: $(CROSS_COMPILE)gcc must exist.
# Detection priority:
# 1. Explicit CROSS_COMPILE environment variable
# 2. x86_64-elf-gcc in PATH -> directory containing it
# 3. x86_64-linux-gcc in PATH -> directory containing it
# 4. Hardcoded fallback paths
# CROSS_COMPILE is the directory+filename prefix, e.g. /opt/cross/bin/x86_64-elf-.
# When no dedicated OS-development cross toolchain is found we leave this empty;
# the root Makefile then uses the host gcc/binutils, which is the documented
# default. Do not fall back to a random nolibc tree: its headers are incomplete
# for the kernel sources (several include <stdlib.h>).
CROSS_COMPILE ?= $(shell if [ -n "$$CROSS_COMPILE" ]; then echo "$$CROSS_COMPILE"; \
	elif command -v x86_64-elf-gcc >/dev/null 2>&1; then echo "$$(dirname $$(command -v x86_64-elf-gcc))/x86_64-elf-"; \
	elif command -v x86_64-linux-gcc >/dev/null 2>&1; then echo "$$(dirname $$(command -v x86_64-linux-gcc))/x86_64-linux-"; \
	elif [ -x "/opt/cross/x86_64-elf/bin/x86_64-elf-gcc" ]; then echo "/opt/cross/x86_64-elf/bin/x86_64-elf-"; \
	elif [ -x "$$HOME/cross/x86_64-elf/bin/x86_64-elf-gcc" ]; then echo "$$HOME/cross/x86_64-elf/bin/x86_64-elf-"; \
	elif [ -x "/usr/local/cross/x86_64-elf/bin/x86_64-elf-gcc" ]; then echo "/usr/local/cross/x86_64-elf/bin/x86_64-elf-"; \
	else echo ""; fi)

# Toolchain binaries
ifeq ($(CROSS_COMPILE),)
# No toolchain found - will error at build time
CC := x86_64-elf-gcc
LD := x86_64-elf-ld
OBJCOPY := x86_64-elf-objcopy
else
CC := $(CROSS_COMPILE)x86_64-elf-gcc
LD := $(CROSS_COMPILE)x86_64-elf-ld
OBJCOPY := $(CROSS_COMPILE)x86_64-elf-objcopy
endif

# Assembler (NASM) - try to find in PATH
AS := $(shell command -v nasm 2>/dev/null || echo "/usr/bin/nasm")

# QEMU - prefer a sibling qemu build tree, then PATH
QEMU ?= $(if $(wildcard $(CURDIR)/../qemu/build/qemu-system-x86_64),$(CURDIR)/../qemu/build/qemu-system-x86_64,$(shell command -v qemu-system-x86_64 2>/dev/null))

# Build flags
# Optimization level (override by setting DEBUG=1 when invoking make)
OPTIMIZE := -O2
DEBUG ?= 0
ifeq ($(DEBUG),1)
OPTIMIZE := -Og -g
KERNEL_CFLAGS += -DDEBUG_BUILD
endif

# Enable optional VMM debug prints at build time by setting VMM_DEBUG=1
VMM_DEBUG ?= 0
ifeq ($(VMM_DEBUG),1)
CFLAGS += -DVMM_DEBUG=1
endif

ifeq ($(MINIMAL),1)
CFLAGS += -DMINIMAL
endif

# Common C compiler flags for kernel
# -Werror is enabled to treat all warnings as errors; this is the cheapest
# way to catch real bugs early. Add -Wno-<warning> here only for specific,
# documented exceptions.
KERNEL_CFLAGS := -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib \
		 -mno-red-zone -mcmodel=kernel \
		 -Wall -Wextra -Werror $(OPTIMIZE) -fno-stack-protector -fno-omit-frame-pointer

# Common C compiler flags for user programs
USER_CFLAGS := -fno-builtin -ffreestanding -mcmodel=large -fPIE -c -I../libc

# Linker flags
# BUILD_DIR is normally set by the including Makefile after this file is
# included; default it here so the kernel map path is never expanded to "/".
BUILD_DIR ?= build
LDFLAGS_KERNEL := -n -T kernel/linker.ld -nostdlib -Map=$(BUILD_DIR)/kernel.map
# `-Ttext-segment` (rather than `-Ttext`) keeps the compiler's read-only
# .note.gnu.property section ahead of .text. With binutils >= 2.45 and no
# linker script, `-Ttext` places that note inside the .text LMA and the link
# fails with "section .note.gnu.property LMA overlaps section .text LMA".
LDFLAGS_USER := -nostdlib -e _start -Ttext-segment=0x400000

# Toolchain validation
define CHECK_TOOLCHAIN
	@echo "Checking toolchain..."
	@if [ -z "$(CROSS_COMPILE)" ]; then \
		echo "ERROR: No cross-compiler found!"; \
		echo "  Set CROSS_COMPILE env var or install x86_64-elf-gcc in PATH"; \
		echo "  Or install to /home/user/gcc-15.2.0-nolibc/x86_64-linux"; \
		exit 1; \
	fi
	@if [ ! -f "$(CC)" ]; then \
		echo "ERROR: Compiler not found at $(CC)"; \
		echo "  CROSS_COMPILE=$(CROSS_COMPILE)"; \
		exit 1; \
	fi
	@if [ ! -f "$(LD)" ]; then \
		echo "ERROR: Linker not found at $(LD)"; \
		exit 1; \
	fi
	@if ! command -v $(AS) >/dev/null 2>&1; then \
		echo "ERROR: NASM not found. Install with: sudo apt install nasm"; \
		exit 1; \
	fi
	@if ! command -v $(QEMU) >/dev/null 2>&1; then \
		echo "WARNING: QEMU not found. Install with: sudo apt install qemu-system-x86"; \
	fi
	@echo "Toolchain check passed!"
	@echo "  CC:    $(CC)"
	@echo "  LD:    $(LD)"
	@echo "  AS:    $(AS)"
	@echo "  QEMU:  $(QEMU)"
endef

# Print toolchain info
define PRINT_TOOLCHAIN
	@echo "NovaT_OS Build Configuration"
	@echo "============================"
	@echo "CROSS_COMPILE: $(CROSS_COMPILE)"
	@echo "CC:            $(CC)"
	@echo "LD:            $(LD)"
	@echo "OBJCOPY:       $(OBJCOPY)"
	@echo "AS:            $(AS)"
	@echo "QEMU:          $(QEMU)"
	@echo "KERNEL_CFLAGS: $(KERNEL_CFLAGS)"
	@echo "USER_CFLAGS:   $(USER_CFLAGS)"
	@echo ""
	@echo "Targets:"
	@echo "  make            - Build OS image"
	@echo "  make run        - Build and run in QEMU"
	@echo "  make run-serial - Run with serial output"
	@echo "  make debug      - Run with GDB debugging (port 1234)"
	@echo "  make clean      - Remove build artifacts"
	@echo "  make rebuild    - Clean and build"
	@echo "  make info       - Show this information"
	@echo "  make toolchain-check - Validate toolchain"
	@echo "  make user       - Build user programs"
endef

# Helper to get toolchain version
define TOOLCHAIN_VERSION
	@$(CC) --version | head -1
	@$(LD) --version | head -1
	@$(AS) --version | head -1
	@$(QEMU) --version | head -1
endef

# --- Rust Toolchain Detection ---
# Enable Rust drivers by setting USE_RUST_DRIVERS=1
# Requires: rustc, cargo, bindgen-cli

USE_RUST_DRIVERS ?= 0

ifeq ($(USE_RUST_DRIVERS),1)
RUSTC := $(shell command -v rustc 2>/dev/null || echo "")
CARGO := $(shell command -v cargo 2>/dev/null || echo "")
BINDGEN := $(shell command -v bindgen 2>/dev/null || echo "")

ifeq ($(RUSTC),)
$(warning WARNING: USE_RUST_DRIVERS=1 but rustc not found in PATH)
endif
ifeq ($(CARGO),)
$(warning WARNING: USE_RUST_DRIVERS=1 but cargo not found in PATH)
endif
ifeq ($(BINDGEN),)
$(warning WARNING: USE_RUST_DRIVERS=1 but bindgen not found in PATH)
endif

# Rust target and flags
RUST_TARGET := x86_64-novatos
RUST_CARGO_FLAGS := --target $(RUST_TARGET)

# Rust static library output
RUST_LIB := $(BUILD_DIR)/libnovatos_kernel.a

# Print Rust info
define PRINT_RUST
	@echo "Rust Driver Configuration"
	@echo "============================"
	@echo "USE_RUST_DRIVERS: $(USE_RUST_DRIVERS)"
	@echo "RUSTC:           $(RUSTC)"
	@echo "CARGO:           $(CARGO)"
	@echo "BINDGEN:         $(BINDGEN)"
	@echo "RUST_TARGET:     $(RUST_TARGET)"
	@echo ""
endef

# Rust target file
$(RUST_LIB): | $(BUILD_DIR)
	@echo "[RUST] Building Rust drivers..."
	@cd kernel && $(CARGO) build --target $(RUST_TARGET) --release
	@cp kernel/target/$(RUST_TARGET)/release/libnovatos_kernel.a $(BUILD_DIR)/
	@echo "[RUST] ✓ Rust library built"

# Rebuild Rust if sources change
$(RUST_LIB): kernel/src/**/*.rs kernel/Cargo.toml kernel/build.rs kernel/rust-toolchain.toml kernel/x86_64-novatos.json

# Clean Rust artifacts
.PHONY: rust-clean
rust-clean:
	@echo "[RUST-CLEAN] Removing Rust build artifacts..."
	@rm -rf kernel/target
	@rm -f $(BUILD_DIR)/libnovatos_kernel.a
	@echo "[RUST-CLEAN] Done"

.PHONY: rust rust-clean

rust: $(RUST_LIB)
	@echo "[RUST] Rust driver build complete"

# Append Rust lib to link step
RUST_LIBS := $(RUST_LIB)
else
RUST_LIBS :=
endif
