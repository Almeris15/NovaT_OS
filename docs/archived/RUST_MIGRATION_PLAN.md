# NovaT_OS Language Migration Plan: C → Rust (Incremental)

## Executive Summary

**Goal**: Migrate NovaT_OS kernel from C to Rust incrementally, maintaining full functionality at each step while gaining memory safety, concurrency guarantees, and modern language features.

**Approach**: Hybrid C/Rust kernel with FFI boundaries, using `bindgen` for automatic header translation. Start with core memory subsystems, then drivers, then higher-level services.

**Timeline**: 6-12 months for core migration, with ongoing driver development in Rust.

---

## Phase 0: Toolchain & Infrastructure (Week 1-2)

### 0.1 Add Rust Toolchain to `toolchain.mk`

```makefile
# Rust toolchain
RUSTC := $(shell command -v rustc 2>/dev/null || echo "")
CARGO := $(shell command -v cargo 2>/dev/null || echo "")
BINDGEN := $(shell command -v bindgen 2>/dev/null || echo "")

# Target specification for x86_64 NovaT_OS
RUST_TARGET := x86_64-novatos.json
RUSTFLAGS := -C panic=abort -C opt-level=2 -C link-arg=-nostdlib \
             -C link-arg=-Tkernel/linker.ld -C linker=$(LD)
```

### 0.2 Create `x86_64-novatos.json` Target Spec

```json
{
  "arch": "x86_64",
  "target-endian": "little",
  "target-pointer-width": "64",
  "target-c-int-width": "32",
  "data-layout": "e-m:e-p270:32:32-p271:32:32-p272:64:64-i64:64-f80:128-n8:16:32:64-S128",
  "llvm-target": "x86_64-unknown-none",
  "os": "none",
  "executables": true,
  "relocation-model": "static",
  "code-model": "kernel",
  "linker-flavor": "ld.lld",
  "linker": "ld.lld",
  "panic-strategy": "abort",
  "disable-redzone": true,
  "features": "-mmx,-sse,+soft-float",
  "cpu": "x86-64",
  "max-atomic-width": 64
}
```

### 0.3 Create Root `Cargo.toml`

```toml
[workspace]
members = ["kernel"]
resolver = "2"

[profile.release]
panic = "abort"
lto = true
codegen-units = 1
opt-level = "z"
debug = false

[profile.dev]
panic = "abort"
opt-level = 0
debug = true

[target.x86_64-novatos]
rustflags = [
  "-C", "link-arg=-nostdlib",
  "-C", "link-arg=-Tkernel/linker.ld",
  "-Z", "build-std=core,alloc",
  "-Z", "build-std-features=compiler-builtins-mem"
]
```

### 0.4 Create `kernel/Cargo.toml`

```toml
[package]
name = "novatos-kernel"
version = "0.1.0"
edition = "2021"
description = "NovaT_OS kernel in Rust"

[lib]
name = "novatos_kernel"
crate-type = ["staticlib"]
path = "lib.rs"

[dependencies]
# No std - bare metal
core = { version = "1.0", features = [] }
alloc = { version = "1.0", features = [] }

# For FFI
libc = { version = "0.2", default-features = false, features = [] }

# For logging
log = { version = "0.4", default-features = false }

# For synchronization
spin = "0.9"

# For bit manipulation
bitflags = "2.0"

[build-dependencies]
bindgen = "0.69"
cc = "1.0"

[features]
default = []
vmm_debug = []
```

### 0.5 Create `kernel/build.rs` for bindgen

```rust
use std::env;
use std::path::PathBuf;

fn main() {
    let out_dir = PathBuf::from(env::var("OUT_DIR").unwrap());
    
    // Generate bindings for C headers we need to call from Rust
    let bindings = bindgen::Builder::default()
        .header("kernel.h")
        .header("task.h")
        .header("vmm.h")
        .header("paging.h")
        .header("heap.h")
        .header("serial.h")
        .header("panic.h")
        .header("string.h")
        .clang_arg("-I.")
        .clang_arg("-D__x86_64__")
        .clang_arg("-nostdinc")
        .clang_arg("-ffreestanding")
        .clang_arg("-m64")
        .ctypes_prefix("cty")
        .use_core()
        .no_std()
        .generate()
        .expect("Unable to generate bindings");

    bindings
        .write_to_file(out_dir.join("bindings.rs"))
        .expect("Couldn't write bindings!");
    
    // Tell cargo to rerun if headers change
    println!("cargo:rerun-if-changed=kernel.h");
    println!("cargo:rerun-if-changed=task.h");
    println!("cargo:rerun-if-changed=vmm.h");
    println!("cargo:rerun-if-changed=paging.h");
    println!("cargo:rerun-if-changed=heap.h");
    println!("cargo:rerun-if-changed=serial.h");
    println!("cargo:rerun-if-changed=panic.h");
    println!("cargo:rerun-if-changed=string.h");
}
```

