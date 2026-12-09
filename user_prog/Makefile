# Makefile for user programs
# Include cross-compiler auto-detection
include ../toolchain.mk

# Directories
BUILD_DIR := build
# Dynamic linker
LD_SO_DIR := ldso

CROSS_COMPILE ?=
CC = $(CROSS_COMPILE)gcc
LD = $(CROSS_COMPILE)ld
OBJCOPY = $(CROSS_COMPILE)objcopy
AS = nasm
CFLAGS = -fno-builtin -ffreestanding -mcmodel=large -fPIE -c
LDFLAGS = -nostdlib -Ttext=0x400000
BUILD_DIR ?= build
PROGRAMS = hello mtest stest fibonacci test test_signals test_pipes test_fork test_args_env test_files calc fileutil editor test_mmap test_dlopen test_demand_paging u0test persist_init timecheck

.PHONY: mkdirs

mkdirs:
	mkdir -p $(BUILD_DIR)

.PHONY: all clean

all: $(PROGRAMS) $(BUILD_DIR)/dynhello

# U1 no-libc ET_DYN smoke executable. Keep it separate from the static
# user-program rule so the artifact retains PT_DYNAMIC/RELA metadata.
$(BUILD_DIR)/dynhello: dynhello.c | mkdirs
	@echo "[CC] Linking dynamic PIE: dynhello.c"
	@$(CC) -fno-builtin -ffreestanding -fPIE -fno-stack-protector \
	  -mno-red-zone -nostdlib -pie -Wl,-e,_start -Wl,--no-dynamic-linker \
	  -Wl,-z,noexecstack -o $@ $<
	@echo "Built: dynhello (ET_DYN)"

# Generic build rule for user programs
define BUILD_PROGRAM
$(1): mkdirs $(1).c libc/libc.c
	@echo "[CC] Compiling: $(1).c"
	@$(CC) $(USER_CFLAGS) -o $(BUILD_DIR)/$(1).o $(1).c
	@$(CC) $(USER_CFLAGS) -o $(BUILD_DIR)/libc_$(1).o libc/libc.c
	@echo "[LD] Linking: $(1)"
	@$(LD) $(LDFLAGS_USER) -o $(BUILD_DIR)/$(1) $(BUILD_DIR)/$(1).o $(BUILD_DIR)/libc_$(1).o
	@$(OBJCOPY) -O binary $(BUILD_DIR)/$(1) $(BUILD_DIR)/$(1).bin
	@echo "Built: $(1) (in $(BUILD_DIR))"
endef

$(foreach prog,$(PROGRAMS),$(eval $(call BUILD_PROGRAM,$(prog))))

# Build ld.so
ldso: mkdirs
	@$(MAKE) -C $(LD_SO_DIR)

# musl port (Phase 1: static). Requires musl/sysroot (see musl/README.md).
MUSL_DIR := musl
MUSL_SYSROOT := $(MUSL_DIR)/sysroot
MUSL_CC_FLAGS := -static -nostdlib -Ttext=0x400000 -m64 -mno-red-zone -Os

.PHONY: musl-fetch musl musl-hello musl-check

musl-fetch:
	@sh $(MUSL_DIR)/fetch-musl.sh

musl:
	@sh $(MUSL_DIR)/build-musl.sh

musl-check:
	@test -f $(MUSL_SYSROOT)/lib/libc.a || (echo "musl libc.a missing: run 'make musl' (see musl/README.md)"; exit 1)
	@test -f $(MUSL_DIR)/syscall_arch.h || (echo "musl syscall overlay missing"; exit 1)
	@echo "musl sysroot ok: $(MUSL_SYSROOT)/lib/libc.a"

musl-hello: mkdirs musl-check hello_musl.c
	@echo "[MUSL-CC] hello_musl.c (static)"
	@$(CC) $(MUSL_CC_FLAGS) -I$(MUSL_SYSROOT)/include $(MUSL_SYSROOT)/lib/crt1.o hello_musl.c $(MUSL_SYSROOT)/lib/libc.a -o $(BUILD_DIR)/hello_musl
	@$(OBJCOPY) -O binary $(BUILD_DIR)/hello_musl $(BUILD_DIR)/hello_musl.bin
	@echo "Built: hello_musl (in $(BUILD_DIR))"

clean:
	rm -rf $(BUILD_DIR)
	rm -f *.bin
	@$(MAKE) -C $(LD_SO_DIR) clean
	@echo "Cleaned user_programs build artifacts"
