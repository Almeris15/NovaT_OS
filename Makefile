# NovaT_OS Makefile
# Include cross-compiler auto-detection
include toolchain.mk

# Directories
BUILD_DIR := build
KERNEL_DIR := kernel
BOOT_DIR := bootloader
SCRIPTS_SH_DIR := scripts/shell
SCRIPTS_PS_DIR := scripts/powershell

# Subsystem directories
MM_DIR := $(KERNEL_DIR)/mm
TASK_DIR := $(KERNEL_DIR)/task
FS_DIR := $(KERNEL_DIR)/fs
DRIVERS_DIR := $(KERNEL_DIR)/drivers
EXEC_DIR := $(KERNEL_DIR)/exec
LIB_DIR := $(KERNEL_DIR)/lib
INIT_DIR := $(KERNEL_DIR)/init
ARCH_DIR := $(KERNEL_DIR)/arch/x86_64
SHELL_DIR := $(KERNEL_DIR)/shell
IPC_DIR := $(KERNEL_DIR)/ipc

# Output files
BOOT_BIN := $(BUILD_DIR)/boot.bin
EFI_BOOT := $(BUILD_DIR)/bootx64.efi
KERNEL_ELF := $(BUILD_DIR)/kernel.elf
KERNEL_BIN := $(BUILD_DIR)/kernel.bin
OS_IMG := $(BUILD_DIR)/os.img

# Compiler flags - add include paths for all subsystems
CFLAGS := $(KERNEL_CFLAGS) \
	-I$(KERNEL_DIR)/include \
	-I$(MM_DIR) -I$(TASK_DIR) -I$(FS_DIR) -I$(FS_DIR)/btrfs -I$(DRIVERS_DIR) \
	-I$(EXEC_DIR) -I$(LIB_DIR) -I$(INIT_DIR) -I$(ARCH_DIR) -I$(SHELL_DIR) -I$(IPC_DIR)

LDFLAGS := $(LDFLAGS_KERNEL)

# Assembly files (NASM)
# Allow a minimal build for faster iteration: set `MINIMAL=1` when invoking make
MINIMAL ?= 0
EXTRA_MINIMAL_SOURCES ?=
ifeq ($(MINIMAL),1)
ASM_SOURCES := $(ARCH_DIR)/kernel_entry.asm $(ARCH_DIR)/gdt.asm $(ARCH_DIR)/idt.asm
else
ASM_SOURCES := $(ARCH_DIR)/kernel_entry.asm $(ARCH_DIR)/gdt.asm $(ARCH_DIR)/idt.asm $(ARCH_DIR)/syscall.asm
endif
ASM_OBJECTS := $(patsubst %.asm,$(BUILD_DIR)/%_asm.o,$(notdir $(ASM_SOURCES)))

# C source files organized by subsystem
MM_SRCS := $(MM_DIR)/vmm.c $(MM_DIR)/heap.c $(MM_DIR)/paging.c $(MM_DIR)/cow.c
TASK_SRCS := $(TASK_DIR)/task.c $(TASK_DIR)/signal.c $(TASK_DIR)/sync.c $(TASK_DIR)/ipc.c $(TASK_DIR)/pipe.c \
	$(TASK_DIR)/capability.c $(TASK_DIR)/proc.c
FS_SRCS := $(FS_DIR)/vfs.c $(FS_DIR)/devfs.c \
	$(FS_DIR)/btrfs/btrfs.c $(FS_DIR)/btrfs/btrfs_tree.c $(FS_DIR)/btrfs/btrfs_trans.c
DRIVER_SRCS := $(DRIVERS_DIR)/ata.c $(DRIVERS_DIR)/block.c $(DRIVERS_DIR)/block_cache.c \
	$(DRIVERS_DIR)/console.c $(DRIVERS_DIR)/framebuffer.c $(DRIVERS_DIR)/keyboard.c \
	$(DRIVERS_DIR)/pci.c $(DRIVERS_DIR)/serial.c $(DRIVERS_DIR)/timer.c \
	$(DRIVERS_DIR)/acpi.c $(DRIVERS_DIR)/nvme.c $(DRIVERS_DIR)/xhci.c \
	$(DRIVERS_DIR)/i915.c $(DRIVERS_DIR)/hda.c
