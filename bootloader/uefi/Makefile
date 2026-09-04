# UEFI Bootloader Makefile for NovaT_OS
# Builds bootx64.efi using gnu-efi

# Architecture
ARCH := x86_64

# gnu-efi paths (adjust as needed)
GNUEFI_PREFIX ?= /usr
GNUEFI_INC := $(GNUEFI_PREFIX)/include/efi
GNUEFI_LIB := $(GNUEFI_PREFIX)/lib

# Compiler flags
CC := x86_64-linux-gnu-gcc
CFLAGS := -I$(GNUEFI_INC) -I$(GNUEFI_INC)/$(ARCH) -I$(GNUEFI_INC)/protocol \
          -fpic -fshort-wchar -mno-red-zone -maccumulate-outgoing-args \
          -Wall -Wextra -O2 -g -DEFI_FUNCTION_WRAPPER

# Linker flags
LDFLAGS := -nostdlib -znocombreloc -T $(GNUEFI_LIB)/elf_$(ARCH)_efi.lds \
           -shared -Bsymbolic $(GNUEFI_LIB)/crt0-efi-$(ARCH).o \
           -L$(GNUEFI_LIB) -lefi -lgnuefi

# Build output
BUILD_DIR := ../build
EFI_TARGET := $(BUILD_DIR)/bootx64.efi
OBJ := bootx64.o

.PHONY: all clean

all: $(EFI_TARGET)

$(EFI_TARGET): $(OBJ) | $(BUILD_DIR)
	@echo "[LD] Linking UEFI bootloader: $@"
	@$(CC) $(OBJ) -o $@ $(LDFLAGS)
	@echo "[LD] UEFI bootloader created: $@"

$(OBJ): bootx64.c
	@echo "[CC] Compiling UEFI bootloader: $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

clean:
	@rm -f $(OBJ) $(EFI_TARGET)
	@echo "[CLEAN] UEFI bootloader cleaned"

# Install to ESP (run as root)
install: $(EFI_TARGET)
	@echo "[INSTALL] Installing to ESP..."
	@mkdir -p /boot/efi/EFI/novatos
	@cp $(EFI_TARGET) /boot/efi/EFI/novatos/bootx64.efi
	@echo "[INSTALL] Done"