# NovaT_OS Makefile
# Include cross-compiler auto-detection and allow explicit overrides
include toolchain.mk

# `user_progs` is declared before `all` below; pin the default goal explicitly
# so a bare `make` builds the kernel image as documented.
.DEFAULT_GOAL := all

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

# Secure Boot (T0) kernel signing key. The default is the committed QEMU test
# key (tests/secureboot/keys/README.md); a release build overrides it with the
# project key, e.g. `make SECUREBOOT_KEY=/secure/novatos/kernel.key`.
SECUREBOOT_KEY ?= tests/secureboot/keys/kernel-test.key
SIGN_TOOL := scripts/python/novat-sign.py

# Directories
BUILD_DIR ?= build
BUILD_LOG_DIR := $(BUILD_DIR)/log
# Dedicated output tree for the interrupt self-test profile. Keeping it
# separate prevents the INTERRUPT_TEST=1 objects from leaking into a normal
# build, since Make does not track CFLAGS changes as dependencies.
INTERRUPT_BUILD_DIR ?= $(BUILD_DIR)/interrupt
# Dedicated output tree for the memory-hardening fault-injection profile.
MEMORY_BUILD_DIR ?= $(BUILD_DIR)/memory
# Dedicated trees for the scheduler and optional-storage profiles.
SCHEDULER_BUILD_DIR ?= $(BUILD_DIR)/scheduler
STORAGE_BUILD_DIR ?= $(BUILD_DIR)/storage
STORAGE_TEST_BUILD_DIR ?= $(BUILD_DIR)/storage-test
USB_TEST_BUILD_DIR ?= $(BUILD_DIR)/usb-test
BTRFS_TEST_BUILD_DIR ?= $(BUILD_DIR)/btrfs-test
BTRFS_TRANS_TEST_BUILD_DIR ?= $(BUILD_DIR)/btrfs-trans-test
BTRFS_MUTATE_TEST_BUILD_DIR ?= $(BUILD_DIR)/btrfs-mutate-test
BTRFS_DATA_TEST_BUILD_DIR ?= $(BUILD_DIR)/btrfs-data-test
BTRFS_BENCH_TEST_BUILD_DIR ?= $(BUILD_DIR)/btrfs-bench-test
BTRFS_REPAIR_TEST_BUILD_DIR ?= $(BUILD_DIR)/btrfs-repair-test
BTRFS_INTEROP_TEST_BUILD_DIR ?= $(BUILD_DIR)/btrfs-interop-test
STORAGE_CRASH_TEST_BUILD_DIR ?= $(BUILD_DIR)/storage-crash-test
TPM_TEST_BUILD_DIR ?= $(BUILD_DIR)/tpm-test
MEASURED_BOOT_TEST_BUILD_DIR ?= $(BUILD_DIR)/measured-boot-test
KVM_TEST_BUILD_DIR ?= $(BUILD_DIR)/kvm-test
VM_MATRIX_BUILD_DIR ?= $(BUILD_DIR)/vm-matrix
VM_LIFECYCLE_BUILD_DIR ?= $(BUILD_DIR)/vm-lifecycle
VM_STORAGE_TEST_BUILD_DIR ?= $(BUILD_DIR)/vm-storage
VM_TIME_TEST_BUILD_DIR ?= $(BUILD_DIR)/vm-time-test
NET_TEST_BUILD_DIR ?= $(BUILD_DIR)/net-test
CONCURRENCY_BUILD_DIR ?= $(BUILD_DIR)/concurrency-test
U1_TEST_BUILD_DIR ?= $(BUILD_DIR)/u1-test
VM_USERLAND_BUILD_DIR ?= $(BUILD_DIR)/vm-userland
VM_RELEASE_BUILD_DIR ?= $(BUILD_DIR)/vm-release
KERNEL_DIR := kernel
BOOT_DIR := bootloader
SCRIPTS_SH_DIR := scripts/shell

# Subsystem directories
MM_DIR := $(KERNEL_DIR)/mm
TASK_DIR := $(KERNEL_DIR)/task
FS_DIR := $(KERNEL_DIR)/fs
NET_DIR := $(KERNEL_DIR)/net
DRIVERS_DIR := $(KERNEL_DIR)/drivers
EXEC_DIR := $(KERNEL_DIR)/exec
LIB_DIR := $(KERNEL_DIR)/lib
INIT_DIR := $(KERNEL_DIR)/init
ARCH_DIR := $(KERNEL_DIR)/arch/x86_64
SHELL_DIR := $(KERNEL_DIR)/shell
IPC_DIR := $(KERNEL_DIR)/ipc
DEBUG_DIR := $(KERNEL_DIR)/debug

# Output files
BOOT_BIN := $(BUILD_DIR)/boot.bin
EFI_BOOT := $(BUILD_DIR)/bootx64.efi
KERNEL_ELF := $(BUILD_DIR)/kernel.elf
KERNEL_BIN := $(BUILD_DIR)/kernel.bin
# Detached kernel signature (T0) and the loader's compiled-in trusted key.
KERNEL_SIG := $(BUILD_DIR)/kernel.sig
TRUSTED_KEY_HEADER := $(BUILD_DIR)/trusted_kernel_key.h
OS_IMG ?= $(BUILD_DIR)/os.img
UEFI_IMG ?= $(BUILD_DIR)/uefi.img
UEFI_TEST_STALE_KEY ?= 0
UEFI_TEST_MAP_FAULT ?= 0
# PE image base for the UEFI loader. OVMF refuses to reserve the kernel range at
# 1 MiB when that range overlaps the loader's own image, so the make rule fails
# the build if the kernel grows past this base. Keep the kernel's static
# footprint small: a 16 MiB kdump buffer previously pushed __kernel_end past
# 16 MiB and made every UEFI boot fail at "cannot reserve the kernel load range".
UEFI_IMAGE_BASE ?= 0x1000000
ifneq ($(filter 0 1,$(UEFI_TEST_STALE_KEY)),$(UEFI_TEST_STALE_KEY))
$(error UEFI_TEST_STALE_KEY must be 0 or 1)
endif
ifneq ($(filter 0 1 2 3,$(UEFI_TEST_MAP_FAULT)),$(UEFI_TEST_MAP_FAULT))
$(error UEFI_TEST_MAP_FAULT must be 0, 1, 2, or 3)
endif
UEFI_APP := $(BUILD_DIR)/EFI/BOOT/BOOTX64$(if $(filter 1,$(UEFI_TEST_STALE_KEY)),.stale,).EFI
IMAGE_SIZE_SECTORS ?= 2880
USERMODE_TEST ?= 0
ifneq ($(filter 0 1,$(USERMODE_TEST)),$(USERMODE_TEST))
$(error USERMODE_TEST must be 0 or 1)
endif
INTERRUPT_TEST ?= 0
ifneq ($(filter 0 1,$(INTERRUPT_TEST)),$(INTERRUPT_TEST))
$(error INTERRUPT_TEST must be 0 or 1)
endif
MEMORY_TEST ?= 0
ifneq ($(filter 0 1,$(MEMORY_TEST)),$(MEMORY_TEST))
$(error MEMORY_TEST must be 0 or 1)
endif
SCHEDULER_TEST ?= 0
ifneq ($(filter 0 1,$(SCHEDULER_TEST)),$(SCHEDULER_TEST))
$(error SCHEDULER_TEST must be 0 or 1)
endif
STORAGE_ABSENT ?= 0
ifneq ($(filter 0 1,$(STORAGE_ABSENT)),$(STORAGE_ABSENT))
$(error STORAGE_ABSENT must be 0 or 1)
endif
STORAGE_TEST ?= 0
ifneq ($(filter 0 1,$(STORAGE_TEST)),$(STORAGE_TEST))
$(error STORAGE_TEST must be 0 or 1)
endif
USB_TEST ?= 0
ifneq ($(filter 0 1,$(USB_TEST)),$(USB_TEST))
$(error USB_TEST must be 0 or 1)
endif
BTRFS_TEST ?= 0
ifneq ($(filter 0 1,$(BTRFS_TEST)),$(BTRFS_TEST))
$(error BTRFS_TEST must be 0 or 1)
endif
BTRFS_TRANS_TEST ?= 0
ifneq ($(filter 0 1,$(BTRFS_TRANS_TEST)),$(BTRFS_TRANS_TEST))
$(error BTRFS_TRANS_TEST must be 0 or 1)
endif
BTRFS_MUTATE_TEST ?= 0
ifneq ($(filter 0 1,$(BTRFS_MUTATE_TEST)),$(BTRFS_MUTATE_TEST))
$(error BTRFS_MUTATE_TEST must be 0 or 1)
endif
BTRFS_DATA_TEST ?= 0
ifneq ($(filter 0 1,$(BTRFS_DATA_TEST)),$(BTRFS_DATA_TEST))
$(error BTRFS_DATA_TEST must be 0 or 1)
endif
BTRFS_BENCH_TEST ?= 0
ifneq ($(filter 0 1,$(BTRFS_BENCH_TEST)),$(BTRFS_BENCH_TEST))
$(error BTRFS_BENCH_TEST must be 0 or 1)
endif
STORAGE_CRASH_TEST ?= 0
ifneq ($(filter 0 1,$(STORAGE_CRASH_TEST)),$(STORAGE_CRASH_TEST))
$(error STORAGE_CRASH_TEST must be 0 or 1)
endif
U1_TEST ?= 0
ifneq ($(filter 0 1,$(U1_TEST)),$(U1_TEST))
$(error U1_TEST must be 0 or 1)
endif
U2_TEST ?= 0
ifneq ($(filter 0 1,$(U2_TEST)),$(U2_TEST))
$(error U2_TEST must be 0 or 1)
endif
VM_STORAGE ?= 0
ifneq ($(filter 0 1,$(VM_STORAGE)),$(VM_STORAGE))
$(error VM_STORAGE must be 0 or 1)
endif
VM_STORAGE_TEST ?= 0
ifneq ($(filter 0 1,$(VM_STORAGE_TEST)),$(VM_STORAGE_TEST))
$(error VM_STORAGE_TEST must be 0 or 1)
endif
VM_STORAGE_READONLY ?= 0
ifneq ($(filter 0 1,$(VM_STORAGE_READONLY)),$(VM_STORAGE_READONLY))
$(error VM_STORAGE_READONLY must be 0 or 1)
endif
VM_TIME_TEST ?= 0
ifneq ($(filter 0 1,$(VM_TIME_TEST)),$(VM_TIME_TEST))
$(error VM_TIME_TEST must be 0 or 1)
endif
VM_TIME_TEST_RTC_FAULT ?= 0
ifneq ($(filter 0 1,$(VM_TIME_TEST_RTC_FAULT)),$(VM_TIME_TEST_RTC_FAULT))
$(error VM_TIME_TEST_RTC_FAULT must be 0 or 1)
endif
NET_TEST ?= 0
ifneq ($(filter 0 1,$(NET_TEST)),$(NET_TEST))
$(error NET_TEST must be 0 or 1)
endif
CONCURRENCY_TEST ?= 0
ifneq ($(filter 0 1,$(CONCURRENCY_TEST)),$(CONCURRENCY_TEST))
$(error CONCURRENCY_TEST must be 0 or 1)
endif
TPM_TEST ?= 0
ifneq ($(filter 0 1,$(TPM_TEST)),$(TPM_TEST))
$(error TPM_TEST must be 0 or 1)
endif
# H2 VM matrix knobs. KVM skips cleanly when the host has no usable /dev/kvm;
# set KVM_REQUIRE=1 to make that a failure instead.
KVM_CPU ?= host
KVM_REQUIRE ?= 0
ifneq ($(filter 0 1,$(KVM_REQUIRE)),$(KVM_REQUIRE))
$(error KVM_REQUIRE must be 0 or 1)
endif
KVM_REQUIRE_UEFI ?= 0
ifneq ($(filter 0 1,$(KVM_REQUIRE_UEFI)),$(KVM_REQUIRE_UEFI))
$(error KVM_REQUIRE_UEFI must be 0 or 1)
endif
KVM_TIMEOUT_SECONDS ?= 90
SWTPM ?= swtpm
VBOXMANAGE ?=
VDI_PATH ?=
VBOX_VM_NAME ?= NovaT_OS-VirtualBox-BIOS
VM_MATRIX_PROFILES ?= all
VM_MATRIX_VIRTUALBOX_STORAGE ?= 0
VM_MATRIX_DOCKER_IMAGE ?= novatos-build:latest
VM_MATRIX_VBOX_VM_NAME ?= NovaT_OS-VM-Matrix-Runner-VirtualBox-BIOS
DOCKER ?= docker
INTERRUPT_STRESS_SECONDS ?= 60
SCHEDULER_STRESS_SECONDS ?= 60
ifeq ($(shell test '$(SCHEDULER_STRESS_SECONDS)' -ge 1 2>/dev/null && test '$(SCHEDULER_STRESS_SECONDS)' -le 180 2>/dev/null && echo ok),ok)
else
$(error SCHEDULER_STRESS_SECONDS must be an integer between 1 and 180)
endif
SCHED_TRACE ?= 0

