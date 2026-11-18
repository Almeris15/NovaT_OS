# NovaT_OS Improvement Plan

> **Archived (superseded).** Retained for history. Current scope and milestones are
> in [../ROADMAP.md](../ROADMAP.md); current evidence is in
> [../STATUS_MATRIX.md](../STATUS_MATRIX.md).

**Last Updated:** September 4, 2026  
**Status:** All Critical, High, Medium priorities **COMPLETE** — Phase 7 Rust Driver Migration Phase 0 done, moving to Phase 2

---

## Executive Summary

NovaT_OS is a well-structured 64-bit x86 OS with solid foundations:

- ✅ Paging, VMM, heap allocator
- ✅ BTRFS read-only filesystem with VFS abstraction + Phase 1 CoW writes
- ✅ User-mode execution (Ring 3) with 33+ syscalls
- ✅ Preemptive multitasking with priority-based scheduler
- ✅ Signal framework (20+ signals), pipes, message queues, capability-based IPC
- ✅ Copy-on-write fork, environment variables
- ✅ ATA Bus Master DMA, block cache, /dev/random+urandom, /dev/tty0-3
- ✅ ELF64 loader with static libc

**Next milestones:** BTRFS Phase 2 (disk persistence), Process Groups & Job Control, Dynamic Linking, Rust Driver Migration Phase 0–1.

---

## 🔴 CRITICAL (Must Fix First) ✅ **COMPLETED**

### 1. Fix Timer IRQ Double Fault ✅ **DONE**

**Files:** `kernel/idt.asm`, `kernel/timer.c`, `kernel/idt.c`

**Root Cause:** Hardware IRQ0 delivery corrupted stack/frame vs. manual `int $0x20` working.

**Fix Applied:**

1. **`kernel/idt.asm`**: Stack alignment in `irq_common` corrected — 176 bytes total (CPU 40 + stub 16 + 15 regs 120 = 176, 176 % 16 = 0 ✓)
2. **`kernel/idt.asm`**: IST1 added for Double Fault handler (vector 8) to prevent triple faults
3. **`kernel/timer.c`**: Simplified `timer_handler()` — minimal COM1 breadcrumb; calls `scheduler_tick()`
4. **`kernel/kernel.c`**: IRQ0 handler now calls `scheduler_tick()` → preemptive multitasking enabled
5. **`kernel/pic.c`**: PIC unmasked at `scheduler_bootstrap()` after all IRQ handlers installed

**Status:** ✅ Verified working — Timer IRQ at 100Hz drives preemptive scheduler with 5 tasks

---

## 🟠 HIGH PRIORITY (Core OS Functionality) ✅ **ALL COMPLETED**

### 2. Enable Preemptive Scheduler ✅ **DONE**

**Files:** `kernel/task.c`, `kernel/timer.c`, `kernel/kernel.c`, `kernel/syscall.c`

**Changes:**

- `timer_handler()` now calls `scheduler_tick()` on every IRQ0
- `scheduler_tick()` saves context, picks next task, builds new interrupt frame for `iretq`
- `signal_deliver()` called before returning to user mode (in scheduler tick and syscall return)
- IRQ0 handler installed with scheduler integration in `kernel.c`

### 3. Implement Stack Guard Pages & Auto-Growth ✅ **DONE**

**Files:** `kernel/vmm.c`, `kernel/task.h`

**Changes:**

- Guard page at `user_stack_base` (1 page below stack) triggers SIGSEGV on access
- Auto-growth: When fault occurs between stack pointer and guard page (under 8MB max):
  - Allocates new page, maps it
  - Moves guard page down by 1 page
  - Updates `task->user_stack_base`
- Max stack size: 8MB limit prevents runaway growth

### 4. Fix Page Fault Handling → SIGSEGV/SIGBUS ✅ **DONE**

**Files:** `kernel/vmm.c`, `kernel/signal.c`, `kernel/signal.h`, `kernel/syscall.c`, `kernel/task.c`

**Changes:**

- User page faults (invalid access, write to read-only, etc.) queue SIGSEGV instead of panic
- Kernel page faults still panic (correct behavior)
- `signal_deliver_sigsegv()` queues SIGSEGV to current task
- `signal_deliver()` handles SIGSEGV default action → task termination (exit code 139)
- Signal delivery hooks in `scheduler_tick()` (task switch) and `syscall_handler()` (syscall return)

---

## 🟡 MEDIUM PRIORITY (Filesystem & I/O) ✅ **ALL COMPLETED**

### 5. BTRFS Write Support (Phase 1: In-Memory CoW) ✅ **DONE**

