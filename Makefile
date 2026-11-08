# NovaT_OS Makefile
# Toolchain configuration. Set CROSS_COMPILE to a tool prefix when needed,
# for example: make CROSS_COMPILE=x86_64-elf-
CROSS_COMPILE ?=
CC = $(CROSS_COMPILE)gcc
LD = $(CROSS_COMPILE)ld
OBJCOPY = $(CROSS_COMPILE)objcopy
NM = $(CROSS_COMPILE)nm
AS = nasm
HOST_CC ?= gcc
HOST_LD ?= ld
HOST_OBJCOPY ?= objcopy
OVMF ?= /usr/share/qemu/OVMF.fd

# Directories
BUILD_DIR ?= build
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
OS_IMG ?= $(BUILD_DIR)/os.img
UEFI_IMG ?= $(BUILD_DIR)/uefi.img
UEFI_TEST_STALE_KEY ?= 0
ifneq ($(filter 0 1,$(UEFI_TEST_STALE_KEY)),$(UEFI_TEST_STALE_KEY))
$(error UEFI_TEST_STALE_KEY must be 0 or 1)
endif
UEFI_APP := $(BUILD_DIR)/EFI/BOOT/BOOTX64$(if $(filter 1,$(UEFI_TEST_STALE_KEY)),.stale,).EFI
IMAGE_SIZE_SECTORS ?= 2880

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
QEMU ?= $(if $(wildcard $(CURDIR)/../qemu/build/qemu-system-x86_64),$(CURDIR)/../qemu/build/qemu-system-x86_64,qemu-system-x86_64)
QEMU_FLAGS := -cpu qemu64 -drive if=ide,media=disk,format=raw,file=$(OS_IMG) -boot c -m 128M
QEMU_FLAGS_NODISPLAY := $(QEMU_FLAGS) -nographic
SMOKE_MEMORY ?= 128M

# Default target
.PHONY: all
all: $(OS_IMG)

# Create build directory
$(BUILD_DIR):
	@mkdir -p "$(BUILD_DIR)"
	@mkdir -p "$(BUILD_LOG_DIR)"

# Assemble bootloader
$(BOOT_BIN): $(BOOT_DIR)/boot.asm $(KERNEL_BIN) | $(BUILD_DIR)
	@set -e; \
	 kernel_bytes=$$(wc -c < $(KERNEL_BIN)); \
	 kernel_sectors=$$(((kernel_bytes + 511) / 512)); \
	 kernel_file_end=$$($(NM) -n $(KERNEL_ELF) | awk '$$3 == "__kernel_file_end" { print $$1; exit }'); \
	 kernel_memory_end=$$($(NM) -n $(KERNEL_ELF) | awk '$$3 == "__kernel_end" { print $$1; exit }'); \
	 kernel_entry=$$($(NM) -n $(KERNEL_ELF) | awk '$$3 == "_start" { print $$1; exit }'); \
	 if [ -z "$$kernel_file_end" ] || [ -z "$$kernel_memory_end" ] || [ -z "$$kernel_entry" ]; then \
	   echo "[AS] ERROR: required kernel boundary symbols are missing"; exit 1; \
	 fi; \
	 if [ "$$kernel_entry" != "0000000000100008" ] || [ $$((0x$$kernel_file_end)) -ne $$((0x100000 + kernel_bytes)) ]; then \
	   echo "[AS] ERROR: kernel entry or file boundary does not match the boot image"; exit 1; \
	 fi; \
	 if [ "$$kernel_bytes" -le 0 ] || [ "$$kernel_sectors" -gt 1792 ] || [ $$((0x$$kernel_memory_end)) -gt 4294967296 ]; then \
	   echo "[AS] ERROR: kernel exceeds the BIOS loader's staging or mapped-memory bounds"; exit 1; \
	 fi; \
	 if [ $$((kernel_sectors + 10)) -gt "$(IMAGE_SIZE_SECTORS)" ]; then \
	   echo "[AS] ERROR: kernel image ($$kernel_sectors sectors) exceeds disk image capacity ($(IMAGE_SIZE_SECTORS) sectors)"; \
	   exit 1; \
	 fi; \
	 echo "[AS] Assembling bootloader: $< ($$kernel_sectors kernel sectors)"; \
	 $(AS) -f bin -DKERNEL_SECTORS=$$kernel_sectors -DKERNEL_BYTES=$$kernel_bytes \
	   -DKERNEL_MEMORY_END=0x$$kernel_memory_end -DKERNEL_ENTRY=0x$$kernel_entry $< -o $@; \
	 boot_bytes=$$(wc -c < $@); \
	 if [ "$$boot_bytes" -gt 4608 ]; then \
	   echo "[AS] ERROR: stage-2 loader exceeds its 8-sector BIOS load window"; exit 1; \
	 fi
	@echo "[AS] ✓ Bootloader assembled successfully"