# Compiler flags - add include paths for all subsystems
CFLAGS := $(KERNEL_CFLAGS) \
	-I$(KERNEL_DIR) \
	-I$(KERNEL_DIR)/boot \
	-I$(KERNEL_DIR)/include \
	-I$(KERNEL_DIR)/include/lib \
	-I$(KERNEL_DIR)/include/task \
	-I$(KERNEL_DIR)/include/drivers \
	-I$(KERNEL_DIR)/include/mm \
	-I$(KERNEL_DIR)/include/fs \
	-I$(KERNEL_DIR)/include/exec \
	-I$(KERNEL_DIR)/include/capability \
	-I$(KERNEL_DIR)/include/debug \
	-I$(KERNEL_DIR)/include/arch/x86_64 \
	-I$(MM_DIR) -I$(TASK_DIR) -I$(FS_DIR) -I$(FS_DIR)/btrfs -I$(DRIVERS_DIR) \
	-I$(EXEC_DIR) -I$(LIB_DIR) -I$(INIT_DIR) -I$(ARCH_DIR) -I$(SHELL_DIR) -I$(IPC_DIR)
CFLAGS += -DUSERMODE_TEST=$(USERMODE_TEST)
ifeq ($(SCHED_TRACE),1)
CFLAGS += -DSCHED_TRACE=1
endif
CFLAGS += -DINTERRUPT_TEST=$(INTERRUPT_TEST)
CFLAGS += -DMEMORY_TEST=$(MEMORY_TEST)
CFLAGS += -DSCHEDULER_TEST=$(SCHEDULER_TEST)
CFLAGS += -DSCHEDULER_STRESS_SECONDS=$(SCHEDULER_STRESS_SECONDS)
CFLAGS += -DSTORAGE_ABSENT=$(STORAGE_ABSENT)
CFLAGS += -DSTORAGE_TEST=$(STORAGE_TEST)
CFLAGS += -DUSB_TEST=$(USB_TEST)
CFLAGS += -DBTRFS_TEST=$(BTRFS_TEST)
CFLAGS += -DBTRFS_TRANS_TEST=$(BTRFS_TRANS_TEST)
CFLAGS += -DBTRFS_MUTATE_TEST=$(BTRFS_MUTATE_TEST)
CFLAGS += -DBTRFS_DATA_TEST=$(BTRFS_DATA_TEST)
CFLAGS += -DBTRFS_BENCH_TEST=$(BTRFS_BENCH_TEST)
CFLAGS += -DSTORAGE_CRASH_TEST=$(STORAGE_CRASH_TEST)
CFLAGS += -DVM_STORAGE=$(VM_STORAGE)
CFLAGS += -DVM_STORAGE_TEST=$(VM_STORAGE_TEST)
CFLAGS += -DVM_STORAGE_READONLY=$(VM_STORAGE_READONLY)
CFLAGS += -DVM_TIME_TEST=$(VM_TIME_TEST)
CFLAGS += -DVM_TIME_TEST_RTC_FAULT=$(VM_TIME_TEST_RTC_FAULT)
CFLAGS += -DNET_TEST=$(NET_TEST)
CFLAGS += -DCONCURRENCY_TEST=$(CONCURRENCY_TEST)
CFLAGS += -DTPM_TEST=$(TPM_TEST)
CFLAGS += -DU2_TEST=$(U2_TEST)
ifeq ($(MINIMAL),1)
CFLAGS += -DMINIMAL=1
endif

LDFLAGS := $(LDFLAGS_KERNEL)

# Assembly files (NASM)
# Allow a minimal build for faster iteration: set `MINIMAL=1` when invoking make
MINIMAL ?= 0
EXTRA_MINIMAL_SOURCES ?=
ifeq ($(MINIMAL),1)
ASM_SOURCES := $(ARCH_DIR)/kernel_entry.asm $(ARCH_DIR)/gdt.asm $(ARCH_DIR)/idt.asm $(ARCH_DIR)/syscall.asm
else
ASM_SOURCES := $(ARCH_DIR)/kernel_entry.asm $(ARCH_DIR)/gdt.asm $(ARCH_DIR)/idt.asm $(ARCH_DIR)/syscall.asm
endif
ASM_OBJECTS := $(patsubst %.asm,$(BUILD_DIR)/%_asm.o,$(notdir $(ASM_SOURCES)))

# C source files organized by subsystem
MM_SRCS := $(MM_DIR)/vmm.c $(MM_DIR)/heap.c $(MM_DIR)/paging.c $(MM_DIR)/cow.c \
	$(MM_DIR)/oom_handler.c $(MM_DIR)/vma.c $(MM_DIR)/memtest.c
TASK_SRCS := $(TASK_DIR)/task.c $(TASK_DIR)/signal.c $(TASK_DIR)/sync.c $(TASK_DIR)/ipc.c $(TASK_DIR)/pipe.c \
	$(TASK_DIR)/schedtest.c $(TASK_DIR)/watchdog.c $(TASK_DIR)/concurrencytest.c \
	$(TASK_DIR)/service.c
FS_SRCS := $(FS_DIR)/vfs.c $(FS_DIR)/devfs.c $(FS_DIR)/persist.c \
	$(FS_DIR)/btrfs/btrfs.c $(FS_DIR)/btrfs/btrfs_tree.c $(FS_DIR)/btrfs/btrfs_trans.c \
	$(FS_DIR)/btrfs/btrfs_alloc.c $(FS_DIR)/btrfs/btrfs_pathcopy.c \
	$(FS_DIR)/btrfs/btrfs_commit.c $(FS_DIR)/btrfs/btrfs_mutate.c \
	$(FS_DIR)/btrfs/btrfs_data.c \
	$(FS_DIR)/btrfs/btrfs_selftest.c $(FS_DIR)/btrfs/btrfs_trans_selftest.c \
	$(FS_DIR)/btrfs/btrfs_mutate_selftest.c $(FS_DIR)/btrfs/btrfs_data_selftest.c \
	$(FS_DIR)/btrfs/btrfs_crash_selftest.c $(FS_DIR)/btrfs/btrfs_bench_selftest.c
NET_SRCS := $(NET_DIR)/net.c $(NET_DIR)/ipv6.c $(NET_DIR)/nettest.c
BOOT_SRCS := $(KERNEL_DIR)/boot/measured_boot.c
DRIVER_SRCS := $(DRIVERS_DIR)/ata.c $(DRIVERS_DIR)/ahci.c $(DRIVERS_DIR)/block.c $(DRIVERS_DIR)/block_cache.c \
	$(DRIVERS_DIR)/console.c $(DRIVERS_DIR)/framebuffer.c $(DRIVERS_DIR)/keyboard.c \
	$(DRIVERS_DIR)/keymap.c \
	$(DRIVERS_DIR)/pci.c $(DRIVERS_DIR)/serial.c $(DRIVERS_DIR)/timer.c \
	$(DRIVERS_DIR)/rtc.c $(DRIVERS_DIR)/time.c $(DRIVERS_DIR)/timetest.c \
	$(DRIVERS_DIR)/e1000.c \
	$(DRIVERS_DIR)/acpi.c $(DRIVERS_DIR)/tpm.c $(DRIVERS_DIR)/nvme.c $(DRIVERS_DIR)/storagetest.c \
	$(DRIVERS_DIR)/xhci.c $(DRIVERS_DIR)/usbhid.c $(DRIVERS_DIR)/usbmsc.c \
	$(DRIVERS_DIR)/usbtest.c
