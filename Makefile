# NovaT_OS Makefile
# Cross-compiler toolchain configuration
CROSS_COMPILE := /home/user/gcc-15.2.0-nolibc/x86_64-linux
CC := $(CROSS_COMPILE)/bin/x86_64-linux-gcc
LD := $(CROSS_COMPILE)/bin/x86_64-linux-ld
OBJCOPY := $(CROSS_COMPILE)/bin/x86_64-linux-objcopy
AS := /usr/bin/nasm

# Directories
BUILD_DIR := build
BUILD_LOG_DIR := $(BUILD_DIR)/log
KERNEL_DIR := kernel
BOOT_DIR := bootloader
SCRIPTS_SH_DIR := scripts/shell
SCRIPTS_PS_DIR := scripts/powershell
DRIVERS_DIR := $(KERNEL_DIR)/drivers
FS_DIR := $(KERNEL_DIR)/fs

# Output files
BOOT_BIN := $(BUILD_DIR)/boot.bin
KERNEL_ELF := $(BUILD_DIR)/kernel.elf
KERNEL_BIN := $(BUILD_DIR)/kernel.bin
OS_IMG := $(BUILD_DIR)/os.img

# Compiler flags
# Optimization level (override by setting DEBUG=1 when invoking make)
OPTIMIZE := -O2
DEBUG ?= 0
ifeq ($(DEBUG),1)
OPTIMIZE := -Og -g
endif

CFLAGS := -m64 -ffreestanding -fno-pic -fno-builtin -nostdlib \
		  -mno-red-zone -mcmodel=kernel -I$(KERNEL_DIR) \
		  -Wall -Wextra $(OPTIMIZE) -fno-stack-protector -fno-omit-frame-pointer

# Enable optional VMM debug prints at build time by setting VMM_DEBUG=1
VMM_DEBUG ?= 0
ifeq ($(VMM_DEBUG),1)
CFLAGS += -DVMM_DEBUG=1
endif

ifeq ($(MINIMAL),1)
CFLAGS += -DMINIMAL
endif

LDFLAGS := -n -T $(KERNEL_DIR)/linker.ld -nostdlib -Map=$(BUILD_DIR)/kernel.map

# Assembly files (NASM)
# Allow a minimal build for faster iteration: set `MINIMAL=1` when invoking make
MINIMAL ?= 0
EXTRA_MINIMAL_SOURCES ?=
ifeq ($(MINIMAL),1)
ASM_SOURCES := kernel_entry.asm gdt.asm idt.asm
else
ASM_SOURCES := kernel_entry.asm gdt.asm idt.asm syscall.asm
endif
ASM_OBJECTS := $(patsubst %.asm,$(BUILD_DIR)/%_asm.o,$(ASM_SOURCES))

# C source files
ifeq ($(MINIMAL),1)
# Minimal kernel sources: essential entry, basic drivers and core subsystems
C_SOURCES := kernel.c console.c serial.c panic.c gdt.c idt.c paging.c pic.c tss.c \
			 task.c timer.c debug.c heap.c string.c vmm.c keyboard.c minimal_shell.c $(EXTRA_MINIMAL_SOURCES)
else
C_SOURCES := kernel.c console.c framebuffer.c debug.c paging.c timer.c heap.c keyboard.c task.c \
			 ipc.c sync.c serial.c panic.c syscall.c vmm.c usermode.c tss.c pic.c \
			 string.c gdt.c idt.c block.c elf.c shell.c crypto.c cow.c signal.c pipe.c \
			 drivers/ata.c fs/vfs.c fs/btrfs.c fs/btrfs_tree.c fs/devfs.c
endif

C_OBJECTS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(C_SOURCES)))

# All object files
ALL_OBJECTS := $(ASM_OBJECTS) $(C_OBJECTS)

# QEMU configuration
QEMU ?= $(if $(wildcard $(CURDIR)/../qemu/build/qemu-system-x86_64),$(CURDIR)/../qemu/build/qemu-system-x86_64,/usr/bin/qemu-system-x86_64)
QEMU_FLAGS := -cpu qemu64 -drive if=ide,media=disk,format=raw,file=$(OS_IMG) -boot c -m 128M
QEMU_FLAGS_NODISPLAY := $(QEMU_FLAGS) -nographic

# Default target
.PHONY: all
all: $(OS_IMG)

# Create build directory
$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)
	@mkdir -p $(BUILD_LOG_DIR)

# Assemble bootloader
$(BOOT_BIN): $(BOOT_DIR)/boot.asm $(KERNEL_BIN) | $(BUILD_DIR)
	@kernel_bytes=$$(wc -c < $(KERNEL_BIN)); \
	 kernel_sectors=$$(((kernel_bytes + 511) / 512)); \
	 echo "[AS] Assembling bootloader: $< ($$kernel_sectors kernel sectors)"; \
	 $(AS) -f bin -DKERNEL_SECTORS=$$kernel_sectors $< -o $@
	@echo "[AS] ✓ Bootloader assembled successfully"