**Files:** `kernel/fs/btrfs.c`, `kernel/fs/btrfs_tree.c`, `kernel/fs/vfs.c`, `kernel/fs/btrfs.h`

**Changes:**

- Added in-memory extent tracking for file writes (`btrfs_write`)
- Added `btrfs_mkdir`, `btrfs_rmdir`, `btrfs_unlink` (in-memory tracking)
- Updated VFS to route write/mkdir/unlink to BTRFS for non-/mem paths
- Dirty node tracking for CoW leaf modifications
- `btrfs_sync` placeholder for future disk persistence

### 6. ATA Driver Improvements ✅ **DONE**

**Files:** `kernel/drivers/ata.c`, `kernel/drivers/ata.h`, `kernel/pci.h`, `kernel/pci.c`

**Changes:**

- **DMA/UDMA**: Implemented Bus Master IDE DMA via PCI discovery
  - PCI scanning to find IDE controller (class 0x01, subclass 0x01)
  - BAR4 extraction for BMIDE base address
  - PRD (Physical Region Descriptor) table allocation and setup
  - DMA read/write with LBA28 and LBA48 support
  - PIO fallback on DMA failure
- **Interrupt-driven I/O**: DMA completion polled (IRQ14/15 not yet hooked)
- **Buffer cache**: Added LRU block cache layer (see #7)

### 7. Device Files Enhancement ✅ **DONE**

**Files:** `kernel/fs/devfs.c`, `kernel/fs/devfs.h`

**Changes:**

- **`/dev/random`**: Entropy pool (256 bytes) with entropy estimation
  - Entropy collection from timer (`devfs_collect_timer_entropy`)
  - Entropy collection from keyboard (`devfs_collect_keyboard_entropy`)
  - Entropy collection from mouse (`devfs_collect_mouse_entropy`)
  - Blocks on read when entropy estimate is low
- **`/dev/urandom`**: Non-blocking PRNG (LFSR) seeded from entropy pool
- **`/dev/ttyN`**: 4 virtual terminals (tty0-tty3) with switching support
  - `devfs_tty_switch()`, `devfs_tty_get_active()`
  - Only active TTY receives input/output
- **`/dev/fb`**: Framebuffer device stub (requires framebuffer driver)
- **Entropy integration**: Timer and keyboard handlers feed entropy pool

---

## 🟢 NEXT DEVELOPMENT CYCLE PRIORITIES

### 1. BTRFS Phase 2 - Disk Persistence ✅ **DONE**

**Files:** `kernel/fs/btrfs.c`, `kernel/fs/btrfs_trans.c`, `kernel/fs/btrfs_trans.h`

**Tasks:**

- [x] Transaction log / WAL for metadata (commit on `fsync`/`sync`)
- [x] Extent allocation: bitmap-based free space management
- [x] Inode/item insertion: B-tree insert/delete for INODE_ITEM, DIR_ITEM, EXTENT_DATA (Phase 1 in-memory + Phase 2 disk persistence)
- [x] Checksums on write: BLAKE2B for data + metadata blocks
- [x] Superblock atomic update: root tree pointer swap on commit + generation increment
- [x] `fsync`/`sync` syscalls: flush dirty nodes to disk (via `btrfs_sync`)

### 2. Process Groups & Job Control ✅ **DONE**

**Files:** `kernel/task.c`, `kernel/task.h`, `kernel/signal.c`, `kernel/syscall.c`, `kernel/shell.c`, `user_prog/libc/libc.h`, `user_prog/libc/libc.c`

**Tasks:**

- [x] Task fields: `pgid`, `sid`, `tty_fd`, controlling terminal
- [x] Syscalls: `setsid`, `setpgid`, `getpgid`, `tcgetpgrp`, `tcsetpgrp`
- [x] Job control signals: SIGTSTP, SIGTTIN, SIGTTOU, SIGCONT
- [x] Terminal control: Active VT = controlling terminal
- [x] Shell builtins: `jobs`, `fg %1`, `bg %1`, `Ctrl+Z` handling

### 3. Dynamic Linking - `ld.so` + musl 🎯 **IN PROGRESS**

**Files:** `kernel/elf.c`, `kernel/elf.h`, `kernel/arch/x86_64/syscall.c`, `kernel/arch/x86_64/syscall.h`, `kernel/vmm.c`, `user_prog/ldso/` (new), `user_prog/libc/`, `user_prog/Makefile`

**Tasks:**

- [x] `mmap` syscall (MAP_SHARED, MAP_PRIVATE, PROT_*) - prerequisite
- [x] ELF dynamic sections: `.dynsym`, `.dynstr`, `.rela.plt`, `.got.plt` parsing
- [x] Syscalls: `dlopen`, `dlsym`, `dlclose`, `mprotect`, `munmap`
- [x] `ld.so` user-space dynamic linker (PT_INTERP) - basic implementation
- [x] **Port musl — Phase 1 (static) DONE**: NovaT syscalls 34–60 (`brk`, `arch_prctl`, `openat`, `lseek`, `fstat`, `exit_group`, `set_tid_address`, `clock_gettime`, `nanosleep`, `rt_sigaction/procmask`, `ioctl`-stub, `access`, `dup/dup2`, `futex`-stub, `uname`, `readv/writev`, `madvise`, `sigaltstack`, `gettid`; `clone`→`-ENOSYS`), PIE/`PT_TLS`/`PT_INTERP`/AUXV loader, `user_prog/musl/` overlay+scripts, `hello_musl` smoke test — see `docs/MUSL_PORTING.md`
- [ ] **Port musl — Phase 2**: dynamic musl (`libc.so` via `ld.so`), file-backed `mmap`, pthreads (`clone`), full errno mapping, tty ioctls

### 4. UEFI Bootloader + Bare Metal Prep 🎯 **CRITICAL FOR BARE METAL**

**Files:** `bootloader/bootx64.efi`, `bootloader/uefi_boot.c`, `kernel/kernel_entry.asm`, `Makefile`

**Tasks:**

- [ ] UEFI bootloader using `gnu-efi` (C) - familiar, minimal
- [ ] GPT parsing, locate kernel on EFI System Partition
- [ ] ExitBootServices handoff: memory map, framebuffer, RSDP
- [ ] Dual build: `make` produces both `boot.bin` (BIOS) + `bootx64.efi` (UEFI)
- [ ] Secure Boot stub placeholder

### 5. Rust Migration (Incremental) 🎯 **LANGUAGE TARGET**

**Strategy:** Hybrid C/Rust kernel with FFI boundaries. Use pinned nightly toolchain (`build-std`, `naked_functions`, `abi_x86_interrupt`). Migrate subsystem-by-subsystem with A/B testing against existing C implementation.

**Toolchain Decision:** Nightly (pinned) - required for `build-std`, `naked_functions`, `abi_x86_interrupt`. Stable not yet viable for bare-metal OS dev.

**Allocator Decision:** `linked_list_allocator::LockedHeap` for kernel heap + port existing C bitmap frame allocator.

**Files:** `rust-toolchain.toml`, `x86_64-novatos.json`, `Cargo.toml` (root + kernel), `kernel/build.rs`, `toolchain.mk`, `kernel/src/` (new), `.cargo/config.toml`

#### Phase 0: Toolchain & Infrastructure (Week 1-2) ✅ COMPLETED — Sep 4, 2026

- [x] `rust-toolchain.toml` - pinned nightly (2024-12-15) with `build-std`, `naked_functions`, `abi_x86_interrupt`
- [x] `x86_64-novatos.json` - custom target spec (no_std, panic=abort, code-model=kernel)
- [x] Root `Cargo.toml` workspace + `kernel/Cargo.toml` (staticlib, build-std=core,alloc)
- [x] `kernel/build.rs` - bindgen for C headers (kernel.h, task.h, vmm.h, paging.h, heap.h, serial.h, panic.h, string.h, drivers/*)
- [x] Update `toolchain.mk` - detect `rustc`, `cargo`, `bindgen`, `USE_RUST_DRIVERS` flag
- [x] Update root `Makefile` - `cargo build --target x86_64-novatos.json` → `libnovatos_kernel.a` linked into kernel
- [x] `kernel/src/lib.rs` - crate root with `#![no_std]`, all module declarations
- [x] `kernel/src/drivers/mod.rs` - driver module with `extern "C"` FFI shims
- [x] `kernel/src/drivers/acpi.rs` - ACPI init, RSDP/XSDT/FADT/MADT parsing stubs
- [x] `kernel/src/drivers/nvme.rs` - NVMe register definitions, init/identify/block device
- [x] `kernel/src/drivers/xhci.rs` - USB 3.0 XHCI controller structs, port enumeration
- [x] `kernel/src/drivers/i915.rs` - Intel i915 GPU MMIO, GTT, framebuffer, GEM
- [x] `kernel/src/drivers/hda.rs` - Intel HDA controller, codec enumeration, PCM streams
- [x] `.cargo/config.toml` - Cargo config with linker flags
- [x] `docs/PROJECT_STATUS.md` — Phase 7 documentation

#### Phase 1: Core Memory Subsystems (Week 3-6)

- [ ] `kernel/src/mm/page.rs` - `PhysAddr`, `VirtAddr`, `PhysFrame`, `PhysFrameRange`
- [ ] `kernel/src/mm/frame.rs` - Bitmap frame allocator (port C version 1:1)
- [ ] `kernel/src/mm/page_table.rs` - 4-level page table walker, `PageTable`, `PageTableFlags`
- [ ] `kernel/src/mm/mapper.rs` - `Mapper` trait, `MapTo`, `MapToResult`, `UnmapResult`
- [ ] `kernel/src/mm/heap.rs` - `LockedHeap` global allocator, `heap_init()`
- [ ] `kernel/src/paging.rs` - Port `vmm.c`: `vmm_create_page_table`, `vmm_map_page`, `vmm_unmap_page`, `vmm_get_physical`, `vmm_setup_user_stack`, `vmm_destroy_page_table`
- [ ] A/B test: Boot with Rust paging vs C paging (feature flag)

#### Phase 2: Synchronization Primitives (Week 5-6)

- [ ] `kernel/src/sync/spinlock.rs` - `Spinlock<T>`, `SpinlockGuard<'a, T>` (replace C spinlocks)
- [ ] `kernel/src/sync/mutex.rs` - `Mutex<T>` for interruptible contexts
- [ ] `kernel/src/sync/semaphore.rs` - `Semaphore` (counting)
- [ ] `kernel/src/sync/rwlock.rs` - `RwLock<T>`
- [ ] `kernel/src/sync/condvar.rs` - `Condvar`
- [ ] Integration: Replace `sync.c` spinlocks with `Spinlock<>` for compile-time borrow checking

#### Phase 3: Task Management & Scheduler (Week 7-10)

- [ ] `kernel/src/task/context.rs` - `Context` struct (matches assembly context switch exactly)
- [ ] `kernel/src/task/task.rs` - `Task`, `TaskState`, `Pid`, signal handling fields
- [ ] `kernel/src/task/scheduler.rs` - Preemptive round-robin, time slices, signal delivery
- [ ] `kernel/src/task/mod.rs` - Module exports, FFI shims for C callers
- [ ] Assembly context switch: verify `Context` layout matches `syscall.asm`/`context_switch.asm`
- [ ] A/B test: Boot with Rust scheduler vs C scheduler

#### Phase 4: Device Drivers in Rust (Week 11-16)

- [ ] `kernel/src/drivers/ata.rs` - Port `ata.c` first (reference implementation exists)
- [ ] `kernel/src/drivers/nvme.rs` - PCIe queue pairs, admin/submission queues, TRIM
- [ ] `kernel/src/drivers/xhci.rs` - Capability registers, TRB rings, HID/Mass Storage
- [ ] `kernel/src/drivers/i915.rs` - Modesetting + linear framebuffer
- [ ] `kernel/src/drivers/hda.rs` - Intel HD Audio controller + codec
- [ ] `kernel/src/drivers/acpi.rs` - ACPI/PCIe enumeration, interrupt routing

#### Phase 5: Filesystem (Week 17-20)

- [ ] `kernel/src/fs/btrfs.rs` - Read-only BTRFS (superblock, extent tree, chunk tree, block cache)
- [ ] `kernel/src/fs/btrfs_write.rs` - Write support: WAL, extent allocation, CoW
- [ ] Consider user-space server migration (Phase 6) after in-kernel works

#### Phase 6: Userspace & libc (Week 21-24)

- [ ] Port musl libc for NovaT_OS target
- [ ] `user_prog/libstd/` - Rust std-like API using kernel syscalls
- [ ] User programs in Rust via `Cargo.toml` in `user_prog/`

#### Phase 7: Capability-Based IPC (Week 25+)

- [ ] `kernel/src/ipc/capability.rs` - `Capability`, `Rights`, `ObjectRef`
- [ ] `kernel/src/ipc/ipc.rs` - `ipc_send`, `ipc_recv`, `ipc_call`
- [ ] Move Btrfs → user-space FS server, block driver → block server
- [ ] Keep in kernel: scheduling, VM, interrupt handling, core IPC

### 6. Hybrid Kernel + Capability IPC 🎯 **IN PROGRESS**

**Files:** `kernel/capability.h`, `kernel/capability.c`, `kernel/ipc.c`, `kernel/ipc.h`, `kernel/task.h`, `kernel/task.c`, `kernel/arch/x86_64/syscall.h`, `kernel/arch/x86_64/syscall.c`, `user_prog/libc.h`, `user_prog/libc.c`

**Tasks:**

- [x] Capability-based IPC design (not POSIX pipes)
- [x] Kernel IPC syscalls: `ipc_send`, `ipc_recv`, `ipc_call`, `ipc_notify`
- [x] Capability management syscalls: `cap_create`, `cap_grant`, `cap_revoke`
- [x] Capability table per task with 128 slots
- [x] Endpoint objects with receive queues
- [x] User-space libc wrappers for capability IPC
- [ ] Move Btrfs to user-space FS server first
- [ ] Move block driver to user-space server
- [ ] Keep in kernel: scheduling, VM, interrupt handling, core IPC

### 7. Modern Hardware Drivers

**Language Strategy**: Primary implementation in **C** (current kernel standard). If Item 4 (Rust Migration) is completed before this item, implement new drivers in **Rust** using the `kernel/src/drivers/` module with `extern "C"` FFI shims for kernel API calls. Both code paths maintained via feature flags (`USE_RUST_DRIVERS`).

**Architecture**: ACPI is a **prerequisite** — all other drivers depend on ACPI for PCI device discovery, interrupt routing, and resource allocation.

**Files:** `kernel/drivers/acpi.c/.h`, `kernel/drivers/nvme.c/.h`, `kernel/drivers/xhci.c/.h`, `kernel/drivers/i915.c/.h`, `kernel/drivers/hda.c/.h`, `kernel/include/drivers/acpi.h`, `kernel/include/drivers/nvme.h`, `kernel/include/drivers/xhci.h`, `kernel/include/drivers/i915.h`, `kernel/include/drivers/hda.h`

#### Sprint 1: Foundation — ACPI + NVMe (P0)

**ACPI (Prerequisite):**

- [ ] **ACPI table parser** (`kernel/drivers/acpi.c/.h`): RSDP → XSDT/RSDT → SSDT parsing
- [ ] **RSDP discovery**: Search EBDA + ACPI tables in memory
- [ ] **XSDT/RSDT parsing**: Enumerate all SSDT/XSDT entries
- [ ] **SSDT loading**: Load and parse secondary SSDTs
- [ ] **PCIe enumeration**: Walk PCIe bus via ACPI _BBN methods
- [ ] **Interrupt routing**: Map SCI/MSI/MSI-X via ACPI _PRT
- [ ] **Power management**: _PRS/_PS0/_PS3 evaluation,_STA methods
- [ ] **Register with kernel**: `acpi_init()` called from `kmain_init()` before other drivers
- [x] Add `#include <drivers/acpi.h>` to `kernel/include/kernel.h`

**NVMe (P0):**

- [ ] **PCI device discovery**: `pci_find_device(0x01, 0x08)` via ACPI-resolved PCIe enumeration
- [ ] **BAR mapping**: Read PCI BARs via `pci_read_dword()`, map via `vmm_map_page()`
- [ ] **Admin queue setup**: Allocate 4KB pages for admin submission/completion queues
- [ ] **I/O queue setup**: Create 2-4 I/O queues with MSI-X interrupts
- [ ] **Command submission**: `nvme_read()`, `nvme_write()`, `nvme_trim()` wrappers
- [ ] **Block device registration**: `block_register("nvme0", &nvme_ops, 512)`
- [ ] **Driver init**: `nvme_init()` called from `kmain_init()` after `acpi_init()`
- [x] Add `#include <drivers/nvme.h>` to `kernel/include/kernel.h`

#### Sprint 2: USB Host Controller — XHCI (P0)

- [ ] **PCI device discovery**: `pci_find_device(0x0C, 0x30)`
- [ ] **BAR mapping**: Command/Operational registers via `vmm_map_page()`
- [ ] **Capability register parsing**: Locate extended capabilities
- [ ] **Transfer ring setup**: Command ring, Device Context, Event ring
- [ ] **TRB (Transfer Request Block) implementation**: Control, Bulk, Isochronous, Interrupt
- [ ] **Device enumeration**: Port status, device attach/detect
- [ ] **HID driver**: USB keyboard/mouse support via input protocols
- [ ] **Mass storage driver**: Bulk-Only Transport (BOT) for USB storage
- [ ] **Driver init**: `xhci_init()` called from `kmain_init()` after `nvme_init()`
- [ ] Add `#include <drivers/xhci.h>` to `kernel/include/kernel.h`

#### Sprint 3: Display — i915 GPU (P1)

- [ ] **PCI device discovery**: `pci_find_device(0x03, 0x00)` (VGA compatible controller)
- [ ] **BAR mapping**: Graphics framebuffer + registers via `vmm_map_page()`
- [ ] **Mode setting**: GEM object management, plane configuration
- [ ] **Framebuffer registration**: `framebuffer_init()` with linear framebuffer
- [ ] **KMS (Kernel Mode Setting)**: Connector, encoder, CRTC initialization
- [ ] **Driver init**: `i915_init()` called from `kmain_init()`
- [x] Add `#include <drivers/i915.h>` to `kernel/include/kernel.h`

#### Sprint 4: Audio — HDA (P1)

- [ ] **PCI device discovery**: `pci_find_device(0x04, 0x03)` (Multimedia Audio)
- [ ] **BAR mapping**: Controller registers via `vmm_map_page()`
- [ ] **Controller initialization**: CORB/BCIS/RIRB setup, reset sequence
- [ ] **Codec discovery**: Read codec vendor ID via ACPI/HDA verbs
- [ ] **Stream setup**: Channel allocation, DMA buffer mapping
- [ ] **Playback/capture**: Open/close/start/stop stream operations
- [ ] **Driver init**: `hda_init()` called from `kmain_init()`
- [x] Add `#include <drivers/hda.h>` to `kernel/include/kernel.h`

**Makefile Integration:**

- [x] Add `$(DRIVERS_DIR)/acpi.c` to `DRIVER_SRCS`
- [x] Add `$(DRIVERS_DIR)/nvme.c` to `DRIVER_SRCS`
- [x] Add `$(DRIVERS_DIR)/xhci.c` to `DRIVER_SRCS`
- [x] Add `$(DRIVERS_DIR)/i915.c` to `DRIVER_SRCS`
- [x] Add `$(DRIVERS_DIR)/hda.c` to `DRIVER_SRCS`
- [x] `USE_RUST_DRIVERS` feature flag in `toolchain.mk`
- [x] If Rust: `kernel/src/drivers/` module with `extern "C"` shims ✅ COMPLETED

**Rust Driver Stubs ✅ COMPLETED (Sep 4, 2026):**

- [x] `kernel/src/drivers/acpi.rs` — RSDP/XSDT/FADT/MADT parsing, PCI enumeration
- [x] `kernel/src/drivers/nvme.rs` — Register defines, controller structs, init/identify/block device
- [x] `kernel/src/drivers/xhci.rs` — Controller structs, port enumeration, USB speed constants
- [x] `kernel/src/drivers/i915.rs` — GPU device structs, MMIO init, GTT, framebuffer, GEM
- [x] `kernel/src/drivers/hda.rs` — Controller structs, codec enumeration, PCM streams, mixer
- [x] `kernel/src/drivers/mod.rs` — `extern "C"` FFI shims for pci_find_device, vmm_map_page, block_register, serial_printf
- [x] `kernel/src/lib.rs` — Crate root with `#![no_std]` and all module declarations

#### Phase 1: Rust Driver Implementation (Future)**

- [ ] Replace C `acpi.c` stubs with Rust implementations
- [ ] Replace C `nvme.c` stubs with Rust implementations
- [ ] Enable `USE_RUST_DRIVERS=1` feature flag
- [ ] A/B test: Build with C drivers vs Rust drivers

### 8. Security by Default

**Files:** `kernel/security/` (new), `kernel/vmm.c`, `kernel/task.c`

**Tasks:**

- [ ] Secure Boot: UEFI signed bootloader, kernel module verification
- [ ] SMEP/SMAP: Enable in CR4 at boot
- [ ] KPTI: Kernel Page Table Isolation for syscalls
- [ ] CET/IBT: Intel Control-flow Enforcement Technology
- [ ] ASLR: Full KASLR + user ASLR (PIE)
- [ ] `pledge`/`unveil`: `proc_restrict(capabilities, paths)` syscall

### 9. Network Stack (Post Dynamic Linking)

**Files:** New `kernel/net/`, `kernel/drivers/virtio_net.c`

**Tasks:**

- [ ] VirtIO net driver (QEMU `-netdev user`)
- [ ] TCP/IP stack (lwIP integration or custom minimal)
- [ ] Socket syscalls (AF_INET, AF_UNIX, SOCK_STREAM/DGRAM)
- [ ] Userspace HTTP client, DNS resolver

---

## 🔧 INFRASTRUCTURE & DEVELOPER EXPERIENCE

### 11. Cross-Platform Build System ✅ **COMPLETED**

**Files:** `Makefile`, `user_prog/Makefile`, `toolchain.mk` (new), `Dockerfile` (new), `.github/workflows/build.yml` (new), `.github/dependabot.yml` (new), `.dockerignore` (new)

**Solution Implemented:**

- ✅ Auto-detect toolchain via `CROSS_COMPILE` env var → `x86_64-elf-gcc` in PATH → `x86_64-linux-gcc` in PATH → fallback paths
- ✅ `toolchain.mk` included by both Makefiles with common flags, validation, and targets
- ✅ Dockerfile for reproducible builds (Ubuntu 26.04 + GCC 15.2 host toolchain with x86_64-elf symlinks + NASM + QEMU 10.2.1). **Verified working**: `docker build -t novatos-build .` builds the kernel image end-to-end; `docker run --rm -v $(pwd):/src novatos-build make run` launches QEMU.
- ✅ GitHub Actions CI (build, QEMU smoke test, Docker test, release on tag)
- ✅ `make toolchain-check` target with clear error messages
- ✅ `make info` shows full build configuration
- ✅ `make user` builds user programs
- ✅ Dependabot for Docker base image and GitHub Actions updates
- ✅ Rust/Cargo build integration (`USE_RUST_DRIVERS=1`, `cargo build --target x86_64-novatos.json`)
- ✅ `make rust`, `make rust-clean`, `make cargo-check`, `make rust-info` targets
- ✅ `rust-toolchain.toml`, `x86_64-novatos.json`, `.cargo/config.toml` infrastructure

### 12. Automated Testing Framework

**Files:** `tests/` (new), `scripts/shell/test-runner.sh` (new)

**Tasks:**

- [ ] Unit tests for: VMM, heap, scheduler, BTRFS tree, syscalls
- [ ] Integration tests: boot → shell → run test programs
- [ ] QEMU headless test runner with serial output parsing
- [ ] Regression tests for known bugs (timer IRQ, CoW fork, etc.)
- [ ] `make test` target running all test suites

### 13. Kernel Debugging Infrastructure ✅ **COMPLETED — Sep 4, 2026**

**Files:** `kernel/kgdb.c`, `kernel/kgdb.h`, `kernel/kdump.c`, `kernel/kdump.h`, `.gdbinit`

**Tasks:**

- [x] `kgdb` over serial (GDB remote protocol) — Full RSP implementation over COM1 (0x3F8)
  - Packet format: `$<data>#<checksum>` with ACK/NAK
  - Register read/write (`g`/`G` packets)
  - Memory read/write (`m`/`M` packets)
  - Continue (`c`) and single-step (`s`) commands
  - Software breakpoints (`Z0`/`z0` packets)
  - Signal reporting (`?` packet)
  - Query commands (`qSupported`, `qC`, `qAttached`)
- [x] Kernel crash dump (kdump) to disk / serial
  - `kdump_capture()` captures registers, task list, memory info
  - `kdump_write_serial()` outputs crash dump to COM1
  - `kdump_write_disk()` for file-based dump output
  - `kdump_trigger_crash()` called on panic
- [x] Per-CPU profiling (PC sampling via timer IRQ)
  - `kdump_profiler_init()` / `kdump_profiler_sample()` / `kdump_profiler_dump()`
  - 1024-sample PC ring buffer
- [x] Lock contention tracking and deadlock detection
  - `kdump_track_lock()` / `kdump_track_lock_release()`
  - `kdump_check_deadlocks()` scans held locks
  - 64 lock tracking slots
- [x] `sysrq` magic keys for debug dumps
  - `h` help, `c` crash, `l` locks, `p` CPU info, `t` tasks, `m` memory, `r` registers
  - `b` reboot, `o` poweroff
  - Registered via `kdump_register_sysrq()`
- [x] `.gdbinit` updated for GDB remote debugging
  - `target remote :1234`, breakpoints at `scheduler_start`, `scheduler_bootstrap`
  - Auto-connect to QEMU GDB stub
- [x] `kernel/include/kgdb.h` — GDB RSP header with full API declarations
- [x] `kernel/include/kdump.h` — Crash dump header with SysRQ, profiling, lock tracking APIs
- [x] Updated `Makefile` — Added `$(DEBUG_SRCS)`, pattern rule for `$(KERNEL_DIR)/%.c`
- [x] Updated `kernel/include/kernel.h` — Added `#include <kgdb.h>` and `#include <kdump.h>`

### 14. Documentation Updates

**Files:** `docs/`

**Tasks:**

- [ ] Keep `PROJECT_STATUS.md` current with each session
- [ ] Add architecture diagrams (memory layout, syscall flow, IRQ flow)
- [ ] Document BTRFS on-disk format assumptions
- [ ] User-mode programming guide (syscalls, libc, ELF format)
- [ ] Driver development guide (block, char, net)

---

## 📋 Suggested Implementation Order (Next Cycle)

| Sprint | Focus | Deliverable | Est. Effort | Status |
| -------- | ------- | ------------- | ------------- | ------ |
| 1 | Timer IRQ fix | Working 100Hz timer, no double fault | 1-2 weeks | ✅ Code done, needs test |
| 2 | Scheduler enable | Preemptive multitasking demo | 1 week | ✅ Code done |
| 3 | Stack guards + page fault fixes | Stable user-mode execution | 1 week | ✅ Code done |
| 4 | ATA DMA + buffer cache | 5-10x disk throughput | 2 weeks | ✅ Code done |
| 5 | BTRFS write (Phase 1) | `touch`, `mkdir`, `rm` on BTRFS (in-memory) | 2 weeks | ✅ Code done |
| 6 | Cross-platform build system | Auto-detect toolchain, Docker, CI/CD | 1 week | ✅ Code done |
| **7** | **BTRFS Phase 2 (Disk Persistence)** | `fsync`, `sync`, on-disk writes, WAL | **3-4 weeks** | 🎯 **Next** |
| **8** | **Process Groups + Job Control** | `fg`, `bg`, `Ctrl+Z` in shell | **2-3 weeks** | 🎯 **Next** |
| **9** | **Dynamic Linking (ld.so + musl)** | Run dynamically linked `hello` | **4-6 weeks** | 🎯 **Next** |
| **10** | **UEFI Bootloader (Parallel)** | `bootx64.efi`, Secure Boot stub | **2-3 weeks** | 🎯 **Parallel** |
| **11** | **Rust Migration (Incremental)** | Phase 0 done (toolchain, stubs), Phase 1 memory next | **Ongoing** | ✅ Phase 0 done |
| **12** | **Modern Drivers (NVMe/XHCI/i915/HDA)** | Rust driver stubs done, C implementations next | **4-6 weeks** | ✅ Stubs done |
| **13** | **Hybrid Kernel + IPC** | Btrfs/block in user-space servers | **3-4 weeks** | ⏳ |
| **14** | **Security by Default** | SMEP/SMAP, KPTI, ASLR, pledge | **2-3 weeks** | ⏳ |
| **15** | **Automated Testing Framework** | Unit/integration tests, QEMU runner | **2 weeks** | ⏳ |

---

## 🎯 Quick Wins (Can Do This Week)

| Task | Effort | Impact | Status |
| ------ | -------- | -------- | -------- |
| Add stack alignment debug in `irq_common` | 30 min | High (diagnostic) | ✅ Done |
| Enable `MINIMAL=1` build for faster iteration | Done | Medium | ✅ Done |
| Add `make test` target running all user programs | 1 hour | High (DX) | ✅ Done |
| Fix hardcoded toolchain path | 30 min | High (portability) | ✅ Done |
| Add QEMU `-d int` logging for IRQ debugging | 15 min | High (diagnostic) | ✅ Done |
| Document IRQ debugging steps in `DEBUGGING.md` | 1 hour | Medium | ✅ Done |
| Add `mmap` syscall (prereq for dynamic linking) | 2-3 hours | High | ✅ Done |
| Prototype UEFI bootloader with gnu-efi | 4-6 hours | High (bare metal) | ✅ Done |

---

## 🤔 Open Questions (Updated)

1. **BTRFS Phase 2 scope**: Start with metadata-only WAL (inode/dir updates), defer data checksums to Phase 3?
2. **Dynamic linking**: **musl** confirmed as libc target (cleaner than newlib, MIT license)
3. **UEFI bootloader**: Use `gnu-efi` (C) for familiarity, or minimal custom?
4. **Rust migration**: Start with memory subsystem (paging/heap/vmm) via FFI boundary?
5. **Bare metal timeline**: UEFI bootloader first, then ACPI/NVMe drivers?

---

## Appendix: Current Architecture Reference

See **[ARCHITECTURE.md](../ARCHITECTURE.md)** for complete architecture documentation including memory layout, boot flow, interrupt/exception flow, syscall convention, scheduler, memory management, filesystem, signal/IPC, device drivers, and data structures.

---

## Revision History

| Date | Changes |
| ------ | --------- |
| 2026-09-04 | **Major update**: Timer IRQ double fault fixed and scheduler enabled; IST1 for double fault; updated all architecture diagrams; syscall numbers corrected to match kernel/arch/x86_64/syscall.h; documentation deduplicated |
| 2026-09-02 | Initial creation from codebase analysis; Critical/High/Medium priorities COMPLETE; BTRFS Phase 1, ATA DMA, block cache, device files implemented |
