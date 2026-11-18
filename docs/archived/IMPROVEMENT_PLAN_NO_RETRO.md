# NovaT_OS Improvement Plan: Aligning with "OS Without Retrocompatibility" Philosophy

> **Archived (superseded).** Retained for history. Current scope and milestones are
> in [../ROADMAP.md](../ROADMAP.md); current evidence is in
> [../STATUS_MATRIX.md](../STATUS_MATRIX.md). This plan's priorities (UEFI-only,
> immediate Secure Boot, Rust migration, capability API) do not reflect the
> committed roadmap.

**Date:** September 4, 2026  
**Status:** All Critical/High/Medium Complete, Planning Next Cycle  
**Reference Document:** `docs/OS_Without_Retrocompatibility.md`

---

## Executive Summary

This document analyzes the current NovaT_OS implementation against the "Non-Retrocompatible OS Design" philosophy and provides a prioritized roadmap.

**Current NovaT_OS** (as of Sep 2026) has **all Critical, High, and Medium priorities COMPLETE**:

- ✅ Timer IRQ fixed, preemptive scheduler enabled
- ✅ Stack guard pages + auto-growth (8MB max)
- ✅ Page fault → SIGSEGV/SIGBUS signal delivery
- ✅ BTRFS Phase 1 (in-memory CoW writes)
- ✅ ATA Bus Master DMA + block cache
- ✅ Device files (/dev/random, /dev/urandom, /dev/tty0-3)
- ✅ Cross-platform build system (toolchain.mk, Docker, GitHub Actions)
- ✅ Documentation (Architecture, BTRFS on-disk, User-mode, Driver guide)
- ✅ 33+ syscalls with priority-based preemptive scheduler

**Remaining Gaps vs Philosophy:**

| Principle | Current State | Gap |
| ----------- | --------------- | ----- |
| **UEFI Only Boot** | BIOS/MBR for QEMU | **Critical** - Need UEFI for bare metal |
| **Modern Language (Rust)** | Pure C | **Major** - Migration planned |
| **Hybrid/Microkernel** | Monolithic | **Major** - IPC + user-space servers |
| **New Clean 64-bit API** | POSIX-like syscalls | **Major** - Capability-based redesign |
| **Custom Hardware Drivers** | Generic PS/2, ATA | **Major** - NVMe, XHCI, i915 needed |
| **Secure Boot** | Not implemented | **Critical** - UEFI dependency |
| **Security (ASLR, SMEP/SMAP, pledge)** | Missing | **Major** |
| **Modern I/O (NVMe, USB 3.x)** | Only ATA/IDE | **Major** |

---

## Updated Sprint Plan (Next Development Cycle)

### Sprint 1: BTRFS Phase 2 - Disk Persistence (3-4 weeks) 🎯 **TOP PRIORITY**

**Goal:** Actual on-disk writes with crash consistency (WAL, extent allocation)

| Task | Files | Notes |
| ------ | ------- | ------- |
| Transaction log / WAL | `btrfs.c`, new `btrfs_trans.c` | Write-ahead logging for metadata; commit on `fsync`/`sync` |
| Extent allocation | `btrfs.c`, `btrfs_alloc.c` | Free space tree, block group management |
| Inode/item insertion | `btrfs_tree.c` | B-tree insert/delete for INODE_ITEM, DIR_ITEM, EXTENT_DATA |
| Checksums on write | `btrfs.c`, `crypto.c` | BLAKE2B for data + metadata blocks |
| Superblock atomic update | `btrfs.c` | Root tree pointer swap on commit |
| `fsync`/`sync` syscalls | `vfs.c`, `syscall.c` | Flush dirty nodes to disk |

**Keep for QEMU:** Current ATA DMA + block cache works; test with `qemu-system-x86_64 -drive file=os.img,format=raw`

---

### Sprint 2: Process Groups & Job Control (2-3 weeks) 🎯 **HIGH PRIORITY**

**Goal:** Shell job control (`fg`, `bg`, `Ctrl+Z`)

| Task | Files | Notes |
| ------ | ------- | ------- |
| Task fields (pgid, sid, tty) | `task.h`, `task.c` | Add process group, session, controlling terminal |
| Syscalls | `syscall.c`, `syscall.h` | `setsid`, `setpgid`, `getpgid`, `tcgetpgrp`, `tcsetpgrp` |
| Job control signals | `signal.c` | SIGTSTP, SIGTTIN, SIGTTOU, SIGCONT |
| Terminal control | `devfs.c`, `shell.c` | Active VT = controlling terminal |
| Shell builtins | `shell.c` | `jobs`, `fg %1`, `bg %1`, `Ctrl+Z` handling |

