# Makefile for user programs
CROSS_COMPILE := /home/user/gcc-15.2.0-nolibc/x86_64-linux
CC := $(CROSS_COMPILE)/bin/x86_64-linux-gcc
LD := $(CROSS_COMPILE)/bin/x86_64-linux-ld
OBJCOPY := $(CROSS_COMPILE)/bin/x86_64-linux-objcopy
AS := /usr/bin/nasm
CFLAGS = -fno-builtin -ffreestanding -mcmodel=large -fPIE -c
# Use linker directly; LDFLAGS are ld-compatible
LDFLAGS = -nostdlib -Ttext=0x400000
BUILD_DIR := build
PROGRAMS = hello fibonacci test test_signals test_pipes test_fork test_args_env test_files calc fileutil editor

.PHONY: mkdirs

mkdirs:
	mkdir -p $(BUILD_DIR)

.PHONY: all clean

all: $(PROGRAMS)

hello: mkdirs hello.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/hello.o hello.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_hello.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/hello $(BUILD_DIR)/hello.o $(BUILD_DIR)/libc_hello.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/hello $(BUILD_DIR)/hello.bin
	@echo "Built: hello (in $(BUILD_DIR))"

fibonacci: mkdirs fibonacci.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/fibonacci.o fibonacci.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_fib.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/fibonacci $(BUILD_DIR)/fibonacci.o $(BUILD_DIR)/libc_fib.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/fibonacci $(BUILD_DIR)/fibonacci.bin
	@echo "Built: fibonacci (in $(BUILD_DIR))"

test: mkdirs test.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/test.o test.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_test.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/test $(BUILD_DIR)/test.o $(BUILD_DIR)/libc_test.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/test $(BUILD_DIR)/test.bin
	@echo "Built: test (in $(BUILD_DIR))"

test_signals: mkdirs test_signals.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/test_signals.o test_signals.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_ts.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/test_signals $(BUILD_DIR)/test_signals.o $(BUILD_DIR)/libc_ts.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/test_signals $(BUILD_DIR)/test_signals.bin
	@echo "Built: test_signals (in $(BUILD_DIR))"

test_pipes: mkdirs test_pipes.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/test_pipes.o test_pipes.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_tp.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/test_pipes $(BUILD_DIR)/test_pipes.o $(BUILD_DIR)/libc_tp.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/test_pipes $(BUILD_DIR)/test_pipes.bin
	@echo "Built: test_pipes (in $(BUILD_DIR))"

test_fork: mkdirs test_fork.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/test_fork.o test_fork.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_tf.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/test_fork $(BUILD_DIR)/test_fork.o $(BUILD_DIR)/libc_tf.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/test_fork $(BUILD_DIR)/test_fork.bin
	@echo "Built: test_fork (in $(BUILD_DIR))"

test_args_env: mkdirs test_args_env.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/test_args_env.o test_args_env.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_tae.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/test_args_env $(BUILD_DIR)/test_args_env.o $(BUILD_DIR)/libc_tae.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/test_args_env $(BUILD_DIR)/test_args_env.bin
	@echo "Built: test_args_env (in $(BUILD_DIR))"

test_files: mkdirs test_files.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/test_files.o test_files.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_tf2.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/test_files $(BUILD_DIR)/test_files.o $(BUILD_DIR)/libc_tf2.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/test_files $(BUILD_DIR)/test_files.bin
	@echo "Built: test_files (in $(BUILD_DIR))"

calc: mkdirs calc.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/calc.o calc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_calc.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/calc $(BUILD_DIR)/calc.o $(BUILD_DIR)/libc_calc.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/calc $(BUILD_DIR)/calc.bin
	@echo "Built: calc (in $(BUILD_DIR))"

fileutil: mkdirs fileutil.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/fileutil.o fileutil.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_fileutil.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/fileutil $(BUILD_DIR)/fileutil.o $(BUILD_DIR)/libc_fileutil.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/fileutil $(BUILD_DIR)/fileutil.bin
	@echo "Built: fileutil (in $(BUILD_DIR))"

editor: mkdirs editor.c libc/libc.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/editor.o editor.c
	$(CC) $(CFLAGS) -o $(BUILD_DIR)/libc_editor.o libc/libc.c
	$(LD) $(LDFLAGS) -o $(BUILD_DIR)/editor $(BUILD_DIR)/editor.o $(BUILD_DIR)/libc_editor.o
	$(OBJCOPY) -O binary $(BUILD_DIR)/editor $(BUILD_DIR)/editor.bin
	@echo "Built: editor (in $(BUILD_DIR))"

clean:
	rm -rf $(BUILD_DIR)
	rm -f *.bin
	@echo "Cleaned user_programs build artifacts"