EXEC_SRCS := $(EXEC_DIR)/elf.c $(EXEC_DIR)/usermode.c
LIB_SRCS := $(LIB_DIR)/crypto.c $(LIB_DIR)/debug.c $(LIB_DIR)/panic.c $(LIB_DIR)/string.c \
	$(LIB_DIR)/libc.c
INIT_SRCS := $(INIT_DIR)/kernel.c
ARCH_SRCS := $(ARCH_DIR)/gdt.c $(ARCH_DIR)/idt.c $(ARCH_DIR)/pic.c $(ARCH_DIR)/tss.c \
	$(ARCH_DIR)/syscall.c
SHELL_SRCS := $(SHELL_DIR)/shell.c $(SHELL_DIR)/minimal_shell.c
IPC_SRCS :=
DEBUG_SRCS := $(KERNEL_DIR)/kgdb.c $(KERNEL_DIR)/kdump.c

ifeq ($(MINIMAL),1)
# Minimal kernel sources: essential entry, basic drivers and core subsystems
C_SOURCES := $(INIT_SRCS) $(DRIVERS_DIR)/console.c $(DRIVERS_DIR)/serial.c $(LIB_DIR)/panic.c \
	$(ARCH_DIR)/gdt.c $(ARCH_DIR)/idt.c $(MM_DIR)/paging.c $(ARCH_DIR)/pic.c $(ARCH_DIR)/tss.c \
	$(TASK_DIR)/task.c $(DRIVERS_DIR)/timer.c $(LIB_DIR)/debug.c $(LIB_DIR)/heap.c $(LIB_DIR)/string.c \
	$(MM_DIR)/vmm.c $(DRIVERS_DIR)/keyboard.c $(SHELL_DIR)/minimal_shell.c $(EXTRA_MINIMAL_SOURCES)
else
C_SOURCES := $(MM_SRCS) $(TASK_SRCS) $(FS_SRCS) $(DRIVER_SRCS) $(EXEC_SRCS) $(LIB_SRCS) \
	$(INIT_SRCS) $(ARCH_SRCS) $(SHELL_SRCS) $(IPC_SRCS) $(DEBUG_SRCS)
endif

# Object files - use full paths to avoid conflicts
C_OBJECTS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(C_SOURCES))

# All object files
ALL_OBJECTS := $(ASM_OBJECTS) $(C_OBJECTS)

# QEMU configuration (from toolchain.mk)
# Prefer the system QEMU binary to avoid snap/libc conflicts on some hosts
QEMU_FLAGS := -cpu qemu64 -drive if=ide,media=disk,format=raw,file=$(OS_IMG) -boot c -m 128M
QEMU_FLAGS_NODISPLAY := $(QEMU_FLAGS) -nographic

# Default target (BIOS boot)
.PHONY: all
all: $(OS_IMG)

# UEFI boot target
.PHONY: uefi
uefi: $(EFI_BOOT)

# Build UEFI bootloader
$(EFI_BOOT): | $(BUILD_DIR)
	@echo "[UEFI] Building UEFI bootloader..."
	@$(MAKE) -C $(BOOT_DIR)/uefi

# Create build directory
$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

# Assemble bootloader
$(BOOT_BIN): $(BOOT_DIR)/boot.asm $(KERNEL_BIN) | $(BUILD_DIR)
	@echo "[AS] Assembling bootloader: $<"
	@$(AS) -f bin $< -o $@
	@echo "[AS] ✓ Bootloader assembled successfully"

# Create UEFI-compatible disk image (with ESP partition)
.PHONY: uefi-img
UEFI_IMG := $(BUILD_DIR)/os-uefi.img
uefi-img: $(EFI_BOOT) $(KERNEL_BIN)
	@echo "[IMG] Creating UEFI disk image: $(UEFI_IMG)"
	@dd if=/dev/zero of=$(UEFI_IMG) bs=1M count=64 status=none
	@parted -s $(UEFI_IMG) mklabel gpt
	@parted -s $(UEFI_IMG) mkpart ESP fat32 1MiB 33MiB
	@parted -s $(UEFI_IMG) set 1 esp on
	@parted -s $(UEFI_IMG) mkpart primary 33MiB 100%
	@LOOP=$$(losetup -fP --show $(UEFI_IMG)); \
	 mkfs.fat -F32 $$(LOOP)p1; \
	 mkdir -p /mnt/efi; \
	 mount $$(LOOP)p1 /mnt/efi; \
	 mkdir -p /mnt/efi/EFI/novatos; \
	 cp $(EFI_BOOT) /mnt/efi/EFI/novatos/bootx64.efi; \
	 cp $(KERNEL_BIN) /mnt/efi/EFI/novatos/kernel.bin; \
	 umount /mnt/efi; \
	 losetup -d $$LOOP
	@echo "[IMG] UEFI disk image created: $(UEFI_IMG)"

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
$(KERNEL_ELF): $(ALL_OBJECTS) $(RUST_LIBS)
	@echo "[LD] Linking kernel: $@"
	@$(LD) $(LDFLAGS) -o $@ $^ $(RUST_LIBS)
	@echo "[LD] ✓ Kernel linked successfully"