---

### Sprint 3: Dynamic Linking - `ld.so` + musl (4-6 weeks) 🎯 **HIGH PRIORITY**

**Goal:** Run dynamically linked programs

| Phase | Tasks | Files |
| ------- | ------- | ------- |
| 3a: ELF Dynamic Sections | Parse `.dynsym`, `.dynstr`, `.rela.plt`, `.got.plt` | `elf.c`, `elf.h` |
| 3b: Syscalls | `mmap` (MAP_SHARED), `mprotect`, `munmap`, `dlopen`, `dlsym`, `dlclose` | `syscall.c`, `vmm.c` |
| 3c: `ld.so` | User-space dynamic linker (PT_INTERP) | `user_prog/ldso/` (new) |
| 3d: libc | **Port musl** (cleaner than newlib, supports static+dynamic) | `user_prog/libc/` replace |

**Prerequisite:** Implement `mmap` syscall first (Sprint 3a)

---

### Sprint 4: UEFI Bootloader + Bare Metal Prep (2-3 weeks, Parallel) 🎯 **CRITICAL FOR BARE METAL**

**Goal:** UEFI boot for real hardware; keep BIOS for QEMU testing

| Task | Files | Notes |
| ------ | ------- | ------- |
| UEFI bootloader | `bootloader/bootx64.efi` | `gnu-efi` (C) - familiar, minimal |
| GPT parsing + ESP | `bootloader/uefi_boot.c` | Locate kernel on EFI System Partition |
| ExitBootServices handoff | `kernel/kernel_entry.asm` | Memory map, framebuffer, RSDP |
| Dual build | `Makefile` | `make` produces both `boot.bin` + `bootx64.efi` |
| Secure Boot stub | `bootloader/secure_boot.c` | Placeholder for signed bootloader |

**Strategy:** QEMU uses BIOS (`boot.bin`); Real hardware uses UEFI (`bootx64.efi`)

---

### Sprint 5: Rust Migration (Incremental, Ongoing) 🎯 **LANGUAGE TARGET**

**Goal:** Migrate kernel from C to Rust for memory safety

| Phase | Approach | Notes |
| ------- | ---------- | ------- |
| 5a: Toolchain | Add `rustc` + `cargo` to `toolchain.mk` | `x86_64-unknown-none` target |
| 5b: FFI Boundary | `extern "C"` for asm interfaces, `bindgen` for headers | Keep asm entry points in C/asm |
| 5c: Core Subsystems First | Memory (paging, heap, vmm) → Sync → Task | Highest ROI for borrow checker |
| 5d: Drivers in Rust | NVMe, XHCI, i915 as new Rust modules | `kernel/drivers/nvme.rs` etc. |
| 5e: Userspace | musl + Rust std for user programs | Long-term |

**Key Principle:** "Write a minimal, modern **Rust** driver specifically for your laptop's Intel chipset... smallest possible attack surface"

---

### Sprint 6: Hybrid Kernel + Capability IPC (3-4 weeks)

**Goal:** Move filesystems/drivers to user-space servers

| Component | Current | Target |
| ----------- | --------- | -------- |
| Btrfs Driver | In-kernel | FS Server (user) |
| Block Driver | In-kernel | Block Server (user) |
| Device FS | In-kernel | Device Server (user) |
| Network | None | Net Server (user) |
| Graphics | None | Compositor/GPU Server (user) |

**Implementation:**

1. Design capability-based IPC (not POSIX pipes)
2. Kernel IPC syscalls: `ipc_send`, `ipc_recv`, `ipc_call`
3. Move Btrfs to user-space server first

---

### Sprint 7: Modern Hardware Drivers (4-6 weeks)

**Goal:** Custom drivers for target hardware (i7-8750H / NVMe / USB 3.x / i915)

| Priority | Driver | Implementation |
| ---------- | -------- | ---------------- |
| **P0** | **NVMe** | PCIe queue pairs, admin/submission queues, TRIM |
| **P0** | **XHCI (USB 3.x)** | Capability registers, TRB rings, HID/Mass Storage |
| **P1** | **i915 (Intel UHD 630)** | Modesetting + linear framebuffer (no 3D) |
| **P1** | **Intel HD Audio** | HDA controller + codec |
| **P2** | **ACPI/PCIe** | Full enumeration, interrupt routing, power management |

**Language:** New drivers in **Rust** (Sprint 5+)

---

### Sprint 8: Security by Default (2-3 weeks)

