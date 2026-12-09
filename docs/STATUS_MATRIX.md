# NovaT_OS Status Matrix

**Last verified:** 2026-12-08

## Release gates

Active gates:

- `make smoke-test` clean-builds the BIOS image and requires the normal kernel-mode
  shell to print `[shell] ready` within 60 seconds.
- `make test` runs the embedded user-mode integration profile and asserts hello output,
  fork/CoW isolation, demand paging, child-to-parent pipe transfer, ring-3 signal
  handling and return, task exit, shell readiness, a rejected zero-length ELF that
  leaves the shell alive, and a packaged `/bin/u0test` launch with forwarded argv
  and environment.
- `make u0-test` clean-builds the image and runs only the packaged launch check:
  a rejected zero-length ELF, a bare-name `exec u0test alpha beta bare` that
  exercises `PATH` resolution, and archive registration plus argv/env delivery.
- `make uefi-smoke-test` builds and boots the removable-media image with OVMF.
- `make bootloader-test` checks short reads, undersized disks, invalid signatures,
  malformed E820 maps, missing usable memory, oversized image claims, reserved
  regions overlapping the kernel, and the 16 MiB low-memory profile.
- `make uefi-map-test` boots fault-injected UEFI loaders and requires the malformed
  descriptor and uncovered-kernel rejection messages.
- `make acpi-test` compiles the ACPI parser for the host and requires valid
  RSDT/XSDT fixtures to parse while malformed RSDP/table/MADT fixtures are rejected.
- `make platform-test` boots the same image on SeaBIOS `pc` and `q35`, requires
  LAPIC/I/O APIC reporting plus the PIC-fallback marker, and asserts that PCI
  enumeration finds the host bridge, VGA and an injected `pci-testdev`.
- `make vm-lifecycle-test` boots QEMU `pc` and `q35`, injects shell `reboot` and
  `shutdown`, requires a second shell-ready marker after reset and QEMU process
  termination after shutdown, then checks no-storage, no-TPM, and no-framebuffer
  fallback boots. Shutdown termination uses QEMU's test-only `isa-debug-exit`
  device; this does not verify physical ACPI power-off.
- `make vm-storage-test` boots QEMU `q35` with a separate raw IDE NovaT-extended
  Btrfs data disk mounted at `/persist`. It installs `/persist/init` on the first
  boot and requires the ring-3 init marker after guest reboot and cold boot,
  verifies a guest write across reboot, cold boot, and a copied backup image,
  checks exact file contents from the host, confirms the recovery shell boots
  without the data disk, and verifies corrupt or version-mismatched disks are
  rejected without modification. This is VM-only; the `NVTALLOC` allocator state
  and NovaT journal are not generally interoperable Btrfs extensions.
- `make interrupt-test` builds with `INTERRUPT_TEST=1` and boots `pc` (PIT) and
  `q35` (LAPIC timer) through breakpoint/exception and spurious-IRQ self-tests,
  injected PS/2 keyboard input, and a timer-stress window with no fatal exception.
- `make vm-time-test` builds `VM_TIME_TEST=1` images and boots `pc` and `q35`. A
  post-scheduler kernel task requires monotonic advance and a valid, advancing UTC
  wall clock anchored from the CMOS RTC; the harness injects `date` and
  `exec /bin/timecheck`, which repeats the checks in ring 3. A second image built
  with `VM_TIME_TEST_RTC_FAULT=1` must log an unavailable RTC, still pass the
  monotonic checks, skip the wall-clock checks, report `Date: unavailable`, and
  reach the shell.
- `make vm-network-test` builds with `NET_TEST=1`, boots QEMU `pc` and `q35`
  with an e1000 and user-mode networking, and requires NIC/link detection,
  static `10.0.2.15/24` configuration, UDP loopback, ARP resolution and ICMP
  echo to gateway `10.0.2.2`. The host sends a nonce through UDP `hostfwd` to
  the guest port-7 echo service; shell `ifconfig` is exercised (`ping` and
  `ping6` commands are available but not driven by this gate).
  Static IPv6 configuration/parser is checked; NDP, ICMPv6, IPv6 UDP, and
  `ping6` are implemented, but IPv6 gateway connectivity is not currently a
  release-gate assertion. A no-NIC boot must report optional network absence
  and still reach the shell. Physical networking, TCP, DHCP/DHCPv6, DNS, and a
  user socket ABI are unverified/out of scope.
- `make u1-test` launches an embedded no-libc ET_DYN image with a
  `R_X86_64_RELATIVE` relocation and checks the output marker. That program also
  exercises anonymous `mmap`, `mprotect`, and `munmap`. This verifies only the
  self-contained PIE bootstrap; `PT_INTERP`/`ld.so`, symbol resolution,
  `DT_NEEDED`, `dlopen`, and file-backed `MAP_SHARED` remain unimplemented.
- `make memory-test` builds with `MEMORY_TEST=1` and boots a 64 MiB `pc` profile
  with SMEP exposed. The kernel allocator self-test must reject a duplicate frame
  free, a reserved-frame free, an invalid-frame free, and a kernel-heap OOM; the
  embedded ring-3 `mtest` then requires SIGSEGV/SIGBUS for a guard page, an unmapped
  read, a kernel pointer, and an NX violation, rejects W+X mappings, verifies
  duplicate unmapping is harmless, and requires controlled OOM at mmap and stack
  demand paging. Any panic or `FAILED` marker fails the gate.
- `make storage-test` builds with `STORAGE_TEST=1` and boots a 4 MiB two-disk fixture
  on `pc` (ATA PIO and bus-master DMA) and `q35` (AHCI). The kernel self-test must
  find the fixture on the second disk, read and write the scratch region, read a
  range larger than one 256-sector command, and log cache hit, invalidate, dirty
  writeback, clean-eviction, and dirty-eviction markers; the host then verifies that
  every read-only fixture sector is unchanged.