# Build Rust drivers (if enabled)
.PHONY: rust
rust: $(RUST_LIB)

# Clean Rust artifacts
.PHONY: rust-clean
rust-clean:
	@echo "[RUST-CLEAN] Cleaning Rust artifacts..."
	@cd kernel && cargo clean 2>/dev/null || true
	@rm -f $(BUILD_DIR)/libnovatos_kernel.a

# Cargo check (syntax validation without full build)
.PHONY: cargo-check
cargo-check:
	@echo "[CARGO-CHECK] Checking Rust code..."
	@cd kernel && cargo check --target x86_64-novatos 2>&1 || true

# Show Rust toolchain info
.PHONY: rust-info
rust-info:
	@echo "Rust Toolchain Info"
	@echo "===================="
	@if command -v rustc >/dev/null 2>&1; then rustc --version; else echo "rustc not found"; fi
	@if command -v cargo >/dev/null 2>&1; then cargo --version; else echo "cargo not found"; fi
	@if command -v bindgen >/dev/null 2>&1; then bindgen --version; else echo "bindgen not found"; fi

# Compile assembly files
$(BUILD_DIR)/%_asm.o: $(ARCH_DIR)/%.asm | $(BUILD_DIR)
	@echo "[AS] Assembling: $<"
	@$(AS) -f elf64 $< -o $@

# Compile C files from all subsystems
$(BUILD_DIR)/%.o: $(MM_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@
	@echo "[CC] ✓ Compiled successfully"

$(BUILD_DIR)/%.o: $(TASK_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(FS_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(FS_DIR)/btrfs/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(DRIVERS_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(KERNEL_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(EXEC_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(LIB_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(INIT_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(ARCH_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(SHELL_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(IPC_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

# Run in QEMU
.PHONY: run
run: $(OS_IMG)
	@echo "[RUN] Delegating to $(SCRIPTS_SH_DIR)/run.sh"
	@bash $(SCRIPTS_SH_DIR)/run.sh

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
	@bash $(SCRIPTS_SH_DIR)/qemu-debug.sh

# Run QEMU with interrupt logging for IRQ debugging
.PHONY: debug-int
debug-int: $(OS_IMG)
	@echo "[DEBUG-INT] Running QEMU with interrupt logging (-d int,cpu_reset)..."
	@mkdir -p $(BUILD_DIR)/log
	@$(QEMU) $(QEMU_FLAGS) -d int,cpu_reset -D $(BUILD_DIR)/log/qemu_int.log 2>&1 | head -100

# Run in QEMU with UEFI (OVMF)
.PHONY: run-uefi
run-uefi: uefi-img
	@echo "[RUN-UEFI] Running QEMU with UEFI (OVMF)..."
	@$(QEMU) -bios /usr/share/ovmf/OVMF.fd -drive if=ide,media=disk,format=raw,file=$(UEFI_IMG) -boot c -m 128M -serial stdio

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

# Include toolchain.mk targets (info, toolchain-check, help)
.PHONY: toolchain-check user test rust rust-clean cargo-check rust-info

info:
	$(PRINT_TOOLCHAIN)
	@if [ "$(USE_RUST_DRIVERS)" = "1" ]; then $(PRINT_RUST); fi

# Build user programs
user:
	$(MAKE) -C user_prog all

# Test target: build user programs and run them in QEMU headless
test: $(OS_IMG) user
	@echo "[TEST] Running user program tests in QEMU (headless)..."
	@mkdir -p $(BUILD_DIR)/log
	@timeout 60 $(QEMU) $(QEMU_FLAGS_NODISPLAY) -serial file:$(BUILD_DIR)/log/test.log 2>&1 || true
	@echo "[TEST] Test output:"
	@cat $(BUILD_DIR)/log/test.log 2>/dev/null || echo "No test log found"