| Feature | Implementation |
| --------- | ---------------- |
| **Secure Boot** | UEFI signed bootloader, kernel module verification |
| **SMEP/SMAP** | Enable in CR4 at boot, never disable |
| **KPTI** | Kernel Page Table Isolation for syscalls |
| **CET/IBT** | Intel Control-flow Enforcement Technology |
| **ASLR** | Full KASLR + user ASLR (PIE) |
| **Stack Canaries** | `-fstack-protector-strong` / Rust inherent |
| **pledge/unveil** | `proc_restrict(capabilities, paths)` syscall |

---

## Current Development Constraints

| Constraint | Decision |
| ------------ | ---------- |
| **QEMU Testing** | Keep BIOS bootloader (`boot.asm`) for QEMU |
| **Bare Metal** | UEFI bootloader (`bootx64.efi`) for real hardware |
| **Language** | **Rust** (not C++) - migrate incrementally via FFI |
| **Current Codebase** | C remains functional; migrate subsystem by subsystem |
| **Filesystem** | Keep Btrfs (complex but modern); move to user-space server later |

---

## Immediate Next Steps (Week 1-2)

1. **Start BTRFS Phase 2** - Implement WAL (write-ahead logging) in `btrfs_trans.c`
2. **Design UEFI bootloader** - Minimal `gnu-efi` prototype that loads kernel
3. **Add `mmap` syscall** - Prerequisite for dynamic linking
4. **Audit Rust toolchain** - Add `rustc`/`cargo` to `toolchain.mk`

---

## Appendix: Migration Strategy (C → Rust)

### Files to Eventually Rewrite in Rust

| Priority | Current C File | Target Rust Module |
| ---------- | ---------------- | ------------------- |
| **P0** | `kernel/paging.c` | `kernel/memory/paging.rs` |
| **P0** | `kernel/heap.c` | `kernel/memory/heap.rs` |
| **P0** | `kernel/vmm.c` | `kernel/memory/vmm.rs` |
| **P0** | `kernel/sync.c` | `kernel/sync.rs` |
| **P0** | `kernel/task.c` | `kernel/task.rs` |
| **P1** | `kernel/drivers/ata.c` | `kernel/drivers/nvme.rs` (new) |
| **P1** | `kernel/fs/btrfs.c` | `server/fs/btrfs.rs` (user-space) |
| **P1** | `kernel/fs/devfs.c` | `server/device.rs` (user-space) |

### Files to Keep in C (FFI Boundary)

- `kernel/kernel_entry.asm` - Assembly entry point
- `kernel/idt.asm`, `kernel/gdt.asm`, `kernel/syscall.asm` - Assembly interrupts
- `kernel/serial.c`, `kernel/console.c` - Simple drivers, low churn
- `kernel/panic.c` - Panic handler

### Build System Updates Needed

- `toolchain.mk`: Add `rustc`, `cargo`, `bindgen` detection
- `Makefile`: Cargo integration for Rust crates
- `Cargo.toml` at kernel root with `[target.x86_64-unknown-none]`
- `build.rs` for `bindgen` generation of C headers

---

## Decision Log

| Decision | Choice | Rationale |
| ---------- | -------- | ----------- |
| **Target Language** | **Rust** | Memory safety, no runtime, philosophy alignment |
| **QEMU Boot** | Keep BIOS (`boot.asm`) | Testing velocity, familiar |
| **Bare Metal Boot** | UEFI (`bootx64.efi`) | Philosophy mandate, Secure Boot |
| **UEFI Library** | `gnu-efi` (C) | Familiar, minimal, stable |
| **Dynamic libc** | **musl** | Clean, static+dynamic, MIT license |
| **Filesystem** | Keep Btrfs | Modern, CoW, already implemented |
| **Kernel Architecture** | Hybrid | Philosophy recommendation, pragmatic |
| **IPC** | Capability-based | Clean-slate, not POSIX pipes |

---

## Quick Reference: Current Working Features (Ready for Next Sprints)

| Subsystem | Status | Ready For |
| ----------- | -------- | ----------- |
| Scheduler | ✅ Preemptive | Process groups |
| VMM | ✅ Demand paging, CoW | `mmap`, Rust migration |
| Signals | ✅ 20+ signals, delivery | Job control |
| BTRFS | ✅ Read + Phase 1 writes | Phase 2 (disk persistence) |
| Block Layer | ✅ ATA DMA + cache | NVMe driver |
| Device FS | ✅ /dev/random, tty, fb | Hardware drivers |
| Build System | ✅ Cross-platform, CI | Rust toolchain |

---

**Next Action:** Begin **Sprint 1 (BTRFS Phase 2 - WAL)** and **Sprint 4 (UEFI Bootloader)** in parallel.