- `make btrfs-test` builds with `BTRFS_TEST=1` and boots a valid Btrfs fixture plus
  corrupt-superblock, unsupported-feature, corrupt-node, and corrupt-data variants
  on `q35`/AHCI. It requires read-only mount, `ls`/`cat`/`stat`, metadata and data
  checksum verification, safe rejection, and byte-identical fixtures after boot.
- `make btrfs-trans-test` builds with `BTRFS_TRANS_TEST=1` and boots a disposable
  journal fixture three times. Boot 1 stops after the journal commit point; the
  host kills QEMU and requires the scratch blocks to still hold the old pattern.
  Boot 2 must replay the committed transaction before mounting, then prove a
  normal commit and an aborted commit. Boot 3 tears the newest header checksum and
  requires recovery from the previous commit. The host verifies the final scratch
  pattern and the `applied` journal state.
- `make btrfs-mutate-test` builds with `BTRFS_MUTATE_TEST=1` and boots a disposable
  writable fixture (`NOVATBTRFSMUT`, carrying the `NVTALLOC` state block) three
  times. Boot 1 mounts read-write and creates a directory and files, renames one,
  unlinks another, forces a leaf split, remounts, and verifies the persisted
  entries. Boot 2 cold-boots the same state, unlinks the split files to force a
  merge/repack, remounts, creates one more entry, and verifies. Boot 3 proves the
  final state survives another cold boot. The host walks the on-disk trees
  independently to re-check the `DIR_ITEM` entries, validates the allocator state
  block, and requires the superblock generation to advance.
- `make btrfs-data-test` builds with `BTRFS_DATA_TEST=1` and boots a disposable
  writable fixture (`NOVATBTRFSDATA`) three times. Boot 1 mounts read-write,
  creates a file, writes and `fsync`s pattern A, reads it back, then stages
  pattern B and stops exactly at the journal commit point; the host kills QEMU and
  requires the on-disk tree to still describe A with the journal committed. Boot 2
  replays B, appends pattern C, truncates to 10240 bytes, `fsync`s, remounts, and
  verifies B + C[:2048] plus the untouched fixture files. Boot 3 proves the final
  content and checksums survive a cold boot. The host independently resolves the
  file by name, reconstructs its extents, verifies every data checksum, compares
  the bytes, and checks the allocator generation advanced.
- `make storage-crash-test` builds with `STORAGE_CRASH_TEST=1` and drives seven
  scenarios across disposable writable fixtures, selecting the scenario and boot
  phase through a control block in each fixture's reserved pre-journal area
  (0x1F000). It covers a
  create/read/update/reboot cycle; a transaction interrupted before the journal
  COMMITTED header (previous data survives and is not replayed); one interrupted
  after the header (the next mount replays it); a torn newest header (fallback to
  the previous applied commit); and safe rejection of a corrupt superblock, data
  block, or metadata tree block with diagnostics. The host kills QEMU at each
  interruption and independently verifies data, journal state, and allocator
  generation between boots.
- `make tpm-test` builds with `TPM_TEST=1`, requires a non-fatal boot without a
  TPM, and exercises TPM 2.0 TIS and CRB PCR read/extend plus GetRandom using
  separate `swtpm` instances.
- `make storage-absent-test` builds with `STORAGE_ABSENT=1` and requires the shell to
  start with no block device registered (`storage: optional failed`).
- `make usb-test` builds with `USB_TEST=1` and boots `q35` with `qemu-xhci`, a USB
  hub with a keyboard behind it, and a USB mass-storage fixture under `-nodefaults`
  so the USB keyboard is the only input source. It requires the controller to
  reset and start, the hub and both devices to enumerate and reach
  `SET_CONFIGURATION`, the keyboard to switch to report protocol, injected `help`
  to produce `[usbhid]` markers and the shell's `Commands:` output, a BOT/SCSI
  read/write/verify cycle on the fixture scratch area, storage and keyboard
  hotplug to disconnect and re-enumerate, `[shell] ready`, and a byte-identical
  fixture. Physical controllers and non-`q35` host controllers are not covered.
- `make secureboot-test` builds and signs a UEFI kernel, verifies the detached
  RSA-2048/SHA-256 signature, boots the signed image, and rejects missing,
  truncated, modified, and foreign-key signatures. When OVMF firmware keys and
  enrollment tools are available, it also proves that a signed loader boots under
  firmware-enforced Secure Boot and an unsigned loader is rejected.

CI runs the build and toolchain-lock check, then `make test`, `make uefi-smoke-test`,
`make uefi-map-test`, `make bootloader-test`, `make acpi-test`,
`make platform-test`, `make interrupt-test`, `make memory-test`,
`make storage-test`, `make btrfs-test`, `make btrfs-trans-test`,
`make btrfs-mutate-test`, `make btrfs-data-test`, `make storage-crash-test`,
`make tpm-test`, `make measured-boot-test`, `make usb-test`,
`make vm-storage-test`, `make vm-time-test`, and `make secureboot-test`
in parallel jobs. Each job uploads its logs and `build/log/versions.txt`.

Status meanings: **Implemented** means code exists; **Initialized in boot** means the
normal boot path calls its initializer or registration routine; **Tested end-to-end**
means the named QEMU test exercises the behavior. “Partial” means the test covers a
specific path, not the subsystem as a whole.