# Create disk image
$(OS_IMG): $(BOOT_BIN) $(KERNEL_BIN)
	@echo "[IMG] Creating disk image: $@"
	@dd if=/dev/zero of=$@ bs=512 count=2880 status=none
	@dd if=$(BOOT_BIN) of=$@ conv=notrunc status=none bs=512 count=1
	@dd if=$(BOOT_BIN) of=$@ conv=notrunc status=none bs=512 skip=1 seek=1
	@dd if=$(KERNEL_BIN) of=$@ bs=512 seek=10 conv=notrunc status=none
	@echo "[IMG] ✓ OS image created successfully"
	@echo "======================================"
	@echo "✓ BUILD SUCCESSFUL - NovaT_OS is ready!"
	@echo "======================================"
	@echo "Run 'make run' to launch in QEMU"

# Convert kernel ELF to binary
$(KERNEL_BIN): $(KERNEL_ELF)
	@echo "[OBJCOPY] Converting kernel to binary: $@"
	@$(OBJCOPY) -O binary $< $@
	@echo "[OBJCOPY] ✓ Kernel binary created successfully"

# Link kernel
$(KERNEL_ELF): $(ALL_OBJECTS)
	@echo "[LD] Linking kernel: $@"
	@$(LD) $(LDFLAGS) -o $@ $^
	@echo "[LD] ✓ Kernel linked successfully"

# Compile assembly files (kernel)
$(BUILD_DIR)/%_asm.o: $(KERNEL_DIR)/%.asm | $(BUILD_DIR)
	@echo "[AS] Assembling: $<"
	@$(AS) -f elf64 $< -o $@

# Compile C files
$(BUILD_DIR)/%.o: $(KERNEL_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@
	@echo "[CC] ✓ Compiled successfully"

$(BUILD_DIR)/%.o: $(DRIVERS_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(FS_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

# Run in QEMU
.PHONY: run
run: $(OS_IMG)
	@echo "[RUN] Delegating to $(SCRIPTS_SH_DIR)/run.sh"
	@QEMU=$(QEMU) bash $(SCRIPTS_SH_DIR)/run.sh

# Run in QEMU with serial output
.PHONY: run-serial
run-serial: $(OS_IMG)
	@echo "[RUN-SERIAL] Delegating to $(SCRIPTS_SH_DIR)/run-serial.sh"
	@mkdir -p $(BUILD_DIR)
	@QEMU=$(QEMU) QEMU_FLAGS='$(QEMU_FLAGS)' bash $(SCRIPTS_SH_DIR)/run-serial.sh

.PHONY: build-log
build-log:
	@mkdir -p $(BUILD_DIR)/log
	@echo "[BUILD-LOG] Running build and writing log to $(BUILD_DIR)/log/build.log"
	@$(MAKE) all 2>&1 | tee $(BUILD_DIR)/log/build.log

# Run in QEMU with debugging
.PHONY: debug
debug: $(OS_IMG)
	@echo "[DEBUG] Delegating to $(SCRIPTS_SH_DIR)/qemu-debug.sh (pauses for GDB)"
	@QEMU=$(QEMU) bash $(SCRIPTS_SH_DIR)/qemu-debug.sh

# Clean build artifacts
.PHONY: clean
clean:
	@echo "[CLEAN] Removing build directory..."
	@rm -rf $(BUILD_DIR)
	@echo "[CLEAN] Done"

# Rebuild everything
.PHONY: rebuild
rebuild: clean all

# Create bootable ISO
.PHONY: iso
iso: $(OS_IMG)
	@bash $(SCRIPTS_SH_DIR)/make-iso.sh

# Test ISO in QEMU
.PHONY: test-iso
test-iso: iso
	@echo "[QEMU] Testing ISO image..."
	@/usr/bin/env -i PATH=/usr/bin:/bin TERM=$$TERM $(QEMU) -cdrom $(BUILD_DIR)/NovaT_OS.iso -m 128M -display curses

# Create bootable USB/disk image
.PHONY: bootable
bootable: $(OS_IMG)
	@bash $(SCRIPTS_SH_DIR)/make-bootable.sh

# Show build information
.PHONY: info
info:
	@echo "NovaT_OS Build Configuration"
	@echo "============================"
	@echo "Compiler:     $(CC)"
	@echo "Linker:       $(LD)"
	@echo "Assembler:    $(AS)"
	@echo "QEMU:         $(QEMU)"
	@echo "Build Dir:    $(BUILD_DIR)"
	@echo "Output Image: $(OS_IMG)"
	@echo ""
	@echo "Targets:"
	@echo "  make          - Build OS image"
	@echo "  make run      - Build and run in QEMU"
	@echo "  make run-serial - Run with serial output"
	@echo "  make debug    - Run with GDB debugging (port 1234)"
	@echo "  make iso      - Create bootable ISO image"
	@echo "  make test-iso - Test ISO in QEMU"
	@echo "  make bootable - Create bootable USB/disk image"
	@echo "  make clean    - Remove build artifacts"
	@echo "  make rebuild  - Clean and build"
	@echo "  make info     - Show this information"

# Check if toolchain exists
.PHONY: check-toolchain
check-toolchain:
	@echo "Checking toolchain..."
	@if [ ! -f "$(CC)" ]; then \
		echo "ERROR: Compiler not found at $(CC)"; \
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

.PHONY: help
help: info
