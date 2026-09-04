# ld.so Dynamic Linker Makefile

# Architecture
ARCH := x86_64

# Compiler (use system compiler for user programs)
CC := $(CROSS_COMPILE)/bin/x86_64-elf-gcc
CFLAGS := -fno-builtin -ffreestanding -mcmodel=large -fPIE -c \
          -I../libc \
          -Wall -Wextra -O2 -g

# Linker flags
LDFLAGS := -nostdlib -Ttext=0x400000 -Wl,-e,_start

# Sources
SRC := ldso.c
OBJ := $(SRC:.c=.o)
TARGET := ld.so

# Build output
BUILD_DIR := ../build

.PHONY: all clean

all: $(BUILD_DIR)/$(TARGET)

$(BUILD_DIR)/$(TARGET): $(OBJ) | $(BUILD_DIR)
	@echo "[LD] Linking ld.so"
	@$(CC) $(LDFLAGS) $(OBJ) -o $@
	@echo "[LD] ld.so created: $@"

%.o: %.c
	@echo "[CC] Compiling ld.so: $<"
	@$(CC) $(CFLAGS) $< -o $@

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

clean:
	@rm -f $(OBJ) $(BUILD_DIR)/$(TARGET)
	@echo "[CLEAN] ld.so cleaned"