| Subsystem / feature | Implemented | Initialized in boot | Tested end-to-end | Evidence / limitation |
| ------------------- | :----------: | :-----------------: | :---------------: | --------------------- |
| BIOS bootloader (SeaBIOS) | Yes | Yes | Yes | `make smoke-test` reaches `[shell] ready`. |
| UEFI removable-media boot | Yes | N/A | Yes | `make uefi-smoke-test` with OVMF. |
| Boot contract (v3) | Yes | Yes | Yes | Both loaders fill the 152-byte record; the kernel validates it and logs `[boot] contract v3 source=...`; `make bootloader-test` and `make uefi-map-test` cover rejection paths. |
| Reproducible toolchain | Yes | N/A | Yes | Docker base image pinned by digest; `toolchain.lock` pins gcc, ld, objcopy, nasm, QEMU, Python, and the OVMF hash; `make toolchain-lock-check` fails on drift. |
| Test provenance | Yes | N/A | Yes | Every test target writes `versions.txt` under its build log directory (git commit/dirty state, host, tool versions, OVMF hash); CI uploads it. |
| 64-bit kernel, GDT and IDT | Yes | Yes | Yes | All 256 gates are installed with explicit types (DPL3 for 3/4/5), IST1 for #DF and IST2 for NMI; `make interrupt-test` exercises the dispatch path on `pc` and `q35`. |
| Interrupt/exception dispatch | Yes | Yes | Yes | A C dispatcher preserves the register frame, sends PIC/LAPIC EOI, and counts per-IRQ and spurious events; exception diagnostics report vector, error code, RIP/CS/RFLAGS, and CR2. Trap-class faults resume; `make interrupt-test` triggers and recovers from a breakpoint. |
| Serial console (COM1) | Yes | Yes | Yes | Used for boot and integration-test assertions. |
| VGA text console | Yes | Yes | Yes | Legacy fallback when the framebuffer record is absent or the framebuffer mapping self-test fails. |
| Paging and physical-frame allocator | Yes | Yes | Yes | Allocates from enabled usable firmware ranges and reserves boot artifacts/MMIO; requires at least 24 MiB usable RAM; `make test` exercises user-page allocation, CoW, stack guards, and anonymous mmap/munmap; `make memory-test` rejects duplicate-frame, reserved-frame, and invalid-frame frees. Malformed-map rejection is fault-injected by `make bootloader-test`/`make uefi-map-test`. |
| User address-space teardown | Yes | On demand | Yes | `make test` verifies 16 repeated fork/wait teardown cycles, exercising user-page and page-table reclamation; `make memory-test` adds duplicate-`munmap` and page-reuse coverage. |
| Kernel heap | Yes | Yes | Yes | Boot maps 256 KiB at the heap base; allocator metadata describes a 4 MiB arena; `make memory-test` requires magic validation, ignored duplicate/invalid frees, and an 8 MiB request to return NULL. |
| OOM handling | Yes | Yes | Yes | `oom_check_frames()` gates stack-demand and CoW allocation in the page-fault handler and returns `OOM_OK`/`OOM_NOFRAMES` instead of dereferencing a null frame; `make memory-test` requires `mmap` to return `MAP_FAILED` and a demand stack fault to terminate the task with SIGBUS. Kernel page-table exhaustion still panics because it indicates a kernel bug. |
| Block cache | Yes | Yes | Yes | 64-entry LRU cache with dirty write-back; `make storage-test` asserts hit, invalidate, dirty write-back, and clean/dirty eviction on `pc` and `q35`. A dirty entry whose write-back fails is retained instead of being dropped. |
| Block-device layer | Yes | Yes | Yes | Registers `ata0`/`ata1` or `ahci0`/`ahci1` with a context-based `block_ops_t`; `make storage-test` reads and writes through the registered devices, and out-of-range or zero-length transfers are rejected. |
| ATA PIO / DMA | Yes | Yes | Yes | `make storage-test` on `pc` verifies PIO and bus-master DMA reads/writes against the fixture, including transfers over the 256-sector command limit; the driver probes after selecting the unit and requires the drive to go idle before treating DMA as complete. Physical disks and DMA above 4 GiB are unverified. |
| AHCI | Yes | Yes | Yes | `make storage-test` on `q35` finds 00:1f.2 in AHCI mode, initializes ports 0/1, and verifies DMA reads/writes and multi-chunk transfers. Hotplug, port multipliers, ATAPI, and physical SATA controllers are unverified. |
| NVMe | Partial | No | No | `kernel/drivers/nvme.c` only probes PCI; every I/O operation returns `-1`. |
| USB (xHCI, HID, mass storage) | Yes | Yes | Yes | `kernel/drivers/xhci.c` resets the controller, runs polled command/event rings, enumerates root-port devices, hub child ports, and both `q35` fixtures (storage on a USB3 port, keyboard behind a hub on a USB2 port), and handles root-port and hub-port disconnect/reconnect. `usbhid.c` switches the keyboard to report protocol, polls its interrupt-IN endpoint, and translates reports into the shared keymap and keyboard ring; `usbmsc.c` implements BOT/SCSI reads, writes, and cache flush. `make usb-test` verifies injected `help`, a BOT/SCSI read/write/verify cycle, and storage/keyboard hotplug. Physical controllers and non-`q35` host controllers are unverified. |
| Framebuffer console | Yes | Yes | Partial | Both loaders report a linear framebuffer (BIOS VBE, UEFI GOP); the kernel maps it uncached, verifies it with a write/read self-test, and draws the front page and shell there (`[fb] console ready` is required by `make smoke-test` and `make uefi-smoke-test`). 15/16/24/32 bpp are packed in software and pixels are assumed to be BGR-ordered; only 32 bpp BGR is exercised by the release profiles. Physical HW mode setting is unverified. |
| APIC / I/O APIC | Yes | Partial | Partial | MADT parsing validates checksums and entry bounds, stores interrupt-source overrides, and reports LAPIC/I/O APIC addresses plus CPUID timer capability; `make platform-test` checks `pc` and `q35`. The local APIC is enabled on `q35` and its timer drives the 100 Hz tick; legacy IRQs still arrive through the PIC via LINT0 virtual-wire mode, and I/O APIC redirection entries stay masked. |
| ACPI table discovery | Yes | Yes | Yes | RSDP scan validates signature/length/checksums in the EBDA and BIOS ROM; RSDT/XSDT child tables are checksum- and bounds-checked with rejection diagnostics; TPM2 and HPET are parsed. `make acpi-test` covers valid and malformed fixtures. |
| PCI enumeration | Yes | Yes | Yes | `make platform-test` asserts host bridge, VGA and injected `pci-testdev` (1b36:0005) on `pc` and `q35`; configuration space uses CONFIG_DATA at `0xCFC`. |
| Secure Boot | Yes | Yes (UEFI) | Yes | `make secureboot-test` verifies loader and kernel signature enforcement, including signed/unsigned loader checks with OVMF firmware enrollment. Physical firmware enrollment and BIOS signing remain unverified. |
| TPM 2.0 driver | Yes | Yes | Yes (QEMU/swtpm) | `kernel/drivers/tpm.c` initializes ACPI-discovered TIS/CRB MMIO, submits TPM2 commands, and exposes PCR read/extend and GetRandom; `make tpm-test` verifies both interfaces and the non-fatal absent-device path. Physical TPMs remain unverified. |
| Measured boot | Yes (UEFI) | Yes (UEFI/QEMU) | Yes (QEMU/swtpm) | `make measured-boot-test` verifies firmware/loader/kernel event ordering, shell dump, and reproducible PCR 8 values across fresh swtpm states. BIOS and physical firmware remain unverified. |
| Event Log / Measured Boot Record | Yes (UEFI) | Yes (UEFI/QEMU) | Yes (QEMU/swtpm) | The UEFI loader copies the firmware TCG2 log after measuring the authenticated kernel into PCR 4; the kernel extends PCR 8 and appends its Event2 entry. Text is available at `/sys/kernel/measured-boot/log` and over serial. BIOS leaves the log absent. |
| Hardware support matrix | No | N/A | No | Physical reference machines unverified (H0). Two-disk fixture tested in QEMU only. See [ROADMAP.md](ROADMAP.md) H-track for per-machine documentation requirements and firmware settings. |
| Dynamic linking | Partial | No | No | `user_prog/ldso` and `test_dlopen.c` are experiments; not packaged or verified. |
| Btrfs read path | Yes | Yes | Yes | `make btrfs-test` mounts a deterministic fixture read-only at `/disk`, verifies superblock/tree/data checksums, resolves paths, and exercises `ls`/`cat`/`stat`; bad superblock, unsupported features, bad metadata, and bad data are rejected safely. |
| Btrfs transaction journal | Yes | Yes | Yes | `btrfs_trans.c` writes a block-level redo journal to the reserved first megabyte, commits with a synced header, replays committed entries before tree validation, and recovers from a torn newest header via the alternating slot. `make btrfs-trans-test` covers the crash point, replay, commit, abort, and torn-header fallback. |
| Btrfs tree mutation | Yes | Yes | Yes | `btrfs_mutate.c` rebuilds the affected tree from a key-ordered item list, CoW-allocates and journals new blocks, and commits new FS/checksum/root-tree roots and the superblock; `make btrfs-mutate-test` proves create/rename/unlink and leaf split/merge survive remount and cold boot, with an independent host-side tree walk. |
| Btrfs data path | Yes | Yes | Yes | `btrfs_data.c` rewrites a file's 4 KiB data blocks, journals each block, hashes it with BLAKE2b-256, and adds `EXTENT_CSUM` items; the mutation engine prunes checksums for freed data and updates the FS and checksum root items in the same transaction. `make btrfs-data-test` proves write/fsync ordering, crash-point replay, append, truncate, remount, and cold-boot persistence with an independent host-side data/checksum walk. Writes are bounded to 128 KiB per file and the extent tree is not updated. |
| Btrfs durability / crash matrix | Yes | Yes | Yes | `make storage-crash-test` covers create/read/update/reboot persistence, interruption before and after the journal COMMITTED header, torn-header fallback, and safe rejection of corrupt superblock, data, and metadata tree blocks. The host kills QEMU at each interruption point and independently verifies the on-disk data, journal state, and allocator generation; the kernel verifies recovery or rejection on the next cold boot. Physical power loss and physical-media durability remain unverified. |
| VM persistent volume (S5/G12) | Yes | Yes | Yes (QEMU) | `make vm-storage-test` mounts a second raw IDE disk at `/persist`, installs `/persist/init` from the packaged `/bin/persist_init`, and requires that ring-3 init to run after the first boot, a guest reboot, a cold boot, and a copied backup image. The host verifies exact file contents and checksums, and missing, corrupt-superblock, and unsupported-allocator-version volumes must fall back to the shell without modification. This is a persistent data volume, not a persistent system root; there is no GPT discovery and no general Btrfs write interoperability. Physical media and power loss remain unverified. |
| Guest clock / time (P5/G13) | Yes | Yes | Yes (QEMU) | The CMOS RTC is read once at boot (torn-read retry, BCD/binary, 12/24-hour, FADT century) and anchored as UTC; the 100 Hz tick provides monotonic time and advances the wall clock. `CLOCK_REALTIME` fails without a valid anchor while `CLOCK_MONOTONIC` always works. `make vm-time-test` covers `pc`, `q35`, the shell `date` command, ring-3 `/bin/timecheck`, and a fault-injected invalid-RTC boot. There is no NTP, timezone, paravirtual clock, RTC write, or physical-machine validation. |
| DevFS | Yes | Yes | No | Initialized and mounted at `/dev`; device-node I/O is not asserted. |
| VFS | Yes | Yes | Partial | Userland uses VFS-backed `openat` create/truncate, read/write, rename, unlink, and fsync calls; fd 0 is console TTY input and ordinary file descriptors begin at 3. `make vm-userland-test` verifies editor-save rejection on exhausted/read-only volumes without changing existing file bytes, shell built-in listing/move/remove, cold-boot persistence, and missing/rejected-volume recovery. Full directory-entry delivery to user programs and broader media I/O error coverage remain outstanding. |
| Syscall dispatch | Yes | Yes | Yes | Embedded user program exercises write, fork/wait, pipe, signal and exit paths. |
| Syscall argument forwarding (4–6) | Yes | Yes | Yes | `make test` exercises all six arguments through anonymous `mmap`, including fixed-address flags and rejection of unsupported fd/offset values. |
| User mode / ring-3 transition | Yes | Yes | Yes (`make test`) | Embedded ELF enters ring 3 and returns to kernel scheduling. |
| Task scheduler | Yes | Yes | Partial | Integration test exercises task creation, blocking/exit and scheduling; fairness is not established. |
| PIT timer IRQ | Yes | Yes | Yes | IRQ0 is unmasked at scheduler start on the `pc` profile and drives `scheduler_tick()` at 100 Hz; `make interrupt-test` verifies the tick delta over a 60 s window. |
| LAPIC timer | Yes | Yes (`q35`) | Yes (`q35`) | Enabled on the q35 host bridge after a CPUID APIC check and PIT calibration; `make interrupt-test` confirms 100 Hz on `q35`. The PIT remains the fallback when calibration or the CPUID check fails. |
| Timer-driven preemption | Yes | Yes | Partial | Both tick sources are verified at 100 Hz and software `int $0x20` yields no longer advance the wall clock; general kernel-task context switching and fairness are not validated. |
| Signals | Yes | Yes | Yes (`make test`) | Self-sent SIGUSR1 runs a handler at CPL3 and returns through `SYS_SIGRETURN`. |
| Fork and copy-on-write | Yes | Yes | Yes (`make test`) | Child writes shared data; parent verifies its original value after the CoW fault. |
| Demand paging | Yes | Yes | Yes (`make test`) | Test touches and verifies 32 KiB of user stack pages. |
| Pipes | Yes | On demand | Yes (`make test`) | Forked child writes a payload and parent verifies it. Reads are non-blocking. |
| ELF loading | Yes | Yes | Yes (`make test`) | The embedded hello ELF and `/bin/u0test` (from the static archive, loaded through VFS) are entered in ring 3; `make test`/`make u0-test` assert argv and environment delivery. `make u0-test` also requires a zero-length image to be rejected with the shell still running, and a bare-name launch to resolve through `PATH`. |
| Keyboard IRQ (IRQ1) | Yes | Yes | Yes (`make interrupt-test`) | IRQ1 is unmasked at scheduler start; injected PS/2 scancodes produce serial `[kbd]` markers and execute `help` in the shell. The same gate switches to the French AZERTY layout with `keymap fr` and runs `keymap` from AZERTY positions before switching back. Physical keyboards remain untested. |
| KGDB remote stub | Yes | Yes | No | Compiled into the normal build and `kgdb_init()` is called; remote GDB session is untested. |
| Kdump infrastructure | Yes | No | No | Compiled, but `kdump_init()` is deliberately deferred. |
| Standalone user programs packaged in image | Yes | Yes | Yes (`make test`, `make u0-test`) | The clean build embeds the static `/bin` archive and the boot path registers it in memfs; shell `exec` launches `/bin/u0test` with argv and environment, and `make u0-test` launches it by bare name to prove `PATH` resolution. A rejected image restores the caller's address space and ring instead of stranding the shell. Only the curated subset is packaged; runtime disk `exec` is unverified. |
| Console userland (U2/G16) | Partial | Yes | Partial (`make vm-userland-test`) | `editor` creates, reopens, edits, and saves a text file; `fileutil copy` runs after shell recovery from `exec`; shell `ls`/`mv`/`rm` are exercised; and another copy runs after a cold boot on a VM-only writable `/persist` volume. The host verifies exact bytes and safe save rejection on exhausted/read-only volumes; missing/rejected-media recovery also keeps the shell available. Userland directory iteration, general guest installation, and broader device-I/O errors remain incomplete. |
| VM release/install (P6/G15) | Yes (personal-use VM profile) | Yes | No (latest changes not rerun) | A prior local run covered the SHA-256 bundle, 128 MiB NovaT volume, q35/OVMF/TCG install/upgrade/rollback, stopped-VM backup/restore, and `/persist` marker. Current changes add open-flag enforcement, verifiable installed manifests, OVMF identity in VM metadata, and failed-boot rollback coverage; rerun `make vm-release-test` before treating this revision as tested. Manifest authenticity, physical disks, power-loss, and Btrfs interoperability are not claimed. |
| QEMU, KVM, swtpm, VirtualBox VM profiles | Yes | Yes | Partial | `make vm-matrix-test` records host-supported profiles; QEMU `pc`/`q35` TCG, OVMF, TIS/CRB swtpm and measured-boot profiles pass in their named gates. VirtualBox 7.2.22+ BIOS/PIIX3 baseline and I/O-APIC/HPET-off PIT/PS/2 fallback boot were captured 2026-12-06. KVM gate is integrated, but this WSL host's `/dev/kvm` is unusable (`failed to initialize kvm: No such device`), so no KVM boot is claimed. Supplemental VirtualBox ATA PIO/DMA currently stalls in the storage self-test and is unverified. See [VM_MATRIX.md](reference/VM_MATRIX.md). |
| G11 VM lifecycle | Active | Yes | No | `make vm-lifecycle-test` passes on QEMU `pc` and `q35` (guest reboot then shell restart; guest shutdown then QEMU termination), and verifies shell readiness with storage, TPM, and framebuffer absent. Shutdown uses a test-only `isa-debug-exit`; this is not physical ACPI power-off evidence. Latest run: 2026-12-06, `build/h2-g11/vm-lifecycle/log/`. |