# Create disk image
$(OS_IMG): $(BOOT_BIN) $(KERNEL_BIN)
	@mkdir -p "$(dir $@)"
	@echo "[IMG] Creating disk image: $@"
	@dd if=/dev/zero of=$@ bs=512 count=$(IMAGE_SIZE_SECTORS) status=none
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
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' QEMU='$(QEMU)' bash $(SCRIPTS_SH_DIR)/run.sh

# Run in QEMU with serial output
.PHONY: run-serial
run-serial: $(OS_IMG)
	@echo "[RUN-SERIAL] Delegating to $(SCRIPTS_SH_DIR)/run-serial.sh"
	@mkdir -p $(BUILD_DIR)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' QEMU='$(QEMU)' QEMU_FLAGS='$(QEMU_FLAGS)' bash $(SCRIPTS_SH_DIR)/run-serial.sh

.PHONY: smoke-test bootloader-test
smoke-test:
	@$(MAKE) clean
	@$(MAKE) all
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' IMAGE_SIZE_SECTORS='$(IMAGE_SIZE_SECTORS)' SMOKE_MEMORY='$(SMOKE_MEMORY)' QEMU='$(QEMU)' bash $(SCRIPTS_SH_DIR)/smoke-test.sh

bootloader-test: $(OS_IMG)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' KERNEL_BIN='$(KERNEL_BIN)' QEMU='$(QEMU)' bash $(SCRIPTS_SH_DIR)/bootloader-test.sh

$(UEFI_APP): $(KERNEL_BIN) bootloader/uefi_loader.c kernel/boot_contract.h \
	scripts/shell/fix-efi-object-relocs.py scripts/shell/finalize-efi-image.py \
	Makefile | $(BUILD_DIR)
	@set -e; \
	 kernel_bytes=$$(wc -c < '$(KERNEL_BIN)'); \
	 kernel_memory_end=$$($(NM) -n '$(KERNEL_ELF)' | awk '$$3 == "__kernel_end" { print $$1; exit }'); \
	 kernel_entry=$$($(NM) -n '$(KERNEL_ELF)' | awk '$$3 == "_start" { print $$1; exit }'); \
	 test -n "$$kernel_memory_end" && test -n "$$kernel_entry"; \
	 mkdir -p '$(dir $@)'; \
	 echo "[UEFI] Compiling x86-64 EFI application"; \
	 $(HOST_CC) -m64 -mabi=ms -mno-red-zone -ffreestanding -fshort-wchar \
	   -fno-stack-protector -fno-builtin -fpie \
	   -fno-asynchronous-unwind-tables -fno-unwind-tables -Wall -Wextra -I. \
	   -DKERNEL_IMAGE_SIZE=$$kernel_bytes \
	   -DKERNEL_MEMORY_END=0x$$kernel_memory_end \
	   -DKERNEL_ENTRY=0x$$kernel_entry \
	   -DUEFI_TEST_STALE_KEY=$(UEFI_TEST_STALE_KEY) \
	   -c bootloader/uefi_loader.c -o '$(BUILD_DIR)/uefi_loader.elfobj'; \
	 $(HOST_OBJCOPY) -O pe-x86-64 --remove-section=.comment \
	   --remove-section=.note.GNU-stack --remove-section=.note.gnu.property \
	   '$(BUILD_DIR)/uefi_loader.elfobj' \
	   '$(BUILD_DIR)/uefi_loader.obj'; \
	 python3 scripts/shell/fix-efi-object-relocs.py \
	   '$(BUILD_DIR)/uefi_loader.elfobj' '$(BUILD_DIR)/uefi_loader.obj'; \
	 $(HOST_LD) -mi386pep --subsystem 10 --image-base 0x1000000 -e efi_main \
	   -o '$@' '$(BUILD_DIR)/uefi_loader.obj'; \
	 python3 scripts/shell/finalize-efi-image.py '$@'

