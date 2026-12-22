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
# Keep each function/data object in its own section and garbage-collect
# unreferenced libc code when linking a static program. Without this every
# packaged program carries the whole libc, which bloats the BIOS-staged kernel
# archive.
USER_CFLAGS += -ffunction-sections -fdata-sections
USER_LDFLAGS_EXTRA += --gc-sections
LDFLAGS = -nostdlib -Ttext=0x400000
BUILD_DIR ?= build
U1_TEST ?= 0
USERMODE_TEST ?= 0
# Extra static programs to build (space-separated names matching <name>.c).
EXTRA_PROGRAMS ?=
ifeq ($(USERMODE_TEST),1)
USER_CFLAGS += -DNOVAT_USERMODE_TEST
endif
PROGRAMS = hello mtest stest fibonacci test test_signals test_pipes test_fork test_args_env test_files calc fileutil editor fault test_mmap test_dlopen test_demand_paging u0test persist_init timecheck svcdemo $(EXTRA_PROGRAMS)

.PHONY: mkdirs

mkdirs:
	mkdir -p $(BUILD_DIR)

.PHONY: all clean

all: $(PROGRAMS)

ifeq ($(U1_TEST),1)
all: $(BUILD_DIR)/dynhello $(BUILD_DIR)/libtest.so $(BUILD_DIR)/ld.so \
     $(BUILD_DIR)/dynprog $(BUILD_DIR)/dltest $(BUILD_DIR)/shmtest \
     $(BUILD_DIR)/libdep.so \
     $(BUILD_DIR)/u1fork
endif

# U1 no-libc ET_DYN smoke executable. Keep it separate from the static
# user-program rule so the artifact retains PT_DYNAMIC/RELA metadata.
$(BUILD_DIR)/dynhello: dynhello.c | mkdirs
	@echo "[CC] Linking dynamic PIE: dynhello.c"
	@$(CC) -fno-builtin -ffreestanding -fPIE -fno-stack-protector \
	  -mno-red-zone -nostdlib -pie -Wl,-e,_start -Wl,--no-dynamic-linker \
	  -Wl,-z,noexecstack -o $@ $<
	@echo "Built: dynhello (ET_DYN)"

# U1 shared object (SysV DT_HASH so the kernel symbol registry can read it).
$(BUILD_DIR)/libtest.so: libtest.c | mkdirs
	@echo "[CC] Linking shared object: libtest.so"
	@$(CC) -fno-builtin -ffreestanding -fPIC -fno-stack-protector \
	  -mno-red-zone -nostdlib -shared -Wl,--hash-style=sysv \
	  -Wl,-soname,libtest.so -Wl,-z,noexecstack -o $@ $<
	@echo "Built: libtest.so (ET_DYN)"

# Shared object with a DT_NEEDED dependency, used to exercise dlclose teardown.
$(BUILD_DIR)/libdep.so: libdep.c $(BUILD_DIR)/libtest.so | mkdirs
	@echo "[CC] Linking dependent shared object: libdep.so"
	@$(CC) -fno-builtin -ffreestanding -fPIC -fno-stack-protector \
	  -mno-red-zone -nostdlib -shared -Wl,--hash-style=sysv \
	  -Wl,-soname,libdep.so -Wl,-z,noexecstack -L$(BUILD_DIR) \
	  -Wl,--no-as-needed -ltest -o $@ $<
	@echo "Built: libdep.so (DT_NEEDED)"

# U1 runtime linker mapped by the kernel through PT_INTERP at ELF_INTERP_BASE.
$(BUILD_DIR)/ld.so: ldso/ldso.c | mkdirs
	@echo "[CC] Linking runtime linker: ld.so"
	@$(CC) -fno-builtin -ffreestanding -fPIE -fno-stack-protector \
	  -mno-red-zone -Os -nostdlib -pie -Wl,-e,_start \
	  -Wl,--hash-style=sysv -Wl,-z,noexecstack -o $@ $<
	@echo "Built: ld.so (ET_DYN interpreter)"

# U1 dynamically linked executable: PT_INTERP=/bin/ld.so, DT_NEEDED=libtest.so.
$(BUILD_DIR)/dynprog: dynprog.c $(BUILD_DIR)/libtest.so | mkdirs
	@echo "[CC] Linking dynamic executable: dynprog"
	@$(CC) -fno-builtin -ffreestanding -fPIE -fno-stack-protector \
	  -mno-red-zone -nostdlib -pie -Wl,-e,_start \
	  -Wl,--dynamic-linker=/bin/ld.so -Wl,--hash-style=sysv \
	  -Wl,-z,noexecstack -L$(BUILD_DIR) -Wl,--no-as-needed -ltest \
	  -o $@ $<
	@echo "Built: dynprog (PT_INTERP + DT_NEEDED)"

# U1 dlopen/dlsym/dlclose and file-backed MAP_SHARED tests are no-libc PIEs.
$(BUILD_DIR)/dltest: dltest.c | mkdirs
	@echo "[CC] Linking dlopen test: dltest"
	@$(CC) -fno-builtin -ffreestanding -fPIE -fno-stack-protector \
	  -mno-red-zone -nostdlib -pie -Wl,-e,_start -Wl,--no-dynamic-linker \
	  -Wl,-z,noexecstack -o $@ $<
	@echo "Built: dltest (ET_DYN)"

$(BUILD_DIR)/shmtest: shmtest.c | mkdirs
	@echo "[CC] Linking shared-mmap test: shmtest"
	@$(CC) -fno-builtin -ffreestanding -fPIE -fno-stack-protector \
	  -mno-red-zone -nostdlib -pie -Wl,-e,_start -Wl,--no-dynamic-linker \
	  -Wl,-z,noexecstack -o $@ $<
	@echo "Built: shmtest (ET_DYN)"

$(BUILD_DIR)/u1fork: u1fork.c | mkdirs
	@echo "[CC] Linking fork/shared-mmap test: u1fork"
	@$(CC) -fno-builtin -ffreestanding -fPIE -fno-stack-protector \
	  -mno-red-zone -nostdlib -pie -Wl,-e,_start -Wl,--no-dynamic-linker \
	  -Wl,-z,noexecstack -o $@ $<
	@echo "Built: u1fork (ET_DYN)"

# Generic build rule for user programs
define BUILD_PROGRAM
$(1): mkdirs $(1).c libc/libc.c
	@echo "[CC] Compiling: $(1).c"
	@$(CC) $(USER_CFLAGS) -o $(BUILD_DIR)/$(1).o $(1).c
	@$(CC) $(USER_CFLAGS) -o $(BUILD_DIR)/libc_$(1).o libc/libc.c
	@echo "[LD] Linking: $(1)"
	@$(LD) $(LDFLAGS_USER) $(USER_LDFLAGS_EXTRA) -o $(BUILD_DIR)/$(1) $(BUILD_DIR)/$(1).o $(BUILD_DIR)/libc_$(1).o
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