### 0.6 Update Root Makefile for Cargo Integration

```makefile
# Add to Makefile
RUST_KERNEL := $(BUILD_DIR)/libnovatos_kernel.a

$(RUST_KERNEL): kernel/Cargo.toml kernel/src/**/*.rs kernel/build.rs
 @echo "[CARGO] Building Rust kernel..."
 @cd kernel && cargo build --target x86_64-novatos.json --release
 @cp kernel/target/x86_64-novatos/release/libnovatos_kernel.a $(RUST_KERNEL)

ALL_OBJECTS := $(ASM_OBJECTS) $(C_OBJECTS) $(RUST_KERNEL)
```

---

## Phase 1: Core Memory Subsystems (Week 3-6)

### 1.1 Memory Model & Primitives (`kernel/src/mm/`)

**Files to create:**

- `kernel/src/mm/mod.rs` - Module declarations
- `kernel/src/mm/page.rs` - Physical page frame management
- `kernel/src/mm/frame.rs` - Frame allocator (bitmap-based)
- `kernel/src/mm/virtual.rs` - Virtual address space
- `kernel/src/mm/page_table.rs` - 4-level page table walker
- `kernel/src/mm/mapper.rs` - Mapper with `MapTo` trait
- `kernel/src/mm/heap.rs` - Locked heap allocator

**Key types:**

```rust
// kernel/src/mm/page.rs
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PhysAddr(pub u64);
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct VirtAddr(pub u64);
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PhysFrame(pub u64);

// Frame allocator using bitmap (matches existing C implementation)
pub struct FrameAllocator {
    bitmap: *mut u8,
    total_frames: usize,
    next_free: usize,
}
```

### 1.2 Port `paging.c` → `paging.rs`

**Migration strategy:**

1. Create `kernel/src/paging.rs` with identical page table structures
2. Keep C version for now, call Rust via FFI
3. Verify with existing tests
4. Switch over

**Critical functions to port:**

- `vmm_create_page_table()`
- `vmm_map_page()` / `vmm_unmap_page()`
- `vmm_get_physical()`
- `vmm_setup_user_stack()`
- `vmm_destroy_page_table()`

### 1.3 Port `heap.c` → `heap.rs`

**Use `linked_list_allocator` or custom bump/linked-list allocator:**

```rust
use linked_list_allocator::LockedHeap;

#[global_allocator]
static HEAP: LockedHeap = LockedHeap::empty();

pub fn heap_init(start: VirtAddr, size: usize) {
    unsafe { HEAP.lock().init(start.as_mut_ptr(), size); }
}
```

### 1.4 Port `vmm.c` → `vmm.rs`

**Higher-level VMM operations:**

- Kernel heap management
- User stack guard pages
- Stack auto-growth on page fault
- Demand paging

---

## Phase 2: Synchronization Primitives (Week 5-6)

### 2.1 Port `sync.c` → `sync.rs`

**Primitives to implement:**

```rust
// spinlock.rs
pub struct Spinlock<T> { ... }
pub struct SpinlockGuard<'a, T> { ... }

// mutex.rs (for interruptible contexts)
pub struct Mutex<T> { ... }

// semaphore.rs
pub struct Semaphore { ... }

// condition_variable.rs
pub struct Condvar { ... }

// rwlock.rs
pub struct RwLock<T> { ... }
```

**Integration**: Replace C spinlocks with Rust `Spinlock<>` for compile-time borrow checking.

---

## Phase 3: Task Management (Week 7-10)

### 3.1 Task Structure (`kernel/src/task/`)

```rust
// task.rs
pub struct Task {
    pub pid: Pid,
    pub name: [u8; 32],
    pub state: TaskState,
    pub priority: u8,
    pub context: Context,
    pub page_table: PageTable,
    pub user_stack: UserStack,
    pub pgid: Pid,
    pub sid: Pid,
    pub tty_fd: i32,
    pub signal_handlers: [Option<SignalHandler>; 32],
    pub pending_signals: u32,
}

// context.rs (matches assembly context switch)
#[repr(C)]
pub struct Context {
    r15, r14, r13, r12, r11, r10, r9, r8: u64,
    rdi, rsi, rdx, rcx, rbx, rax: u64,
    rbp, rsp, rip, rflags: u64,
}
```