$(UEFI_IMG): $(UEFI_APP) $(KERNEL_BIN) scripts/shell/create-uefi-image.py
	@echo "[UEFI] Creating FAT removable-media image: $@"
	@python3 scripts/shell/create-uefi-image.py \
	  '$(UEFI_APP)' '$(KERNEL_BIN)' '$@'

.PHONY: uefi-image uefi-smoke-test
uefi-image: $(UEFI_IMG)

uefi-smoke-test: $(UEFI_IMG)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(UEFI_IMG)' QEMU='$(QEMU)' \
	  OVMF='$(OVMF)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  bash $(SCRIPTS_SH_DIR)/uefi-smoke-test.sh

.PHONY: build-log
build-log:
	@mkdir -p $(BUILD_DIR)/log
	@echo "[BUILD-LOG] Running build and writing log to $(BUILD_DIR)/log/build.log"
	@$(MAKE) all 2>&1 | tee $(BUILD_DIR)/log/build.log

# Run in QEMU with debugging
.PHONY: debug
debug: $(OS_IMG)
	@echo "[DEBUG] Delegating to $(SCRIPTS_SH_DIR)/qemu-debug.sh (pauses for GDB)"
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' QEMU='$(QEMU)' bash $(SCRIPTS_SH_DIR)/qemu-debug.sh

# Clean build artifacts
.PHONY: clean
clean:
	@build_path=$$(realpath -m -- '$(BUILD_DIR)'); \
	 repo_root=$$(pwd -P); \
	 case "$$build_path" in /|"$$repo_root"|"$$HOME") \
	   echo "[CLEAN] Refusing to remove unsafe build directory: $$build_path" >&2; exit 1 ;; \
	 esac; \
	 case "$$repo_root/" in "$$build_path/"*) \
	   echo "[CLEAN] Refusing to remove a parent of the repository: $$build_path" >&2; exit 1 ;; \
	 esac; \
	 echo "[CLEAN] Removing build directory: $$build_path"; \
	 rm -rf -- "$$build_path"
	@echo "[CLEAN] Done"

# Rebuild everything
.PHONY: rebuild
rebuild: clean all

# Create bootable ISO
.PHONY: iso
iso: $(OS_IMG)
	@BUILD_DIR='$(BUILD_DIR)' bash $(SCRIPTS_SH_DIR)/make-iso.sh

# Test ISO in QEMU
.PHONY: test-iso
test-iso: iso
	@echo "[QEMU] Testing ISO image..."
	@/usr/bin/env -i PATH=/usr/bin:/bin TERM=$$TERM $(QEMU) -cdrom $(BUILD_DIR)/NovaT_OS.iso -m 128M -display curses

# Create bootable USB/disk image
.PHONY: bootable
bootable: $(OS_IMG)
	@BUILD_DIR='$(BUILD_DIR)' bash $(SCRIPTS_SH_DIR)/make-bootable.sh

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
	@echo "  make smoke-test - Clean build and bounded BIOS QEMU shell test"
	@echo "  make bootloader-test - Check BIOS loader rejection paths"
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
	@if ! command -v "$(CC)" >/dev/null 2>&1; then \
		echo "ERROR: Compiler not found: $(CC)"; \
		exit 1; \
	fi
	@if ! command -v "$(LD)" >/dev/null 2>&1; then \
		echo "ERROR: Linker not found: $(LD)"; \
		exit 1; \
	fi
	@if ! command -v "$(NM)" >/dev/null 2>&1; then \
		echo "ERROR: nm not found: $(NM)"; \
		exit 1; \
	fi
	@if ! command -v $(AS) >/dev/null 2>&1; then \
		echo "ERROR: NASM not found. Install with: sudo apt install nasm"; \
		exit 1; \
	fi
	@if ! command -v "$(QEMU)" >/dev/null 2>&1; then \
		echo "WARNING: QEMU not found. Install with: sudo apt install qemu-system-x86"; \
	fi
	@echo "Toolchain check passed!"

.PHONY: help
help: info