## What the tests do not establish

| Area | Current limitation |
| ---- | ------------------ |
| Btrfs root mount and disk writes | Normal boot does not automatically mount a Btrfs volume as `/`. `make btrfs-test` mounts `/disk` read-only; `make btrfs-trans-test` journals block images on a disposable fixture; `make btrfs-mutate-test` performs metadata-only create/rename/unlink on a disposable writable fixture; `make btrfs-data-test` writes, appends, truncates, and verifies file data and checksums across reboots on a disposable writable fixture; `make storage-crash-test` adds interrupted commits, torn-header fallback, and corruption rejection. The extent tree is not updated, writes are bounded to 128 KiB per file, and physical power loss is not exercised. |
| Disk I/O and DMA | `make storage-test` covers ATA PIO/DMA on `pc` and AHCI on `q35` in QEMU. Physical disks, hotplug, ATAPI, port multipliers, error recovery, and DMA buffers above 4 GiB are not exercised. |
| DevFS device operations | `/dev` is mounted, but reads/writes through device nodes are not asserted. |
| Keyboard input | QEMU-injected PS/2 scancodes are verified by `make interrupt-test`; QEMU-injected USB HID boot-protocol keys are verified end-to-end by `make usb-test`. Both gates also switch to French AZERTY with the shell `keymap fr` command and back to US, and both input paths share one layout table. A physical keyboard and other layouts are not covered. |
| Scheduler policy | `make scheduler-test` verifies deadline sleep, input bounds, timer-driven equal-priority fairness, priority selection, task exit/wait, and a 60-second stress run. `make storage-absent-test` reaches the shell with no IDE device. Mutex/semaphore contention is not covered by a dedicated runtime stress test; physical scheduling behavior remains unverified. |
| VirtualBox profile | The 7.2.22+ BIOS/PIIX3 baseline and I/O-APIC/HPET-off PIT/PS/2 fallback boot are captured on a Windows/WSL host (2026-12-06); logs are under `build/h2-native/log/`. Older releases and EFI/AHCI/NVMe modes are unsupported. The supplemental ATA PIO/DMA fixture test currently stalls after `[storagetest] start`; storage is not verified. |
| User page-fault policy | Demand allocation is restricted to the declared downward-growing user stack, with an 8 MiB limit and a bottom guard page. `make test` verifies guard-page rejection; other invalid user faults terminate the task, while kernel faults panic. VMA policy for arbitrary mappings is not implemented. |
| Signal contexts | The test covers a self-sent signal delivered at a syscall-return boundary. Delivery from asynchronous/timer or fault contexts is not established. |
| Pipe semantics | Reads are non-blocking; full writes fail. Endpoint lifetime/refcount behavior across process exit and fork is not comprehensively tested. |
| User-program ABI | The embedded hello path and six-argument anonymous `mmap` are tested. File-backed `mmap` and most standalone binaries remain unverified as executable programs. |
| Dynamic linking and disk `exec` | No verified dynamic loader or runtime loading of packaged programs. |
| IPC beyond pipes | Capability/message IPC APIs are not covered by the integration test. |
| OOM behavior | User stack and CoW faults return SIGBUS through `oom_check_frames()`; kernel heap and page-table exhaustion still panic, and there is no OOM killer or swapping. |
| Network and power management | Not implemented/verified as end-to-end features. |
| ISO boot path | `make iso` is not a validated boot path. |
| Physical hardware | BIOS and UEFI verification is in QEMU; physical machines are untested. |
| Secure Boot | UEFI loader/kernel signing and OVMF enforcement are verified by `make secureboot-test`; physical-machine setup, a Microsoft/third-party signed shim, and BIOS signing remain unverified. |
| TPM and measured boot | TIS/CRB PCR and RNG commands plus UEFI measured boot are tested with `swtpm`; physical TPM/firmware behavior and BIOS measured boot are unverified. |
| USB | xHCI bring-up, root-port and hub enumeration, report-protocol HID keyboard input, BOT/SCSI mass storage, and storage/keyboard hotplug are verified on `q35` by `make usb-test`; physical controllers and non-`q35` host controllers are untested. |
| AHCI and NVMe | AHCI is verified on the `q35` QEMU profile; NVMe is a PCI probe stub and every I/O operation returns `-1`. |
| Block-layer coverage | `make storage-test` reads and writes raw fixture sectors on the storage transport; `make btrfs-test` separately asserts the Btrfs/VFS read path and fixture rejection behavior. |
| Writable Btrfs durability | Metadata transactions (create/rename/unlink, tree split/merge) and file data writes (create/append/truncate) are CoW-committed through the S1 journal and survive remount and cold boot on the disposable `NVTALLOC` fixture. Data blocks are hashed and stored as `EXTENT_CSUM` items, and checksums for replaced data are pruned in the same transaction. `make storage-crash-test` adds create/update/reboot persistence, interruption before and after the commit point, torn-header fallback, and safe rejection of corrupt superblock, data, and metadata blocks. Writes are bounded to 128 KiB per file, the extent tree is not updated, and the journal is not a Btrfs log tree, so images mutated through it are not expected to mount in another Btrfs implementation. Physical-media power loss is untested. |
| CI gate coverage | CI runs G0-G4 (build, toolchain lock, user mode, UEFI smoke, UEFI map faults, loader faults) plus `make acpi-test`, `make platform-test`, `make interrupt-test`, `make memory-test`, `make storage-test`, `make btrfs-test`, `make btrfs-trans-test`, `make btrfs-mutate-test`, `make btrfs-data-test`, `make storage-crash-test`, `make tpm-test`, `make measured-boot-test`, and `make usb-test` under TCG only. G11 is currently a local gate, not in CI. `/dev/kvm` and physical machines are not exercised in CI. |
| Windows native build | No native Windows build script exists. Windows hosts build inside the pinned Docker image or WSL; `make` and `nasm` are not installed natively. |