### 3.2 Scheduler (`kernel/src/scheduler.rs`)

- Port `task.c` scheduling logic
- Preemptive round-robin with time slices
- Signal delivery integration
- Task blocking/unblocking

### 3.3 Assembly Context Switch

**Keep existing `syscall.asm` / context switch assembly**, but ensure Rust `Context` struct matches exactly.

```asm
; context_switch.asm - called from Rust
global context_switch
context_switch:
    ; Save current context to [rdi]
    ; Load next context from [rsi]
    ; iretq to next task
```

---

## Phase 4: Device Drivers (Week 11-16)

### 4.1 Port `ata.c` → `ata.rs`

```rust
// ata.rs
pub struct AtaController {
    bmide_base: u16,
    prdt_phys: PhysAddr,
    prdt_virt: *mut PrdEntry,
}

impl AtaController {
    pub fn new(pci_device: PciDevice) -> Result<Self, AtaError> { ... }
    pub fn read_dma(&mut self, lba: u64, sectors: u16, buf: *mut u8) -> Result<(), AtaError> { ... }
    pub fn write_dma(&mut self, lba: u64, sectors: u16, buf: *const u8) -> Result<(), AtaError> { ... }
}
```

### 4.2 New Drivers in Rust (Priority Order)

1. **NVMe** (`nvme.rs`) - PCIe queue pairs, admin/submission queues
2. **XHCI USB 3.x** (`xhci.rs`) - Capability registers, TRB rings
3. **i915 Intel UHD 630** (`i915.rs`) - Modesetting + framebuffer
4. **Intel HD Audio** (`hda.rs`) - HDA controller + codec

---

## Phase 5: Filesystem (Week 17-20)

### 5.1 Port BTRFS to Rust

**Option A**: Port incrementally (read-only → write support)
**Option B**: Move to user-space server (see Phase 6)

**Recommended**: Start with read-only BTRFS in Rust as kernel module, then consider user-space server migration.

```rust
// btrfs.rs
pub struct Btrfs {
    superblock: Superblock,
    root_tree: BTree,
    extent_tree: BTree,
    chunk_tree: BTree,
    block_cache: BlockCache,
}

impl Btrfs {
    pub fn mount(device: &BlockDevice) -> Result<Self, BtrfsError> { ... }
    pub fn read_inode(&self, ino: u64) -> Result<Inode, BtrfsError> { ... }
    pub fn read_file(&self, ino: u64, offset: u64, buf: &mut [u8]) -> Result<usize, BtrfsError> { ... }
}
```

---

## Phase 6: Userspace & libc (Week 21-24)

### 6.1 Port musl libc

```toml
# kernel/Cargo.toml - add for userspace
[target.'cfg(target_os = "none")'.dependencies]
musl = { version = "1.2", features = [] }
```

### 6.2 Rust Standard Library for Userspace

```rust
// user_prog/libstd.rs
#![no_std]
extern crate alloc;

// Provide std-like API using kernel syscalls
pub mod syscalls;
pub mod fs;
pub mod net;
pub mod thread;
```

### 6.3 User Programs in Rust

```toml
# user_prog/Cargo.toml
[package]
name = "hello"
version = "0.1.0"
edition = "2021"

[dependencies]
novatos-user = { path = "../kernel/user_api" }
```

---

## Phase 7: Capability-Based IPC (Week 25+)

### 7.1 Design

```bash
┌─────────────────────────────────────┐
│           Kernel                    │
│  - Scheduling                       │
│  - VM / Page Tables                 │
│  - Interrupt Handling               │
│  - Core IPC (ipc_send/recv/call)    │
│  - Capability Table Management      │
└─────────────────────────────────────┘
          ▲           ▲           ▲
          │           │           │
    ┌─────┴─────┐ ┌───┴────┐ ┌────┴────┐
    │ FS Server │ │Block S.│ │ Dev S.  │
    │ (Btrfs)   │ │ (NVMe) │ │(XHCI)   │
    └───────────┘ └────────┘ └─────────┘
```

### 7.2 IPC Primitives

```rust
// capability.rs
pub struct Capability {
    rights: Rights,
    object: ObjectRef,
}

// ipc.rs
pub fn ipc_send(cap: Capability, msg: &Message) -> Result<(), IpcError> { ... }
pub fn ipc_recv(cap: Capability) -> Result<Message, IpcError> { ... }
pub fn ipc_call(cap: Capability, msg: &Message) -> Result<Message, IpcError> { ... }
```

