# User-Mode Code: Status and Validation

## Scope

The repository contains code for ring-3 entry, task address spaces, page-fault handling, ELF loading, and syscall dispatch. These components are experimental. The currently verified QEMU boot reaches the kernel shell; it does not verify that user programs can be launched or that the syscall path works.

The normal kernel boot path does not call the syscall initializer, and the root image build does not include binaries from `user_prog/`. Consequently, instructions such as running `exec /test_signals` are not currently a verified test procedure.

## Source locations

- `kernel/usermode.c`: user-mode support.
- `kernel/task.c` and `kernel/task.h`: task and scheduler implementation.
- `kernel/vmm.c` and `kernel/vmm.h`: virtual memory support.
- `kernel/elf.c`: ELF loading code.
- `kernel/syscall.c`, `kernel/syscall.h`, and `kernel/syscall.asm`: syscall implementation and entry code.
- `user_prog/`: separate program and libc sources.

Presence of these files does not establish successful initialization, privilege transition, isolation, or ABI compatibility.

## Current blockers before claiming user-mode support

1. Wire syscall and user-mode initialization into the normal boot sequence with explicit failure reporting.
2. Ensure the loader validates ELF headers, segments, entry points, and address ranges before mapping them.
3. Ensure every user pointer is validated or copied safely before kernel access.
4. Define and document syscall numbers, argument registers, return values, and error conventions from the actual implementation.
5. Add an explicit image-install step for the separately built programs.
6. Add serial-visible tests for entry into ring 3, syscalls, invalid pointers, page faults, process exit, and address-space teardown.
7. Test faults and repeated process creation under QEMU before enabling timer preemption or attempting hardware.

Until those checks pass, syscall numbers and sample `exec` commands in older guides should be considered stale. See [Roadmap](../ROADMAP.md) for sequencing and acceptance criteria.