EXEC_SRCS := $(EXEC_DIR)/elf.c $(EXEC_DIR)/dynlink.c $(EXEC_DIR)/usermode.c $(EXEC_DIR)/prog_archive.c
LIB_SRCS := $(LIB_DIR)/crypto.c $(LIB_DIR)/debug.c $(LIB_DIR)/panic.c $(LIB_DIR)/string.c \
	$(LIB_DIR)/libc.c
INIT_SRCS := $(INIT_DIR)/kernel.c
ARCH_SRCS := $(ARCH_DIR)/gdt.c $(ARCH_DIR)/idt.c $(ARCH_DIR)/pic.c $(ARCH_DIR)/apic.c $(ARCH_DIR)/tss.c \
	$(ARCH_DIR)/syscall.c
SHELL_SRCS := $(SHELL_DIR)/shell.c
IPC_SRCS := $(IPC_DIR)/capability.c
DEBUG_SRCS := $(DEBUG_DIR)/kgdb.c $(DEBUG_DIR)/kdump.c

ifeq ($(MINIMAL),1)
# Minimal kernel sources. This profile keeps the boot, paging/heap, interrupt,
# timer, storage, VFS and syscall plumbing needed by kernel.c but drops USB,
# networking, the Btrfs/devfs/user-archive bring-up, and every fault-injection
# self-test. -DMINIMAL=1 enables the matching #ifndef MINIMAL guards in
# kernel.c. The profile stops after the front page (see kmain_init) because it
# links the non-interactive shell stub.
	C_SOURCES := \
		$(INIT_DIR)/kernel.c $(INIT_DIR)/panic.c \
		$(ARCH_DIR)/gdt.c $(ARCH_DIR)/idt.c $(ARCH_DIR)/pic.c $(ARCH_DIR)/apic.c \
		$(ARCH_DIR)/tss.c $(ARCH_DIR)/syscall.c \
		$(MM_DIR)/vmm.c $(MM_DIR)/heap.c $(MM_DIR)/paging.c $(MM_DIR)/cow.c \
		$(MM_DIR)/oom_handler.c \
		$(TASK_DIR)/task.c $(TASK_DIR)/signal.c $(TASK_DIR)/sync.c \
		$(TASK_DIR)/ipc.c $(TASK_DIR)/pipe.c $(TASK_DIR)/schedtest.c \
		$(FS_DIR)/vfs.c $(FS_DIR)/devfs.c \
		$(FS_DIR)/btrfs/btrfs.c $(FS_DIR)/btrfs/btrfs_tree.c \
		$(FS_DIR)/btrfs/btrfs_trans.c $(FS_DIR)/btrfs/btrfs_alloc.c \
		$(FS_DIR)/btrfs/btrfs_pathcopy.c \
		$(FS_DIR)/btrfs/btrfs_commit.c \
		$(FS_DIR)/btrfs/btrfs_mutate.c $(FS_DIR)/btrfs/btrfs_data.c \
		$(DRIVERS_DIR)/ata.c $(DRIVERS_DIR)/ahci.c $(DRIVERS_DIR)/block.c \
		$(DRIVERS_DIR)/block_cache.c $(DRIVERS_DIR)/console.c \
		$(DRIVERS_DIR)/framebuffer.c $(DRIVERS_DIR)/keyboard.c \
		$(DRIVERS_DIR)/keymap.c $(DRIVERS_DIR)/pci.c $(DRIVERS_DIR)/serial.c \
		$(DRIVERS_DIR)/timer.c $(DRIVERS_DIR)/rtc.c $(DRIVERS_DIR)/time.c \
		$(DRIVERS_DIR)/acpi.c $(DRIVERS_DIR)/tpm.c \
		$(EXEC_DIR)/elf.c $(EXEC_DIR)/dynlink.c $(EXEC_DIR)/usermode.c \
		$(LIB_DIR)/crypto.c $(LIB_DIR)/debug.c $(LIB_DIR)/string.c \
		$(LIB_DIR)/libc.c \
		$(IPC_DIR)/capability.c $(DEBUG_DIR)/kgdb.c $(DEBUG_DIR)/kdump.c \
		$(SHELL_DIR)/minimal_shell.c $(EXTRA_MINIMAL_SOURCES)
else
C_SOURCES := $(MM_SRCS) $(TASK_SRCS) $(FS_SRCS) $(NET_SRCS) $(BOOT_SRCS) $(DRIVER_SRCS) $(EXEC_SRCS) $(LIB_SRCS) \
	$(INIT_SRCS) $(ARCH_SRCS) $(SHELL_SRCS) $(IPC_SRCS) $(DEBUG_SRCS)
endif

# User programs
USER_PROG_DIR := user_prog
HELLO_ELF := $(BUILD_DIR)/hello
HELLO_EMBED_O := $(BUILD_DIR)/hello_embed.o
MTEST_ELF := $(BUILD_DIR)/mtest
MTEST_EMBED_O := $(BUILD_DIR)/mtest_embed.o
STEST_ELF := $(BUILD_DIR)/stest
STEST_EMBED_O := $(BUILD_DIR)/stest_embed.o
# ld -r -b binary derives symbols from the full input path, so the objcopy
# renames must follow BUILD_DIR (the default 'build' and the interrupt
# profile's 'build/interrupt' produce different symbol names).
HELLO_EMBED_SYMS := $(subst -,_,$(subst /,_,$(HELLO_ELF)))
MTEST_EMBED_SYMS := $(subst -,_,$(subst /,_,$(MTEST_ELF)))
STEST_EMBED_SYMS := $(subst -,_,$(subst /,_,$(STEST_ELF)))

# Static user-program archive packaged in every normal and test image.
USER_ARCHIVE_BIN := $(BUILD_DIR)/user_archive.bin
USER_ARCHIVE_O := $(BUILD_DIR)/user_prog_archive.o
USER_ARCHIVE_SYMS := $(subst .,_,$(subst -,_,$(subst /,_,$(USER_ARCHIVE_BIN))))
# A curated subset is packaged because the BIOS loader stages the kernel in the
# 512 KiB window at 0x20000 below the 0xA0000 video hole (see bootloader/boot.asm).
ifeq ($(U1_TEST),1)
PACKAGED_USER_PROGS := dynhello dynprog dltest shmtest u1fork ld.so libtest.so libdep.so
else ifeq ($(U2_TEST),1)
PACKAGED_USER_PROGS := persist_init editor fileutil fault svcdemo
else ifeq ($(MEMORY_TEST),1)
# Keep the fault-injection image below the BIOS loader's 512 KiB staging limit.
# The memory test runs embedded mtest directly; only retain the tiny packaged
# launch smoke binary instead of the full normal user archive.
PACKAGED_USER_PROGS := u0test
else ifeq ($(SCHEDULER_TEST),1)
# The scheduler profile embeds stest directly. Keep only the tiny packaged
# launch smoke binary so the kernel stays below the BIOS 512 KiB staging limit.
PACKAGED_USER_PROGS := u0test
else ifeq ($(STORAGE_CRASH_TEST),1)
# The crash profile boots directly into the self-test and never launches a
# packaged program; keep the image below the BIOS staging limit.
PACKAGED_USER_PROGS := u0test
else ifeq ($(CONCURRENCY_TEST),1)
# Keep the concurrency profile below the BIOS staging limit as well.
PACKAGED_USER_PROGS := u0test
else ifeq ($(STORAGE_TEST),1)
# The storage self-test boots directly into the kernel test and never launches
# a packaged program; retain only the tiny launch smoke binary.
PACKAGED_USER_PROGS := u0test
else ifeq ($(STORAGE_ABSENT),1)
# The absence profile only proves that the shell starts without storage.
PACKAGED_USER_PROGS := u0test
else ifeq ($(BTRFS_TEST),1)
PACKAGED_USER_PROGS := u0test
else ifeq ($(BTRFS_TRANS_TEST),1)
PACKAGED_USER_PROGS := u0test
else ifeq ($(BTRFS_MUTATE_TEST),1)
PACKAGED_USER_PROGS := u0test
else ifeq ($(BTRFS_DATA_TEST),1)
PACKAGED_USER_PROGS := u0test
else ifeq ($(BTRFS_BENCH_TEST),1)
PACKAGED_USER_PROGS := u0test
else ifeq ($(USB_TEST),1)
PACKAGED_USER_PROGS := u0test
else ifeq ($(TPM_TEST),1)
PACKAGED_USER_PROGS := u0test
else ifeq ($(NET_TEST),1)
PACKAGED_USER_PROGS := u0test
else ifeq ($(INTERRUPT_TEST),1)
PACKAGED_USER_PROGS := u0test
else ifeq ($(VM_TIME_TEST),1)
PACKAGED_USER_PROGS := timecheck
else ifeq ($(VM_STORAGE_TEST),1)
PACKAGED_USER_PROGS := persist_init
else ifeq ($(USERMODE_TEST),1)
# The ring-3 integration profile launches hello and the injected u0test
# binary; omit the other archive entries so the hardened hello image stays
# below the BIOS staging limit.
PACKAGED_USER_PROGS := hello u0test
else
# Keep the normal archive under the BIOS staging limit; test_mmap remains
# available from the separate user_prog build.
PACKAGED_USER_PROGS := hello u0test persist_init timecheck
endif
# Additional static programs requested on the command line:
#   make PACKAGED_USER_PROGS_EXTRA="mytool" ...
# Each name must have a matching user_prog/<name>.c source. The root build also
# forwards the list to user_prog/Makefile as EXTRA_PROGRAMS so arbitrary
# programs are compiled into the same archive build directory.
PACKAGED_USER_PROGS_EXTRA ?=
# Keep the base set and the extras separate so a command-line
# PACKAGED_USER_PROGS override still receives the extra programs.
PACKAGED_USER_PROGS_ALL := $(PACKAGED_USER_PROGS) $(PACKAGED_USER_PROGS_EXTRA)
PACKAGED_USER_BUILD_DIR := $(abspath $(BUILD_DIR))/user-progs

