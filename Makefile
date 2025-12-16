SHELL := /usr/bin/env bash
REPO_ROOT := $(CURDIR)
SCRIPTS_DIR := $(REPO_ROOT)/scripts
MAKEFLAGS += --no-builtin-rules

.PHONY: all build run clean toolchain

all: build

build:
	@"$(SCRIPTS_DIR)/build.sh"

run: build
	@"$(SCRIPTS_DIR)/run.sh"

clean:
ifeq ($(OS),Windows_NT)
	@pwsh -NoProfile -ExecutionPolicy Bypass -File "$(SCRIPTS_DIR)/clean.ps1"
else
	@if [ -x "$(SCRIPTS_DIR)/clean.sh" ]; then \
	  "$(SCRIPTS_DIR)/clean.sh"; \
	else \
	  rm -rf "$(REPO_ROOT)/build"; \
	fi
endif

# Sets up the cross-compilation toolchain on Windows (uses provided helper script)
toolchain:
	@pwsh -NoProfile -ExecutionPolicy Bypass -File "$(SCRIPTS_DIR)/setup-toolchain.ps1"