---

## FFI Strategy

### 7.1 Calling C from Rust

```rust
// In Rust: extern "C" { fn c_function(); }
extern "C" {
    fn serial_puts(s: *const c_char);
    fn vmm_map_page(pt: *mut PageTable, va: u64, pa: u64, flags: u64) -> i32;
    fn task_current() -> *mut Task;
}
```

### 7.2 Calling Rust from C

```rust
// In Rust: #[no_mangle] pub extern "C" fn rust_function() { ... }
#[no_mangle]
pub extern "C" fn rust_vmm_map_page(pt: *mut PageTable, va: u64, pa: u64, flags: u64) -> i32 {
    // Rust implementation
    0
}
```

```c
// In C header: extern int rust_vmm_map_page(...);
extern int rust_vmm_map_page(void* pt, uint64_t va, uint64_t pa, uint64_t flags);
```

### 7.3 bindgen Configuration

```rust
// build.rs
bindgen::Builder::default()
    .header("kernel.h")
    .allowlist_function("serial_.*")
    .allowlist_function("vmm_.*")
    .allowlist_function("task_.*")
    .allowlist_type("task_t")
    .allowlist_type("page_table_t")
    .allowlist_var("KERNEL_BASE")
    .ctypes_prefix("cty")
    .use_core()
    .no_std()
    .generate()
```

---

## Migration Order & Dependencies

```bash
Phase 0: Toolchain ✓ (Foundation)
    │
    ├─→ Phase 1: Memory (paging, heap, vmm)
    │       │
    │       ├─→ Phase 2: Sync primitives
    │       │       │
    │       │       ├─→ Phase 3: Task/Scheduler
    │       │       │       │
    │       │       │       ├─→ Phase 4: Drivers (ATA → NVMe → XHCI → i915)
    │       │       │       │
    │       │       │       └─→ Phase 5: Filesystem (BTRFS)
    │       │       │
    │       │       └─→ (parallel) Phase 6: Userspace libc
    │       │
    │       └─→ (can start after Phase 1) Phase 7: Capability IPC
    │
    └─→ Continuous: Testing at each phase
```

---

## Risk Mitigation

| Risk | Mitigation |
| ------ | ------------ |
| Build system complexity | Keep Makefile as primary, Cargo as secondary for Rust crate |
| FFI boundary bugs | Extensive unit tests at each boundary; use `#[repr(C)]` strictly |
| Assembly compatibility | Define `Context` struct in Rust matching asm exactly; add compile-time assertions |
| Performance regression | Benchmark at each phase; use `#[inline]` and `#[cold]` appropriately |
| Panic in kernel | `panic = "abort"` + custom panic handler that halts CPU |
| Allocator fragmentation | Use `linked_list_allocator` with locked heap; monitor fragmentation |

---

## Testing Strategy

1. **Unit tests**: `cargo test` for pure Rust modules
2. **Integration tests**: QEMU + kernel boot tests
3. **Regression tests**: Run existing C test suite after each phase
4. **Fuzzing**: Use `cargo fuzz` for parsers (ELF, BTRFS, network)

---

## Deliverables Checklist

- [ ] `toolchain.mk` with Rust/Cargo/bindgen detection
- [ ] `x86_64-novatos.json` target specification
- [ ] Root `Cargo.toml` workspace
- [ ] `kernel/Cargo.toml` with build.rs
- [ ] `kernel/src/lib.rs` - crate root
- [ ] `kernel/src/mm/` - memory management
- [ ] `kernel/src/sync.rs` - synchronization
- [ ] `kernel/src/task/` - task management
- [ ] `kernel/src/scheduler.rs` - scheduler
- [ ] `kernel/src/drivers/ata.rs` - ATA driver
- [ ] `kernel/src/fs/btrfs.rs` - BTRFS (read-only)
- [ ] Updated `kernel/linker.ld` for Rust sections
- [ ] Updated root `Makefile` for Cargo integration
- [ ] Documentation: `docs/RUST_MIGRATION.md`

---

## Questions for Clarification

1. **Target Rust version**: Use stable or nightly? (nightly needed for `build-std`, `#![feature(...)]`)
2. **Allocator choice**: `linked_list_allocator` vs custom bump allocator for kernel heap?
3. **Async/await in kernel**: Use `embassy` or custom executor, or stick to synchronous?
4. **BTRFS strategy**: Port to Rust in-kernel, or move to user-space server first?
5. **Testing infrastructure**: Add CI for Rust builds (GitHub Actions)?