# The normal image loads /bin/hello from the embedded program archive. Memory
# and scheduler profiles embed their dedicated fault-injection program.
ifeq ($(MEMORY_TEST),1)
EMBED_OBJECTS := $(MTEST_EMBED_O)
else ifeq ($(SCHEDULER_TEST),1)
EMBED_OBJECTS := $(STEST_EMBED_O)
else
EMBED_OBJECTS :=
endif

ifeq ($(MINIMAL),1)
STATIC_USER_OBJECTS :=
else
STATIC_USER_OBJECTS := $(USER_ARCHIVE_O)
endif

.PHONY: user_progs
user_progs: $(EMBED_OBJECTS) $(STATIC_USER_OBJECTS)

$(HELLO_ELF): $(USER_PROG_DIR)/hello.c $(USER_PROG_DIR)/libc/libc.c $(USER_PROG_DIR)/libc/libc.h $(USER_PROG_DIR)/Makefile | $(BUILD_DIR)
	@echo "[USER] Building user program: hello"
	@$(MAKE) -C $(USER_PROG_DIR) BUILD_DIR=build hello
	@cp $(USER_PROG_DIR)/build/hello $@

$(HELLO_EMBED_O): $(HELLO_ELF) | $(BUILD_DIR)
	@echo "[EMBED] Embedding hello ELF into kernel image"
	@ld -r -b binary -o $@ $<
	@objcopy --redefine-sym _binary_$(HELLO_EMBED_SYMS)_start=_hello_embed_start --redefine-sym _binary_$(HELLO_EMBED_SYMS)_end=_hello_embed_end $@
	@echo "[EMBED] ✓ hello embedded (_hello_embed_start.._hello_embed_end)"

$(MTEST_ELF): $(USER_PROG_DIR)/mtest.c $(USER_PROG_DIR)/libc/libc.c $(USER_PROG_DIR)/libc/libc.h $(USER_PROG_DIR)/Makefile | $(BUILD_DIR)
	@echo "[USER] Building user program: mtest"
	@$(MAKE) -C $(USER_PROG_DIR) BUILD_DIR=build mtest
	@cp $(USER_PROG_DIR)/build/mtest $@

$(MTEST_EMBED_O): $(MTEST_ELF) | $(BUILD_DIR)
	@echo "[EMBED] Embedding mtest ELF into kernel image"
	@ld -r -b binary -o $@ $<
	@objcopy --redefine-sym _binary_$(MTEST_EMBED_SYMS)_start=_mtest_embed_start --redefine-sym _binary_$(MTEST_EMBED_SYMS)_end=_mtest_embed_end $@
	@echo "[EMBED] ✓ mtest embedded (_mtest_embed_start.._mtest_embed_end)"

$(STEST_ELF): $(USER_PROG_DIR)/stest.c $(USER_PROG_DIR)/libc/libc.c $(USER_PROG_DIR)/libc/libc.h $(USER_PROG_DIR)/Makefile | $(BUILD_DIR)
	@echo "[USER] Building user program: stest"
	@$(MAKE) -C $(USER_PROG_DIR) BUILD_DIR=build stest
	@cp $(USER_PROG_DIR)/build/stest $@

$(STEST_EMBED_O): $(STEST_ELF) | $(BUILD_DIR)
	@echo "[EMBED] Embedding stest ELF into kernel image"
	@ld -r -b binary -o $@ $<
	@objcopy --redefine-sym _binary_$(STEST_EMBED_SYMS)_start=_stest_embed_start --redefine-sym _binary_$(STEST_EMBED_SYMS)_end=_stest_embed_end $@
	@echo "[EMBED] ✓ stest embedded (_stest_embed_start.._stest_embed_end)"

