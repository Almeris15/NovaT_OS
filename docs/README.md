# NovaT_OS Documentation

## Current documents

| Document | Purpose |
| -------- | ------- |
| [ROADMAP.md](ROADMAP.md) | Committed scope, tracks (P/K/S/U/H/T/R), release gates, decision log |
| [STATUS_MATRIX.md](STATUS_MATRIX.md) | What is implemented, initialized in boot, and tested |
| [ARCHITECTURE.md](ARCHITECTURE.md) | System architecture and subsystem layout |
| [LONG_TERM_VISION.md](LONG_TERM_VISION.md) | Non-binding long-term ideas; not a roadmap |
| [OS_Without_Retrocompatibility.md](OS_Without_Retrocompatibility.md) | Design discussion; the chosen policy is in ROADMAP.md |

## Reference documents

| Document | Purpose |
| -------- | ------- |
| [reference/BOOT_CONTRACT.md](reference/BOOT_CONTRACT.md) | Boot handoff contract |
| [reference/USER_MODE_PROGRAMMING.md](reference/USER_MODE_PROGRAMMING.md) | User mode and syscall ABI |
| [reference/DRIVER_DEVELOPMENT.md](reference/DRIVER_DEVELOPMENT.md) | Driver development guide |
| [reference/BTRFS_ONDISK_FORMAT.md](reference/BTRFS_ONDISK_FORMAT.md) | Btrfs on-disk format |
| [reference/VM_STORAGE.md](reference/VM_STORAGE.md) | S5/G12 VM persistent data volume, init launch, version gate, and backup/rollback model |
| [reference/TIME.md](reference/TIME.md) | P5/G13 guest clock: RTC wall clock, monotonic time, syscall/shell interface, and test gate |
| [reference/NETWORK.md](reference/NETWORK.md) | G14 e1000 VM networking scope, configuration, interfaces, and test gate |
| [reference/SECURITY_MODEL.md](reference/SECURITY_MODEL.md) | T3 VM security model: trust boundaries, out-of-scope controls, and proposed gates |
| [reference/DEBUGGING.md](reference/DEBUGGING.md) | Debugging notes |
| [reference/MUSL_PORTING.md](reference/MUSL_PORTING.md) | musl porting notes |
| [reference/HARDWARE_MATRIX.md](reference/HARDWARE_MATRIX.md) | Physical-machine support matrix template |

## Archived documents

[archived/](archived/) contains historical plans and status pages. They are not
current requirements; see [archived/README.md](archived/README.md).

## Conventions

- The roadmap owns scope, ordering, and acceptance criteria.
- The status matrix owns evidence. Update it when a test result changes.
- “Implemented” does not mean “tested.” Use the status matrix, not source presence,
  when describing support.
- Planned targets (`make storage-test`, `make secureboot-test`, and similar) do not
  exist yet; do not cite them as passing gates.