## Build toolchain verification

The repository's `Dockerfile` uses Ubuntu 26.04 and installs host GCC/binutils, NASM,
QEMU, and image utilities. The project defaults to host tools when no cross-compiler
prefix is available, while allowing `CROSS_COMPILE` overrides. The configured
`novatos-build` container has been used for kernel builds and QEMU smoke tests; exact
package versions may change with the base image.

## Revision History

| Date | Changes |
| ---- | ------- |
| 2026-12-06 | Implemented G11 `make vm-lifecycle-test`: QEMU `pc` and `q35` guest reboot/shutdown plus optional storage/TPM/framebuffer absence fallback. Shutdown relies on QEMU `isa-debug-exit`; physical ACPI power-off is not claimed. Gate passed locally in WSL; it is not yet in CI. |
| 2026-12-06 | Implemented H2 VM matrix tooling: added `make kvm-test` with a usable-accelerator probe and BIOS/UEFI boots, plus `make vm-matrix-test` for host-dependent PASS/FAIL/SKIP evidence. Captured VirtualBox 7.2.22+ BIOS/PIIX3 baseline and PIT/PS/2 fallback boots on Windows/WSL; KVM was unavailable despite `/dev/kvm` being exposed. Fixed a T1 harness race by waiting for shell readiness after early TPM self-test markers. Added `docs/reference/VM_MATRIX.md`. VirtualBox supplemental ATA storage remains unverified. |
| 2026-12-06 | Completed S4/G6: added `STORAGE_CRASH_TEST` and `make storage-crash-test`, a seven-scenario power-loss matrix over disposable writable Btrfs fixtures. The kernel selects the scenario/phase from a control block in the fixture's reserved pre-journal area (0x1F000); the host kills QEMU at each interruption and independently verifies data, journal state, and allocator generation. Coverage includes the create/read/update/reboot cycle, interruption before the COMMITTED header (previous data survives, no replay), interruption after it (next mount replays), torn newest header (fallback to the previous applied commit), and safe rejection of a corrupt superblock, data block, or metadata tree block with diagnostics. The crash hook syncs journal entries before halting; corrupt-data detection uses the existing BLAKE2b `EXTENT_CSUM` check. Physical-media writes remain gated by `NVTALLOC`, and hardware power loss stays under H0/H1. |
| 2026-12-05 | Completed S3: `btrfs_data.c` implements bounded file writes, truncate, and a synchronous `fsync`/`sync` barrier. A write reads the current file back through the verified read path, merges the new bytes, allocates 4 KiB data blocks, journals each block, hashes it with BLAKE2b-256, and adds `EXTENT_CSUM` items; `btrfs_mutate.c` rebuilds the checksum tree, prunes checksums for freed data ranges, and updates both FS and checksum root items in one transaction. Added shell `truncate`/`sync` and `/disk` `echo` support. Added `make btrfs-data-test`: three boots (write/fsync/crash-point, replay/append/truncate/remount, final cold boot), a host-side data/checksum walk, and allocator/generation checks. Writes are bounded to 128 KiB per file; the extent tree is still not updated. |
| 2026-12-05 | Completed S3: `btrfs_data.c` implements bounded journaled writes and truncate; each 4 KiB data block is BLAKE2b-256 hashed and recorded in `EXTENT_CSUM`, while the mutation engine prunes freed checksums and commits the FS/csum/root trees, superblock, and allocator state in one journal transaction. Writes commit synchronously, so `fsync`/`sync` is a durability barrier. Added shell `truncate`/`sync` and writable `/disk` echo support. `make btrfs-data-test` covers write/fsync, crash-point ordering, replay, append, truncate, remount, and cold boot with independent host-side data/checksum verification. Whole-file rewrites are limited to 128 KiB; the extent tree remains unupdated. |
| 2026-12-03 | Completed S1: added a block-level redo journal for Btrfs (`btrfs_trans.c`) in the reserved first megabyte, with a synced COMMITTED header as the commit point, replay before tree validation, per-entry checksums over target/length/payload, abort, and alternating header slots for torn-write recovery. Added `make btrfs-trans-test`, which stops at the commit point, kills QEMU, verifies the pre-commit state, requires replay on the next boot, and covers commit, abort, and torn-header fallback. File-level writes still do not use the journal. |
| 2026-12-03 | Reconciled the USB rows with the gate: `make usb-test` now covers report-protocol HID input, hub child enumeration, BOT/SCSI read/write/verify, and storage/keyboard hotplug on `q35`; boot-protocol-only and "not implemented" wording removed. Also rewrote `docs/reference/BTRFS_ONDISK_FORMAT.md` to describe the real on-disk layout used by the S0 read path. |
| 2026-12-02 | Fixed `console_printf` so length modifiers (`%llu`/`%lu`), width/zero padding (`%02u`, `%08x`), and precision are handled; `date` now prints `HH:MM:SS` from `timer_get_seconds()` (100 Hz ticks) instead of dividing milliseconds, and `top` formats memory without floating point. Added runtime keyboard layouts: `keymap us / fr` switches US QWERTY and French AZERTY for both the PS/2 and USB HID paths, including the AltGr number-row characters on AZERTY; `make interrupt-test` and `make usb-test` now exercise the round trip. |
| 2026-12-01 | Finished U0 coverage: `make u0-test` now rejects a zero-length ELF (the shell must survive), launches the packaged binary by bare name to exercise `PATH` resolution, and requires the `[U0] bare-name PATH resolution PASSED` marker. Fixed `exec` staging so a timer tick cannot clobber the new user entry, and made a rejected image restore the caller's page table, ring, stack bounds, and context instead of leaving the shell stranded in ring 3. |
| 2026-11-28 | Updated ROADMAP.md with new sections (Security Testing Matrix, Crash Recovery Plan, CI Test Coverage Mapping, Change Advisory/Rollback Process, Deferred Features Tracking); fixed H2 VM matrix contradiction (q35 profile marked complete); updated U0 and T-track status; changed last verified from 2026-11-26 to 2026-11-28. |
| 2026-11-26 | Completed K2b phase 2: a boot-protocol HID keyboard is switched to boot mode, configured with an interrupt-IN endpoint, and polled; `usbhid.c` translates the 8-byte report into the shared keyboard ring. `make usb-test` now boots with `-nodefaults`, injects `help`, and asserts `[usbhid]` markers plus the shell's `Commands:` output. Fixed initial kernel-task stack alignment. Report-protocol HID, BOT/SCSI, hubs, and hotplug remain. |
| 2026-11-25 | Completed K2b phase 0 & 1: added the xHCI PCI probe, the `USB_TEST` profile with a `q35`/`qemu-xhci`/`usb-kbd`/`usb-storage` fixture, and the `make usb-test` baseline (probe, shell, untouched fixture); added it to CI. No enumeration, HID, or mass storage yet. The xHCI driver resets/starts the controller, runs polled command/event rings, resets root ports, and enumerates the `q35` keyboard and mass-storage device through descriptors and `SET_CONFIGURATION`; `make usb-test` now asserts enumeration. HID input, BOT/SCSI, hubs, and hotplug remain. |
| 2026-11-23 | Completed K2a: ATA PIO and bus-master DMA on `pc` plus a new AHCI driver on `q35`, with the block-device layer and 64-entry write-back block cache exercised by `make storage-test` (fixture read/write, >256-sector transfers, cache hit/invalidate/writeback/eviction, host-side read-only fixture verification) and `make storage-absent-test`; added `make storage-test` to CI. Documented the AHCI direct-map ABAR alias, the 32-bit PRD limit, and the storage-gate scratch region. |
| 2026-11-20 | Completed K0: controlled OOM checks (`kernel/mm/oom_handler.{c,h}`, `make memory-test`), user-mode fault-injection suite (`user_prog/mtest.c`), kernel allocator self-test (`kernel/mm/memtest.c`), NX/W^X enforcement, and SMEP. Added `make memory-test` to the CI gate matrix and updated ROADMAP/STATUS_MATRIX evidence. |
| 2026-11-19 | Completed P4: explicit IDT gate types and IST stacks, unified exception/IRQ dispatch with preserved frames and centralized EOI, exception diagnostics with CR2, spurious IRQ7/IRQ15 handling, keyboard end-to-end coverage, and a q35 LAPIC timer with PIT fallback; added `make interrupt-test` (60 s stress on `pc` and `q35`). |
| 2026-11-18 | Completed P1, P2 & P3: Added the boot-contract v3 framebuffer, signature, and TCG2 event-log records; UEFI GOP handoff and kernel-side validation; the 24 MiB usable-memory minimum; BIOS map/size fault injection and `make uefi-map-test`; updated gate and CI coverage.Framebuffer console on both firmware paths (BIOS VBE, UEFI GOP) with an uncached VMM mapping and a mapping self-test; `[fb] console ready` is a required smoke-test marker; `UEFI_TEST_MAP_FAULT=3` covers map mutation between `GetMemoryMap` and `ExitBootServices`. ACPI RSDP/RSDT/XSDT validation with checksums and bounds, interrupt-source overrides, TPM2/HPET discovery, LAPIC/I/O APIC and timer reporting on the PIC fallback; added `make acpi-test` and `make platform-test` (`pc`/`q35` PCI completeness); fixed PCI config-data reads and the host build toolchain defaults. |
| 2026-11-17 | Aligned with the restructured roadmap: added AHCI, NVMe, USB, GOP console, APIC, Secure Boot, TPM/measured boot, hardware matrix, dynamic linking, and Btrfs write-path rows; listed planned release gates and current CI gaps. Then completed P0: CI runs the build, toolchain lock check, user-mode test, UEFI smoke test, and bootloader fault test; every test records `build/log/versions.txt`; Docker base image and toolchain are pinned. Recorded the UEFI loader kernel-reserve constraint and the reduced kdump buffer. |
| 2026-11-16 | Updated firmware-backed allocator, stack fault policy, teardown, syscall bridge, and Docker test evidence; retained limitations for OOM, malformed-map, and stress coverage. |
| 2026-11-15 | Reconciled boot initialization and test claims with current source and QEMU evidence; recorded CoW, demand paging, signal, and pipe integration coverage, the syscall argument 4–6 forwarding gap, and unverified filesystem/device limitations. |
| 2026-11-09 | Recorded the project status baseline for boot, kernel subsystems, and the build environment. |