$(USER_ARCHIVE_BIN): Makefile $(USER_PROG_DIR)/Makefile $(USER_PROG_DIR)/libc/libc.c $(USER_PROG_DIR)/libc/libc.h $(wildcard $(USER_PROG_DIR)/*.c) scripts/python/mk-user-archive.py | $(BUILD_DIR)
	@echo "[USER] Building packaged static user programs"
	@$(MAKE) -C $(USER_PROG_DIR) BUILD_DIR='$(PACKAGED_USER_BUILD_DIR)' \
	  U1_TEST='$(U1_TEST)' USERMODE_TEST='$(USERMODE_TEST)' \
	  EXTRA_PROGRAMS='$(PACKAGED_USER_PROGS_EXTRA)' all
	@set -e; \
	 set --; \
	 for prog in $(PACKAGED_USER_PROGS_ALL); do \
	   file='$(PACKAGED_USER_BUILD_DIR)/'$$prog; \
	   test -f "$$file" || { echo "[USER] Missing packaged binary: $$prog" >&2; exit 1; }; \
	   set -- "$$@" -f "$$prog=$$file"; \
	 done; \
	 python3 scripts/python/mk-user-archive.py --output '$@' "$$@"

$(USER_ARCHIVE_O): $(USER_ARCHIVE_BIN) | $(BUILD_DIR)
	@echo "[EMBED] Embedding static user-program archive"
	@ld -r -b binary -o $@ $<
	@objcopy --redefine-sym _binary_$(USER_ARCHIVE_SYMS)_start=_user_archive_start --redefine-sym _binary_$(USER_ARCHIVE_SYMS)_end=_user_archive_end $@
	@echo "[EMBED] ✓ user archive embedded (_user_archive_start.._user_archive_end)"

# Object files - flatten names (like asm objects) to keep pattern rules simple
C_OBJECTS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(C_SOURCES)))

# All object files (includes the selected embedded user program)
ALL_OBJECTS := $(ASM_OBJECTS) $(C_OBJECTS) $(EMBED_OBJECTS) $(STATIC_USER_OBJECTS)

# QEMU configuration (from toolchain.mk)
# Prefer the system QEMU binary to avoid snap/libc conflicts on some hosts
QEMU ?= $(if $(wildcard $(CURDIR)/../qemu/build/qemu-system-x86_64),$(CURDIR)/../qemu/build/qemu-system-x86_64,qemu-system-x86_64)
QEMU_FLAGS := -cpu qemu64 -drive if=ide,media=disk,format=raw,file=$(OS_IMG) -boot c -m 128M
QEMU_FLAGS_NODISPLAY := $(QEMU_FLAGS) -nographic
SMOKE_MEMORY ?= 128M
MEMORY_TEST_MEMORY ?= 64M
MEMORY_TEST_LOW_MEMORY ?= 32M

# Record the environment and toolchain used by each test run.
RECORD_VERSIONS_ENV = QEMU='$(QEMU)' OVMF='$(OVMF)' \
	CC='$(CC)' LD='$(LD)' OBJCOPY='$(OBJCOPY)' AS='$(AS)'
RECORD_VERSIONS = BUILD_DIR='$(BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_INTERRUPT = BUILD_DIR='$(INTERRUPT_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_MEMORY = BUILD_DIR='$(MEMORY_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_SCHEDULER = BUILD_DIR='$(SCHEDULER_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_STORAGE = BUILD_DIR='$(STORAGE_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_STORAGE_TEST = BUILD_DIR='$(STORAGE_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_USB_TEST = BUILD_DIR='$(USB_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_BTRFS_TEST = BUILD_DIR='$(BTRFS_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_BTRFS_TRANS_TEST = BUILD_DIR='$(BTRFS_TRANS_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_BTRFS_MUTATE_TEST = BUILD_DIR='$(BTRFS_MUTATE_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_BTRFS_DATA_TEST = BUILD_DIR='$(BTRFS_DATA_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_BTRFS_BENCH_TEST = BUILD_DIR='$(BTRFS_BENCH_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_BTRFS_REPAIR_TEST = BUILD_DIR='$(BTRFS_REPAIR_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_BTRFS_INTEROP_TEST = BUILD_DIR='$(BTRFS_INTEROP_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_STORAGE_CRASH_TEST = BUILD_DIR='$(STORAGE_CRASH_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_TPM_TEST = BUILD_DIR='$(TPM_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_MEASURED_BOOT_TEST = BUILD_DIR='$(MEASURED_BOOT_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_KVM_TEST = BUILD_DIR='$(KVM_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_VM_MATRIX = BUILD_DIR='$(VM_MATRIX_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_VM_LIFECYCLE = BUILD_DIR='$(VM_LIFECYCLE_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_VM_STORAGE = BUILD_DIR='$(VM_STORAGE_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_VM_TIME = BUILD_DIR='$(VM_TIME_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_NET = BUILD_DIR='$(NET_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_CONCURRENCY = BUILD_DIR='$(CONCURRENCY_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_U1 = BUILD_DIR='$(U1_TEST_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh
RECORD_VERSIONS_VM_USERLAND = BUILD_DIR='$(VM_USERLAND_BUILD_DIR)' $(RECORD_VERSIONS_ENV) \
	bash $(SCRIPTS_SH_DIR)/record-versions.sh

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

# T0 Secure Boot: sign the kernel image and render the public key the loader
# compiles in. PKCS#1 v1.5 is deterministic, so the same key and image produce
# the same blob. The signature is detached and shipped next to the kernel.
$(TRUSTED_KEY_HEADER): $(SECUREBOOT_KEY) $(SIGN_TOOL) | $(BUILD_DIR)
	@echo "[SIGN] Rendering trusted kernel key header from $(SECUREBOOT_KEY)"
	@python3 $(SIGN_TOOL) pubkey-header --key '$(SECUREBOOT_KEY)' --out '$@'

$(KERNEL_SIG): $(KERNEL_BIN) $(SECUREBOOT_KEY) $(SIGN_TOOL) | $(BUILD_DIR)
	@echo "[SIGN] Signing kernel image: $@"
	@python3 $(SIGN_TOOL) sign --key '$(SECUREBOOT_KEY)' \
	  --input '$(KERNEL_BIN)' --output '$@'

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

# Verify that local C/C-header includes resolve in the current layout.
.PHONY: headers-check
headers-check:
	@python3 scripts/python/check_kernel_headers.py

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

$(BUILD_DIR)/%.o: $(NET_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(DRIVERS_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(IPC_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@
	@echo "[CC] ✓ Compiled successfully"

$(BUILD_DIR)/%.o: $(KERNEL_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(KERNEL_DIR)/boot/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/%.o: $(DEBUG_DIR)/%.c | $(BUILD_DIR)
	@echo "[CC] Compiling: $<"
	@$(CC) $(CFLAGS) -c $< -o $@
	@echo "[CC] ✓ Compiled successfully"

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
	@TEST_TARGET='$(if $(TEST_TARGET),$(TEST_TARGET),smoke-test)' $(RECORD_VERSIONS)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' IMAGE_SIZE_SECTORS='$(IMAGE_SIZE_SECTORS)' SMOKE_MEMORY='$(SMOKE_MEMORY)' REQUIRE_USERMODE='$(USERMODE_TEST)' REQUIRE_U0='$(REQUIRE_U0)' QEMU='$(QEMU)' bash $(SCRIPTS_SH_DIR)/smoke-test.sh

bootloader-test: $(OS_IMG)
	@TEST_TARGET=bootloader-test $(RECORD_VERSIONS)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' KERNEL_BIN='$(KERNEL_BIN)' QEMU='$(QEMU)' bash $(SCRIPTS_SH_DIR)/bootloader-test.sh

# Host-side ACPI fixture test: validates the RSDP/RSDT/XSDT/MADT/TPM2/HPET
# parser and requires malformed tables to be rejected.
.PHONY: acpi-test
acpi-test:
	@TEST_TARGET=acpi-test $(RECORD_VERSIONS)
	@BUILD_DIR='$(BUILD_DIR)' CC='$(CC)' bash $(SCRIPTS_SH_DIR)/acpi-test.sh

# Boot the same image on the SeaBIOS pc and q35 machine types and require ACPI
# platform discovery plus a complete PCI listing (including pci-testdev).
.PHONY: platform-test
platform-test: $(OS_IMG)
	@TEST_TARGET=platform-test $(RECORD_VERSIONS)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/platform-test.sh

# Interrupt, exception, timer, and keyboard release test. Rebuilds with the
# boot-time self-test enabled and boots both the PIT (pc) and LAPIC-timer
# (q35) profiles, injects keystrokes through the QEMU monitor, and holds the
# timer stress window open for INTERRUPT_STRESS_SECONDS.
.PHONY: interrupt-test
interrupt-test:
	@$(MAKE) BUILD_DIR='$(INTERRUPT_BUILD_DIR)' INTERRUPT_TEST=1 all
	@TEST_TARGET=interrupt-test $(RECORD_VERSIONS_INTERRUPT)
	@BUILD_DIR='$(INTERRUPT_BUILD_DIR)' OS_IMG='$(INTERRUPT_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' INTERRUPT_STRESS_SECONDS='$(INTERRUPT_STRESS_SECONDS)' bash $(SCRIPTS_SH_DIR)/interrupt-test.sh

# K0 memory-hardening fault-injection test. Rebuilds in a dedicated tree with
# MEMORY_TEST=1, runs the kernel allocator and heap-failure self-tests, then
# boots the embedded ring-3 mtest program and requires invalid-fault, NX/W^X,
# duplicate-release, controlled-OOM, CoW-OOM, post-OOM reclamation, and shell
# survival markers at 64 MiB and 32 MiB with no panic.
.PHONY: memory-test
memory-test:
	@$(MAKE) BUILD_DIR='$(MEMORY_BUILD_DIR)' MEMORY_TEST=1 all
	@TEST_TARGET=memory-test $(RECORD_VERSIONS_MEMORY)
	@BUILD_DIR='$(MEMORY_BUILD_DIR)' OS_IMG='$(MEMORY_BUILD_DIR)/os.img' QEMU='$(QEMU)' MEMORY_TEST_MEMORY='$(MEMORY_TEST_MEMORY)' MEMORY_TEST_LOW_MEMORY='$(MEMORY_TEST_LOW_MEMORY)' bash $(SCRIPTS_SH_DIR)/memory-test.sh

# K1 scheduler test. Rebuilds with SCHEDULER_TEST=1, asserts the picker and
# sleep-deadline logic before tasks start, then runs the embedded ring-3 stest
# (nanosleep timing and equal-priority interleaving) and holds the VM open for
# a short stress window.
.PHONY: scheduler-test
scheduler-test:
	@$(MAKE) BUILD_DIR='$(SCHEDULER_BUILD_DIR)' SCHEDULER_TEST=1 all
	@TEST_TARGET=scheduler-test $(RECORD_VERSIONS_SCHEDULER)
	@BUILD_DIR='$(SCHEDULER_BUILD_DIR)' OS_IMG='$(SCHEDULER_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' SCHEDULER_STRESS_SECONDS='$(SCHEDULER_STRESS_SECONDS)' bash $(SCRIPTS_SH_DIR)/scheduler-test.sh

# K1 optional-storage boot. A BIOS-visible virtio disk provides boot media while
# no IDE device is exposed; the kernel has no virtio block driver and reports
# storage unavailable while still reaching the shell.
.PHONY: storage-absent-test
storage-absent-test:
	@$(MAKE) BUILD_DIR='$(STORAGE_BUILD_DIR)' STORAGE_ABSENT=1 all
	@TEST_TARGET=storage-absent-test $(RECORD_VERSIONS_STORAGE)
	@BUILD_DIR='$(STORAGE_BUILD_DIR)' OS_IMG='$(STORAGE_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/storage-absent-test.sh

# K2a storage transport test. Rebuilds with STORAGE_TEST=1, attaches a
# deterministic fixture as the second IDE/SATA drive, and boots `pc` (ATA PIO
# and bus-master DMA) and `q35` (AHCI). The kernel self-test must read the
# fixture, exercise the transport and block cache, and write the scratch
# region; the host then verifies the image.
.PHONY: storage-test
storage-test:
	@$(MAKE) BUILD_DIR='$(STORAGE_TEST_BUILD_DIR)' STORAGE_TEST=1 all
	@TEST_TARGET=storage-test $(RECORD_VERSIONS_STORAGE_TEST)
	@BUILD_DIR='$(STORAGE_TEST_BUILD_DIR)' OS_IMG='$(STORAGE_TEST_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/storage-test.sh

# K2b xHCI test. Rebuilds with USB_TEST=1 and boots `q35` with qemu-xhci, a
# USB keyboard and a USB mass-storage fixture under `-nodefaults`. Phase 2
# asserts controller bring-up, root-port enumeration of both devices, boot-
# protocol HID keyboard input reaching the shell, a clean boot and an untouched
# fixture; later phases extend the required markers to report-protocol HID and
# BOT/SCSI I/O.
.PHONY: usb-test
usb-test:
	@$(MAKE) BUILD_DIR='$(USB_TEST_BUILD_DIR)' USB_TEST=1 all
	@TEST_TARGET=usb-test $(RECORD_VERSIONS_USB_TEST)
	@BUILD_DIR='$(USB_TEST_BUILD_DIR)' OS_IMG='$(USB_TEST_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/usb-test.sh

# F1 concurrency/error-path gate. Rebuilds with CONCURRENCY_TEST=1 and boots
# q35 with AHCI storage, xHCI (hub, HID keyboard, USB mass storage) and e1000;
# separate kernel tasks drive storage, cache, USB, network echo and pings while
# the host injects keyboard input and UDP echo traffic under the watchdog.
.PHONY: concurrency-test
concurrency-test:
	@$(MAKE) BUILD_DIR='$(CONCURRENCY_BUILD_DIR)' CONCURRENCY_TEST=1 all
	@TEST_TARGET=concurrency-test $(RECORD_VERSIONS_CONCURRENCY)
	@BUILD_DIR='$(CONCURRENCY_BUILD_DIR)' OS_IMG='$(CONCURRENCY_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/concurrency-test.sh

# F1 host-side Btrfs diagnostic. Runs the same extent-tree/allocator walk the
# Btrfs gates use against an existing image (read-only; never modifies it).
BTRFS_FSCK_IMAGE ?=
.PHONY: btrfs-fsck
btrfs-fsck:
	@BTRFS_FSCK_IMAGE='$(BTRFS_FSCK_IMAGE)' bash $(SCRIPTS_SH_DIR)/btrfs-fsck.sh

# F3 conservative repair: recompute one structurally valid metadata checksum
# after full-copy verification; refuses anything else without modifying the image.
.PHONY: btrfs-repair
btrfs-repair:
	@BTRFS_FSCK_IMAGE='$(BTRFS_FSCK_IMAGE)' bash $(SCRIPTS_SH_DIR)/btrfs-fsck.sh --repair

.PHONY: btrfs-repair-test
btrfs-repair-test:
	@TEST_TARGET=btrfs-repair-test $(RECORD_VERSIONS_BTRFS_REPAIR_TEST)
	@BUILD_DIR='$(BTRFS_REPAIR_TEST_BUILD_DIR)' \
	  bash $(SCRIPTS_SH_DIR)/btrfs-repair-test.sh

# F3 interoperability-boundary gate. Deterministic fixture/layout checks plus
# btrfs-progs boundary checks when the host has btrfs/mkfs.btrfs available.
.PHONY: btrfs-interop-test
btrfs-interop-test:
	@TEST_TARGET=btrfs-interop-test $(RECORD_VERSIONS_BTRFS_INTEROP_TEST)
	@BUILD_DIR='$(BTRFS_INTEROP_TEST_BUILD_DIR)' \
	  BTRFS_PROGS_DIR='$(BTRFS_PROGS_DIR)' \
	  BTRFS_INTEROP_REQUIRE_TOOLS='$(BTRFS_INTEROP_REQUIRE_TOOLS)' \
	  bash $(SCRIPTS_SH_DIR)/btrfs-interop-test.sh

# S0 Btrfs read-path test. Rebuilds with BTRFS_TEST=1 and boots q35/AHCI with
# one valid fixture plus four fault-injected images. The kernel mounts the
# valid filesystem, exercises ls/cat/stat, checksums, seek and hole reads, and
# requires every fault variant to be rejected without a panic. The host also
# verifies that the read-only fixtures are byte-identical after the boot.
.PHONY: btrfs-test
btrfs-test:
	@$(MAKE) BUILD_DIR='$(BTRFS_TEST_BUILD_DIR)' BTRFS_TEST=1 all
	@TEST_TARGET=btrfs-test $(RECORD_VERSIONS_BTRFS_TEST)
	@BUILD_DIR='$(BTRFS_TEST_BUILD_DIR)' OS_IMG='$(BTRFS_TEST_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/btrfs-test.sh

# S1 Btrfs journal test. Rebuilds with BTRFS_TRANS_TEST=1 and boots the same
# q35/AHCI profile three times against one disposable image. The first boot
# stops after the journal commit point; the host kills QEMU and verifies the
# targets are untouched. The second boot must replay the transaction before
# mounting, then prove commit and abort semantics, and the third must recover
# from a torn newest header via the previous commit.
.PHONY: btrfs-trans-test
btrfs-trans-test:
	@$(MAKE) BUILD_DIR='$(BTRFS_TRANS_TEST_BUILD_DIR)' BTRFS_TRANS_TEST=1 all
	@TEST_TARGET=btrfs-trans-test $(RECORD_VERSIONS_BTRFS_TRANS_TEST)
	@BUILD_DIR='$(BTRFS_TRANS_TEST_BUILD_DIR)' OS_IMG='$(BTRFS_TRANS_TEST_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/btrfs-trans-test.sh

# S2 Btrfs tree-mutation test. Rebuilds with BTRFS_MUTATE_TEST=1 and boots a
# disposable writable fixture. The kernel creates files and a directory, forces
# a leaf split, renames and unlinks entries, remounts the same image, and must
# observe the persisted state plus the untouched S0 files. The host then checks
# the superblock generation and journal state and boots a second time to prove
# the state survives another cold boot.
.PHONY: btrfs-mutate-test
btrfs-mutate-test:
	@$(MAKE) BUILD_DIR='$(BTRFS_MUTATE_TEST_BUILD_DIR)' BTRFS_MUTATE_TEST=1 all
	@TEST_TARGET=btrfs-mutate-test $(RECORD_VERSIONS_BTRFS_MUTATE_TEST)
	@BUILD_DIR='$(BTRFS_MUTATE_TEST_BUILD_DIR)' OS_IMG='$(BTRFS_MUTATE_TEST_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/btrfs-mutate-test.sh

# S3 Btrfs data-path test. Rebuilds with BTRFS_DATA_TEST=1 and boots the
# disposable writable fixture three times. Boot 1 writes and fsyncs a file, then
# stops exactly at the journal commit point; the host kills QEMU and checks that
# the on-disk tree still describes the old data. Boot 2 replays the committed
# transaction, appends, truncates and remounts, and boot 3 verifies the final
# data and checksums after a cold boot.
.PHONY: btrfs-data-test
btrfs-data-test:
	@$(MAKE) BUILD_DIR='$(BTRFS_DATA_TEST_BUILD_DIR)' BTRFS_DATA_TEST=1 all
	@TEST_TARGET=btrfs-data-test $(RECORD_VERSIONS_BTRFS_DATA_TEST)
	@BUILD_DIR='$(BTRFS_DATA_TEST_BUILD_DIR)' OS_IMG='$(BTRFS_DATA_TEST_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/btrfs-data-test.sh

# F3 Btrfs throughput/latency benchmark. Rebuilds with BTRFS_BENCH_TEST=1 and
# boots the disposable writable fixture under TCG; runs the KVM profile too when
# the host exposes a usable /dev/kvm and otherwise records a documented skip.
.PHONY: btrfs-bench-test
btrfs-bench-test:
	@$(MAKE) BUILD_DIR='$(BTRFS_BENCH_TEST_BUILD_DIR)' BTRFS_BENCH_TEST=1 all
	@TEST_TARGET=btrfs-bench-test $(RECORD_VERSIONS_BTRFS_BENCH_TEST)
	@BUILD_DIR='$(BTRFS_BENCH_TEST_BUILD_DIR)' OS_IMG='$(BTRFS_BENCH_TEST_BUILD_DIR)/os.img' \
	  QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  BTRFS_BENCH_REQUIRE_KVM='$(BTRFS_BENCH_REQUIRE_KVM)' \
	  bash $(SCRIPTS_SH_DIR)/btrfs-bench-test.sh

# S4 durability / G6 storage crash test. Rebuilds with STORAGE_CRASH_TEST=1 and
# drives a multi-boot power-loss matrix over disposable writable fixtures:
# create/read/update/reboot, interruptions before and after the journal commit
# point, a torn newest journal header, and safe rejection of corrupt superblock,
# data, and metadata tree blocks. Every injected failure has a defined recovery
# and the host checks the on-disk image between boots.
.PHONY: storage-crash-test
storage-crash-test:
	@$(MAKE) BUILD_DIR='$(STORAGE_CRASH_TEST_BUILD_DIR)' STORAGE_CRASH_TEST=1 all
	@TEST_TARGET=storage-crash-test $(RECORD_VERSIONS_STORAGE_CRASH_TEST)
	@BUILD_DIR='$(STORAGE_CRASH_TEST_BUILD_DIR)' OS_IMG='$(STORAGE_CRASH_TEST_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/storage-crash-test.sh

# T1 TPM 2.0 integration. Boots once without a device and then exercises the
# TIS and CRB transports against fresh swtpm state.
.PHONY: tpm-test
tpm-test:
	@$(MAKE) BUILD_DIR='$(TPM_TEST_BUILD_DIR)' TPM_TEST=1 all
	@TEST_TARGET=tpm-test $(RECORD_VERSIONS_TPM_TEST)
	@BUILD_DIR='$(TPM_TEST_BUILD_DIR)' OS_IMG='$(TPM_TEST_BUILD_DIR)/os.img' QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' bash $(SCRIPTS_SH_DIR)/tpm-test.sh

# T0 Secure Boot gate. The build signs the kernel with the project key and
# compiles the matching public key into the loader; the loader verifies the
# kernel before handoff. The test boots the signed image, then requires the
# loader to reject a missing, truncated, mismatched, or foreign-key signature.
.PHONY: secureboot-test
secureboot-test: $(UEFI_IMG) $(KERNEL_SIG) $(TRUSTED_KEY_HEADER)
	@TEST_TARGET=secureboot-test $(RECORD_VERSIONS)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(UEFI_IMG)' KERNEL_BIN='$(KERNEL_BIN)' \
	  KERNEL_SIG='$(KERNEL_SIG)' UEFI_APP='$(UEFI_APP)' \
	  SIGN_TOOL='$(SIGN_TOOL)' SECUREBOOT_KEY='$(SECUREBOOT_KEY)' \
	  QEMU='$(QEMU)' OVMF='$(OVMF)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  bash $(SCRIPTS_SH_DIR)/secureboot-test.sh

# Build the EFI application. The loader is compiled as an ELF object and converted
# to PE/COFF with objcopy; fix-efi-object-relocs.py then repairs the section
# relocations and addends that objcopy drops. `-x` is required: without it,
# binutils >= 2.45 rejects section-symbol relocations with
# "reloc against a non-existent symbol index". The global transition symbols the
# fixer needs survive `-x`.
#
# $(1) = output .efi path
# $(2) = UEFI_TEST_MAP_FAULT id, also used to keep intermediate files apart
define BUILD_UEFI_APP
set -e; \
 kernel_bytes=$$(wc -c < '$(KERNEL_BIN)'); \
 kernel_memory_end=$$($(NM) -n '$(KERNEL_ELF)' | awk '$$3 == "__kernel_end" { print $$1; exit }'); \
 kernel_entry=$$($(NM) -n '$(KERNEL_ELF)' | awk '$$3 == "_start" { print $$1; exit }'); \
 test -n "$$kernel_memory_end" && test -n "$$kernel_entry"; \
 if [ "$$((0x$$kernel_memory_end))" -gt "$$(($(UEFI_IMAGE_BASE)))" ]; then \
   echo "[UEFI] ERROR: kernel ends at 0x$$kernel_memory_end, above the loader image base $(UEFI_IMAGE_BASE)"; \
   echo "[UEFI] Raise UEFI_IMAGE_BASE so the loader does not overlap the kernel."; \
   exit 1; \
 fi; \
 mkdir -p '$(dir $(1))'; \
 echo "[UEFI] Compiling x86-64 EFI application ($(1))"; \
 $(HOST_CC) -m64 -mabi=ms -mno-red-zone -ffreestanding -fshort-wchar \
   -fno-stack-protector -fno-builtin -fpie \
   -fno-asynchronous-unwind-tables -fno-unwind-tables -Wall -Wextra -I. -I'$(BUILD_DIR)' \
   -DKERNEL_IMAGE_SIZE=$$kernel_bytes \
   -DKERNEL_MEMORY_END=0x$$kernel_memory_end \
   -DKERNEL_ENTRY=0x$$kernel_entry \
   -DUEFI_TEST_STALE_KEY=$(UEFI_TEST_STALE_KEY) \
   -DUEFI_TEST_MAP_FAULT=$(2) \
   -c bootloader/uefi_loader.c -o '$(BUILD_DIR)/uefi_loader_$(2).elfobj'; \
 $(HOST_OBJCOPY) -x -O pe-x86-64 --remove-section=.comment \
   --remove-section=.note.GNU-stack --remove-section=.note.gnu.property \
   '$(BUILD_DIR)/uefi_loader_$(2).elfobj' \
   '$(BUILD_DIR)/uefi_loader_$(2).obj'; \
 python3 scripts/python/fix-efi-object-relocs.py \
   '$(BUILD_DIR)/uefi_loader_$(2).elfobj' '$(BUILD_DIR)/uefi_loader_$(2).obj'; \
 $(HOST_LD) -mi386pep --subsystem 10 --image-base $(UEFI_IMAGE_BASE) -e efi_main \
   -o '$(1)' '$(BUILD_DIR)/uefi_loader_$(2).obj'; \
 python3 scripts/python/finalize-efi-image.py '$(1)'
endef

$(UEFI_APP): $(KERNEL_BIN) $(TRUSTED_KEY_HEADER) bootloader/uefi_loader.c \
	kernel/boot/boot_contract.h kernel/boot/tcg2_eventlog.h \
	scripts/python/fix-efi-object-relocs.py scripts/python/finalize-efi-image.py \
	Makefile | $(BUILD_DIR)
	@$(call BUILD_UEFI_APP,$@,0)

$(UEFI_IMG): $(UEFI_APP) $(KERNEL_BIN) $(KERNEL_SIG) scripts/python/create-uefi-image.py
	@echo "[UEFI] Creating FAT removable-media image: $@"
	@python3 scripts/python/create-uefi-image.py \
	  '$(UEFI_APP)' '$(KERNEL_BIN)' '$(KERNEL_SIG)' '$@'

# Fault-injected loader variants exercised by `make uefi-map-test`. Faults 1
# and 2 must be rejected; fault 3 mutates the map and must recover via the
# ExitBootServices retry path.
UEFI_MAP_FAULTS := 1 2 3
UEFI_MAP_FAULT_IMAGES := $(foreach fault,$(UEFI_MAP_FAULTS),$(BUILD_DIR)/os-uefi-mapfault-$(fault).img)

$(BUILD_DIR)/os-uefi-mapfault-%.img: $(KERNEL_BIN) $(KERNEL_SIG) \
	$(TRUSTED_KEY_HEADER) bootloader/uefi_loader.c \
	kernel/boot/boot_contract.h kernel/boot/tcg2_eventlog.h \
	scripts/python/fix-efi-object-relocs.py \
	scripts/python/finalize-efi-image.py scripts/python/create-uefi-image.py \
	Makefile | $(BUILD_DIR)
	@echo "[UEFI] Building map-fault loader variant $*"
	@$(call BUILD_UEFI_APP,$(BUILD_DIR)/uefi-mapfault-$*.efi,$*)
	@python3 scripts/python/create-uefi-image.py \
	  '$(BUILD_DIR)/uefi-mapfault-$*.efi' '$(KERNEL_BIN)' '$(KERNEL_SIG)' '$@'

.PHONY: uefi-map-test
uefi-map-test: $(UEFI_MAP_FAULT_IMAGES)
	@TEST_TARGET=uefi-map-test $(RECORD_VERSIONS)
	@BUILD_DIR='$(BUILD_DIR)' QEMU='$(QEMU)' OVMF='$(OVMF)' \
	  SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  bash $(SCRIPTS_SH_DIR)/uefi-map-test.sh

.PHONY: uefi-image uefi-smoke-test
uefi-image: $(UEFI_IMG)

uefi-smoke-test: $(UEFI_IMG)
	@TEST_TARGET=uefi-smoke-test $(RECORD_VERSIONS)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(UEFI_IMG)' QEMU='$(QEMU)' \
	  OVMF='$(OVMF)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  bash $(SCRIPTS_SH_DIR)/uefi-smoke-test.sh

.PHONY: measured-boot-test
measured-boot-test:
	@$(MAKE) BUILD_DIR='$(MEASURED_BOOT_TEST_BUILD_DIR)' uefi-image
	@TEST_TARGET=measured-boot-test $(RECORD_VERSIONS_MEASURED_BOOT_TEST)
	@BUILD_DIR='$(MEASURED_BOOT_TEST_BUILD_DIR)' \
	  OS_IMG='$(MEASURED_BOOT_TEST_BUILD_DIR)/os-uefi.img' \
	  QEMU='$(QEMU)' OVMF='$(OVMF)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  bash $(SCRIPTS_SH_DIR)/measured-boot-test.sh

# H2 KVM profile. Boots the BIOS and UEFI images with QEMU's KVM accelerator
# when the host exposes a usable /dev/kvm, and records a documented skip when
# it does not. KVM_REQUIRE=1 turns a missing device into a failure.
.PHONY: kvm-test
kvm-test: $(OS_IMG) $(UEFI_IMG)
	@TEST_TARGET=kvm-test $(RECORD_VERSIONS_KVM_TEST)
	@BUILD_DIR='$(KVM_TEST_BUILD_DIR)' OS_IMG='$(OS_IMG)' UEFI_IMG='$(UEFI_IMG)' \
	  QEMU='$(QEMU)' OVMF='$(OVMF)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  KVM_CPU='$(KVM_CPU)' KVM_REQUIRE='$(KVM_REQUIRE)' \
	  KVM_REQUIRE_UEFI='$(KVM_REQUIRE_UEFI)' \
	  KVM_TIMEOUT_SECONDS='$(KVM_TIMEOUT_SECONDS)' \
	  bash $(SCRIPTS_SH_DIR)/kvm-test.sh

# H2 VM matrix. Runs every named VM profile this host can host (TCG, swtpm,
# KVM, VirtualBox), records PASS/FAIL/SKIP per profile, and writes the evidence
# summary to $(VM_MATRIX_BUILD_DIR)/log/vm-matrix.txt. Profiles that need a
# missing host facility are skipped, not failed.
.PHONY: vm-matrix-test
vm-matrix-test: $(OS_IMG) $(UEFI_IMG)
	@TEST_TARGET=vm-matrix-test $(RECORD_VERSIONS_VM_MATRIX)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' UEFI_IMG='$(UEFI_IMG)' \
	  VM_MATRIX_BUILD_DIR='$(VM_MATRIX_BUILD_DIR)' \
	  QEMU='$(QEMU)' OVMF='$(OVMF)' SWTPM='$(SWTPM)' \
	  VBOXMANAGE='$(VBOXMANAGE)' VDI_PATH='$(VDI_PATH)' \
	  VBOX_VM_NAME='$(VBOX_VM_NAME)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  VM_MATRIX_VBOX_VM_NAME='$(VM_MATRIX_VBOX_VM_NAME)' \
	  KVM_CPU='$(KVM_CPU)' KVM_REQUIRE='$(KVM_REQUIRE)' \
	  KVM_REQUIRE_UEFI='$(KVM_REQUIRE_UEFI)' \
	  KVM_TIMEOUT_SECONDS='$(KVM_TIMEOUT_SECONDS)' \
	  VM_MATRIX_PROFILES='$(VM_MATRIX_PROFILES)' \
	  VM_MATRIX_VIRTUALBOX_STORAGE='$(VM_MATRIX_VIRTUALBOX_STORAGE)' \
	  VM_MATRIX_DOCKER_IMAGE='$(VM_MATRIX_DOCKER_IMAGE)' DOCKER='$(DOCKER)' \
	  bash $(SCRIPTS_SH_DIR)/vm-matrix-test.sh

# G11 VM lifecycle: guest-initiated reboot/shutdown on pc and q35, plus
# framebuffer/storage/TPM-absence fallback checks. No physical-hardware claims.
.PHONY: vm-lifecycle-test
vm-lifecycle-test: $(OS_IMG)
	@TEST_TARGET=vm-lifecycle-test $(RECORD_VERSIONS_VM_LIFECYCLE)
	@BUILD_DIR='$(VM_LIFECYCLE_BUILD_DIR)' OS_IMG='$(OS_IMG)' \
	  QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  MAKE='$(MAKE)' bash $(SCRIPTS_SH_DIR)/vm-lifecycle-test.sh

# S5/G12 VM persistent data volume. The OS remains on the boot image; a second
# raw IDE disk carries NovaT-extended Btrfs and is auto-mounted at /persist.
.PHONY: vm-storage-test
vm-storage-test:
	@$(MAKE) BUILD_DIR='$(VM_STORAGE_TEST_BUILD_DIR)' VM_STORAGE=1 VM_STORAGE_TEST=1 \
	  OS_IMG='$(VM_STORAGE_TEST_BUILD_DIR)/os.img' all
	@TEST_TARGET=vm-storage-test $(RECORD_VERSIONS_VM_STORAGE)
	@BUILD_DIR='$(VM_STORAGE_TEST_BUILD_DIR)' \
	  OS_IMG='$(VM_STORAGE_TEST_BUILD_DIR)/os.img' QEMU='$(QEMU)' \
	  SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  bash $(SCRIPTS_SH_DIR)/vm-storage-test.sh

# P5/G13 guest clock: normal image plus an invalid-RTC fault-injection image.
# Both profiles boot QEMU; the normal image runs on pc and q35.
.PHONY: vm-time-test
vm-time-test:
	@$(MAKE) BUILD_DIR='$(VM_TIME_TEST_BUILD_DIR)/guest' VM_TIME_TEST=1 \
	  OS_IMG='$(VM_TIME_TEST_BUILD_DIR)/guest/os.img' all
	@$(MAKE) BUILD_DIR='$(VM_TIME_TEST_BUILD_DIR)/no-rtc' VM_TIME_TEST=1 \
	  VM_TIME_TEST_RTC_FAULT=1 \
	  OS_IMG='$(VM_TIME_TEST_BUILD_DIR)/no-rtc/os.img' all
	@TEST_TARGET=vm-time-test $(RECORD_VERSIONS_VM_TIME)
	@BUILD_DIR='$(VM_TIME_TEST_BUILD_DIR)' \
	  GUEST_IMG='$(VM_TIME_TEST_BUILD_DIR)/guest/os.img' \
	  NO_RTC_IMG='$(VM_TIME_TEST_BUILD_DIR)/no-rtc/os.img' \
	  QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  bash $(SCRIPTS_SH_DIR)/vm-time-test.sh

# G14 VM networking: e1000 on pc and q35 with QEMU user-mode networking. The
# guest self-test also waits for a host-originated UDP echo via hostfwd.
.PHONY: vm-network-test
vm-network-test:
	@$(MAKE) BUILD_DIR='$(NET_TEST_BUILD_DIR)' NET_TEST=1 \
	  OS_IMG='$(NET_TEST_BUILD_DIR)/os.img' all
	@$(MAKE) BUILD_DIR='$(NET_TEST_BUILD_DIR)/no-test' NET_TEST=0 \
	  OS_IMG='$(NET_TEST_BUILD_DIR)/no-test/os.img' all
	@TEST_TARGET=vm-network-test $(RECORD_VERSIONS_NET)
	@BUILD_DIR='$(NET_TEST_BUILD_DIR)' \
	  OS_IMG='$(NET_TEST_BUILD_DIR)/os.img' \
	  NO_TEST_IMG='$(NET_TEST_BUILD_DIR)/no-test/os.img' \
	  QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  bash $(SCRIPTS_SH_DIR)/vm-network-test.sh

# U1 bootstrap gate: package and launch a self-contained ET_DYN image whose
# DT_RELA table includes R_X86_64_RELATIVE.
.PHONY: u1-test
u1-test:
	@$(MAKE) BUILD_DIR='$(U1_TEST_BUILD_DIR)' U1_TEST=1 OS_IMG='$(U1_TEST_BUILD_DIR)/os.img' all
	@TEST_TARGET=u1-test $(RECORD_VERSIONS_U1)
	@BUILD_DIR='$(U1_TEST_BUILD_DIR)' OS_IMG='$(U1_TEST_BUILD_DIR)/os.img' \
	  QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  bash $(SCRIPTS_SH_DIR)/u1-test.sh

# U2 console userland gate: shell file management, editor/copy across execs and
# cold boot, plus recovery-shell checks with missing/rejected persistent media.
.PHONY: vm-userland-test
vm-userland-test:
	@$(MAKE) BUILD_DIR='$(VM_USERLAND_BUILD_DIR)' U2_TEST=1 VM_STORAGE=1 \
	  VM_STORAGE_TEST=1 OS_IMG='$(VM_USERLAND_BUILD_DIR)/os.img' all
	@$(MAKE) BUILD_DIR='$(VM_USERLAND_BUILD_DIR)/readonly' U2_TEST=1 \
	  VM_STORAGE=1 VM_STORAGE_TEST=1 VM_STORAGE_READONLY=1 \
	  OS_IMG='$(VM_USERLAND_BUILD_DIR)/readonly/os.img' all
	@TEST_TARGET=vm-userland-test $(RECORD_VERSIONS_VM_USERLAND)
	@BUILD_DIR='$(VM_USERLAND_BUILD_DIR)' OS_IMG='$(VM_USERLAND_BUILD_DIR)/os.img' \
	  READONLY_OS_IMG='$(VM_USERLAND_BUILD_DIR)/readonly/os.img' \
	  QEMU='$(QEMU)' SMOKE_MEMORY='$(SMOKE_MEMORY)' \
	  bash $(SCRIPTS_SH_DIR)/vm-userland-test.sh

.PHONY: vm-release-test
vm-release-test:
	@$(MAKE) BUILD_DIR='$(VM_RELEASE_BUILD_DIR)' VM_STORAGE=1 VM_STORAGE_TEST=1 \
	  uefi-image
	@TEST_TARGET=vm-release-test BUILD_DIR='$(VM_RELEASE_BUILD_DIR)' \
	  $(RECORD_VERSIONS_ENV) bash $(SCRIPTS_SH_DIR)/record-versions.sh
	@VM_RELEASE_BUILD_DIR='$(VM_RELEASE_BUILD_DIR)' QEMU='$(QEMU)' \
	  OVMF='$(OVMF)' bash $(SCRIPTS_SH_DIR)/vm-release-test.sh

.PHONY: build-log
build-log:
	@mkdir -p $(BUILD_DIR)/log
	@echo "[BUILD-LOG] Running build and writing log to $(BUILD_DIR)/log/build.log"
	@$(MAKE) all 2>&1 | tee $(BUILD_DIR)/log/build.log

# Record build provenance (QEMU/OVMF/toolchain versions) in build/log/versions.txt.
.PHONY: versions
versions:
	@TEST_TARGET='$(if $(TEST_TARGET),$(TEST_TARGET),manual)' $(RECORD_VERSIONS)

# Regenerate the release toolchain lock. Run only inside the pinned build image.
.PHONY: toolchain-lock
toolchain-lock:
	@if [ ! -r "$${NOVATOS_APT_SNAPSHOT_FILE:-/etc/novatos/apt-snapshot}" ]; then \
	  echo "[toolchain] ERROR: run 'make toolchain-lock' inside the pinned Docker image." >&2; \
	  echo "[toolchain] The image records its apt snapshot in /etc/novatos/apt-snapshot." >&2; \
	  exit 1; \
	fi
	@QEMU='$(QEMU)' OVMF='$(OVMF)' CC='$(CC)' LD='$(LD)' OBJCOPY='$(OBJCOPY)' AS='$(AS)' \
	  bash $(SCRIPTS_SH_DIR)/tool-versions.sh > toolchain.lock
	@echo "[toolchain] Wrote toolchain.lock"

# Fail if the current toolchain differs from toolchain.lock.
.PHONY: toolchain-lock-check
toolchain-lock-check:
	@QEMU='$(QEMU)' OVMF='$(OVMF)' CC='$(CC)' LD='$(LD)' OBJCOPY='$(OBJCOPY)' AS='$(AS)' \
	  bash $(SCRIPTS_SH_DIR)/check-toolchain-lock.sh toolchain.lock

# Run in QEMU with debugging
.PHONY: debug
debug: $(OS_IMG)
	@echo "[DEBUG] Delegating to $(SCRIPTS_SH_DIR)/qemu-debug.sh (pauses for GDB)"
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' QEMU='$(QEMU)' bash $(SCRIPTS_SH_DIR)/qemu-debug.sh

# Run QEMU with interrupt logging for IRQ debugging
.PHONY: debug-int
debug-int: $(OS_IMG)
	@echo "[DEBUG-INT] Running QEMU with interrupt logging (-d int,cpu_reset)..."
	@mkdir -p $(BUILD_DIR)/log
	@$(QEMU) $(QEMU_FLAGS) -d int,cpu_reset -D $(BUILD_DIR)/log/qemu_int.log 2>&1 | head -100

# Create a repeatable VirtualBox 7.2.22+ BIOS/PIIX3 profile.
.PHONY: virtualbox-vm virtualbox-image
virtualbox-image: $(OS_IMG)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' \
	  VBOXMANAGE='$(VBOXMANAGE)' VDI_PATH='$(VDI_PATH)' \
	  VBOX_VM_NAME='$(VBOX_VM_NAME)' \
	  bash $(SCRIPTS_SH_DIR)/virtualbox-profile.sh

virtualbox-vm: virtualbox-image

.PHONY: virtualbox-test
virtualbox-test: $(OS_IMG)
	@BUILD_DIR='$(BUILD_DIR)' OS_IMG='$(OS_IMG)' VBOX_START=1 \
	  VBOXMANAGE='$(VBOXMANAGE)' VDI_PATH='$(VDI_PATH)' \
	  VBOX_VM_NAME='$(VBOX_VM_NAME)' \
	  bash $(SCRIPTS_SH_DIR)/virtualbox-profile.sh

.PHONY: virtualbox-storage-test
virtualbox-storage-test:
	@$(MAKE) BUILD_DIR='build/virtualbox-storage' STORAGE_TEST=1 all
	@mkdir -p build/virtualbox-storage/fixture
	@python3 scripts/python/create-storage-fixture.py \
	  --output build/virtualbox-storage/fixture/fixture.img --size-mb 4
	@BUILD_DIR='build/virtualbox-storage' \
	  OS_IMG='build/virtualbox-storage/os.img' \
	  VBOX_FIXTURE_PATH='build/virtualbox-storage/fixture/fixture.img' \
	  VBOX_START=1 \
	  bash $(SCRIPTS_SH_DIR)/virtualbox-profile.sh

# Run in QEMU with UEFI (OVMF)
.PHONY: run-uefi
run-uefi: uefi-img
	@echo "[RUN-UEFI] Running QEMU with UEFI (OVMF)..."
	@$(QEMU) -bios /usr/share/ovmf/OVMF.fd -drive if=ide,media=disk,format=raw,file=$(UEFI_IMG) -boot c -m 128M -serial stdio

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

# Run every active release gate in one command, in the order a human would run
# them. This is the local equivalent of the CI test matrix; it is sequential and
# takes hours under TCG. Override CHECK_TARGETS to run a subset, for example:
#   make check CHECK_TARGETS="smoke-test test u0-test"
CHECK_TARGETS ?= smoke-test test u0-test bootloader-test acpi-test \
	platform-test interrupt-test memory-test scheduler-test \
	storage-test storage-absent-test btrfs-test btrfs-trans-test \
	btrfs-mutate-test btrfs-data-test storage-crash-test \
	btrfs-repair-test btrfs-interop-test btrfs-bench-test usb-test \
	concurrency-test tpm-test secureboot-test measured-boot-test uefi-smoke-test \
	uefi-map-test vm-lifecycle-test vm-storage-test vm-time-test \
	vm-network-test u1-test vm-userland-test vm-release-test

.PHONY: check
check:
	@set -e; \
	for target in $(CHECK_TARGETS); do \
	  echo "[CHECK] $$target"; \
	  $(MAKE) --no-print-directory $$target || { \
	    echo "[CHECK] FAILED: $$target" >&2; exit 1; }; \
	done; \
	echo "[CHECK] All requested gates passed: $(CHECK_TARGETS)"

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

# Include toolchain.mk targets (info, toolchain-check, help)
.PHONY: toolchain-check user test rust rust-clean cargo-check rust-info \
	versions toolchain-lock toolchain-lock-check

info:
info:
	$(PRINT_TOOLCHAIN)
	@if [ "$(USE_RUST_DRIVERS)" = "1" ]; then $(PRINT_RUST); fi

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

# Build user programs
user:
	$(MAKE) -C user_prog all

# Test user-mode fork/CoW, demand paging, pipes, signals, and shell scheduling.
.PHONY: test
test:
	@$(MAKE) USERMODE_TEST=1 TEST_TARGET=user-mode-test smoke-test

# Deterministic packaged-user launch through the shell (U0).
.PHONY: u0-test
u0-test:
	@$(MAKE) REQUIRE_U0=1 TEST_TARGET=u0-test smoke-test

# Run in QEMU headless (foreground) - suitable for Docker/CI
# Serial output is written to $(BUILD_DIR)/log/serial.log
.PHONY: run-headless
run-headless: run-serial
