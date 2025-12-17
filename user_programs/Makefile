# Makefile for user programs
CC = x86_64-elf-gcc
CFLAGS = -fno-builtin -ffreestanding -mcmodel=large -fPIE -c
LDFLAGS = -static -Wl,-PIE -nostdlib -Wl,-Ttext=0x400000

PROGRAMS = hello fibonacci test test_signals test_pipes test_fork test_args_env test_files

.PHONY: all clean

all: $(PROGRAMS)

hello: hello.c ../kernel/libc.c
	$(CC) $(CFLAGS) -o hello.o hello.c
	$(CC) $(CFLAGS) -o libc.o ../kernel/libc.c
	x86_64-elf-ld $(LDFLAGS) -o hello hello.o libc.o
	x86_64-elf-objcopy -O binary hello hello.bin
	@echo "Built: hello"

fibonacci: fibonacci.c ../kernel/libc.c
	$(CC) $(CFLAGS) -o fibonacci.o fibonacci.c
	$(CC) $(CFLAGS) -o libc_fib.o ../kernel/libc.c
	x86_64-elf-ld $(LDFLAGS) -o fibonacci fibonacci.o libc_fib.o
	x86_64-elf-objcopy -O binary fibonacci fibonacci.bin
	@echo "Built: fibonacci"

test: test.c ../kernel/libc.c
	$(CC) $(CFLAGS) -o test.o test.c
	$(CC) $(CFLAGS) -o libc_test.o ../kernel/libc.c
	x86_64-elf-ld $(LDFLAGS) -o test test.o libc_test.o
	x86_64-elf-objcopy -O binary test test.bin
	@echo "Built: test"

test_signals: test_signals.c ../kernel/libc.c
	$(CC) $(CFLAGS) -o test_signals.o test_signals.c
	$(CC) $(CFLAGS) -o libc_ts.o ../kernel/libc.c
	x86_64-elf-ld $(LDFLAGS) -o test_signals test_signals.o libc_ts.o
	x86_64-elf-objcopy -O binary test_signals test_signals.bin
	@echo "Built: test_signals"

test_pipes: test_pipes.c ../kernel/libc.c
	$(CC) $(CFLAGS) -o test_pipes.o test_pipes.c
	$(CC) $(CFLAGS) -o libc_tp.o ../kernel/libc.c
	x86_64-elf-ld $(LDFLAGS) -o test_pipes test_pipes.o libc_tp.o
	x86_64-elf-objcopy -O binary test_pipes test_pipes.bin
	@echo "Built: test_pipes"

test_fork: test_fork.c ../kernel/libc.c
	$(CC) $(CFLAGS) -o test_fork.o test_fork.c
	$(CC) $(CFLAGS) -o libc_tf.o ../kernel/libc.c
	x86_64-elf-ld $(LDFLAGS) -o test_fork test_fork.o libc_tf.o
	x86_64-elf-objcopy -O binary test_fork test_fork.bin
	@echo "Built: test_fork"

test_args_env: test_args_env.c ../kernel/libc.c
	$(CC) $(CFLAGS) -o test_args_env.o test_args_env.c
	$(CC) $(CFLAGS) -o libc_tae.o ../kernel/libc.c
	x86_64-elf-ld $(LDFLAGS) -o test_args_env test_args_env.o libc_tae.o
	x86_64-elf-objcopy -O binary test_args_env test_args_env.bin
	@echo "Built: test_args_env"

test_files: test_files.c ../kernel/libc.c
	$(CC) $(CFLAGS) -o test_files.o test_files.c
	$(CC) $(CFLAGS) -o libc_tf2.o ../kernel/libc.c
	x86_64-elf-ld $(LDFLAGS) -o test_files test_files.o libc_tf2.o
	x86_64-elf-objcopy -O binary test_files test_files.bin
	@echo "Built: test_files"

clean:
	rm -f *.o hello fibonacci test test_signals test_pipes test_fork test_args_env test_files *.bin
	@echo "Cleaned"

