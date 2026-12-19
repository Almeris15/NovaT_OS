# VM Security Model (T3)

**Status:** decided 2026-12-09 for the personal-use VM release scope.
This document records a design decision. It does not claim that any control it
lists as out of scope exists, and it does not replace the evidence in
[STATUS_MATRIX.md](../STATUS_MATRIX.md).

## Decision

The supported release is an **offline, single-user virtual machine with a
trusted console**.

- The guest does not provide an authorization boundary between users or
  programs; all ring-3 code runs with the same authority.
- The guest does not protect its data from the machine that runs it. The host,
  the QEMU process, the disk images, the per-VM OVMF variable store, the
  `swtpm` state, and the console are outside the guest's protection boundary.
- Ring 0 / ring 3 separation, NX/W^X, SMEP, per-task page tables, and validated
  user copies are **robustness boundaries**: they keep a user program from
  corrupting the kernel. They are not a multi-user security boundary.
- Secure Boot and measured boot provide **boot-image integrity evidence** on
  the UEFI profile. They do not establish user identity, confidentiality, or
  freshness.

This model is sufficient for the documented use case: one owner, one local VM,
an offline shell, and data on a host-managed `/persist` volume. It is not
sufficient for multi-user, remotely administered, secret-bearing, or
third-party-program distribution scenarios.

## Scope, assets, and layout

The release profile is QEMU `q35` / OVMF / TCG with a replaceable boot image
and a separate raw data disk (see [VM_RELEASE.md](VM_RELEASE.md)).

| Asset | Where it lives | Current protection |
| --- | --- | --- |
| Boot image and kernel | Disk 0 inside the replaceable FAT16 image | UEFI loader verifies a detached kernel signature against a key compiled into the loader; BIOS profile does not verify |
| User files | `/persist`, plaintext NovaT-extended Btrfs | Checksums and a journal detect corruption; no encryption or per-file access control |
| Console session | Framebuffer plus PS/2/USB keyboard; serial is an output/debug channel | Any host input path (QEMU monitor, display, host console) has full guest authority |
| Guest identity | One implicit `uid`/`gid` 0 | Values are stubs; every task has the same authority |
| Secrets | None defined | No keystore, no TPM sealing, no disk encryption |
| Firmware state | Per-VM OVMF variable store | Host-controlled file; only meaningful if firmware-enforced Secure Boot is enrolled |
| Measurement log | PCR 4 (loader), PCR 8 (kernel), guest-visible event log | Local evidence only; no quoting, sealing, or external verifier |

There is no persistent system root. `/bin` and the kernel are part of the
replaceable boot image; user-created files live on `/persist`.

## Trust boundaries

| Subject | Trusted for | Not trusted for |
| --- | --- | --- |
| Kernel | All guest memory, scheduling, storage, and device access | Nothing outside the guest; a kernel bug is a full guest compromise |
| Ring-3 programs | Nothing by default | Memory safety, resource use, data integrity, or protocol correctness; a program runs with full user-level authority |
| Kernel shell | Privileged configuration: `mount rw`, `rm`, `exec`, `reboot`, `shutdown` | Authorization; there is no login or identity check |
| OVMF / SeaBIOS in the VM | Boot-time firmware behavior | Physical firmware or physical TPM behavior |
| Host and QEMU | Providing the CPU, memory, devices, clock, and VM files | Guest confidentiality or integrity; the host can read and modify every guest byte |
| Release bundle | SHA-256 integrity of the artifacts it lists | Publisher identity; manifests are not signed |
| Network peer | Nothing; the network stack is a test path | Reachability, authentication, or isolation |

## What the guest does protect

1. **Kernel integrity against ring-3 code.** User mappings are NX except where
   the ELF loader or `mprotect` grants execute, writable+executable mappings are
   rejected, SMEP is enabled when the CPU reports it, user pointers are
   validated page by page before kernel copies, and the user stack has a guard
   page and an 8 MiB limit; each task also has a fixed 32-region VMA table
   supporting grow-down mappings, split/merge on partial `munmap`/`mprotect`, and
   file-backed `MAP_PRIVATE` private copies. Evidence: `make test`,
   `make memory-test`.
2. **Address-space isolation between user tasks.** Each user task has its own
   page table, `fork` uses copy-on-write, and task teardown reclaims user pages.
   Evidence: `make test` (fork/CoW isolation, 16 teardown cycles).
3. **Boot-image integrity on the UEFI profile.** Firmware verifies
   `BOOTX64.EFI` when firmware-enforced Secure Boot is enrolled, and the loader
   verifies `kernel.sig` against one compiled-in key before handoff; failures
   stop the boot. Evidence: `make secureboot-test`. Limits are listed below and
   in [SECURE_BOOT.md](SECURE_BOOT.md).
4. **Local boot measurement.** The loader measures the authenticated kernel into
   PCR 4, the kernel extends PCR 8, and the event log is readable in the guest.
   Evidence: `make measured-boot-test` with `swtpm`. The measurement is local
   evidence; it is not a remote attestation and does not gate secret release.
5. **Storage corruption containment.** Metadata and data are checksummed, a
   redo journal makes interrupted commits recoverable, unsupported or corrupt
   images are rejected without modification, and the recovery shell keeps
   running. Evidence: `make btrfs-test`, `make btrfs-trans-test`,
   `make btrfs-mutate-test`, `make btrfs-data-test`,
   `make storage-crash-test`, `make btrfs-fsck`, `make vm-storage-test`.
6. **Release-artifact integrity and host-workflow safety.** Bundle install,
   upgrade, and restore verify SHA-256 digests, refuse to overwrite existing
   disks, require a matching `NVTALLOC` data format, and are host-side
   operations on named image files (no block-device passthrough) that assume the
   VM is stopped. Evidence:
   `make vm-release-test` once the current revision has a passing run; see the
   evidence caveat at the end of this document.
7. **Failure containment.** A rejected kernel image leaves the shell running,
   a failed mutation rolls the allocator back, and a missing or rejected
   `/persist` volume falls back to the recovery shell. Evidence: `make u0-test`,
   `make storage-crash-test`, `make vm-userland-test`.

## What the guest does not protect

| Threat | Why it is not protected |
| --- | --- |
| Host process or hypervisor | The host can read and write guest RAM and disks, inject console input, snapshot or roll back the VM, and inspect `swtpm` state. No guest mechanism can prevent this; the model assumes a trusted host. |
| Host user who can modify VM files | Boot image, `/persist`, OVMF variables, and backups are ordinary host files. SHA-256 manifests detect corruption, not deliberate substitution. |
| Console observer or operator | There is no login. Anyone who can type into the guest (physical keyboard, host display, or QEMU monitor) can run the kernel shell, mount a writable filesystem, delete files, or reboot. The KGDB stub is compiled in and may read COM1 when a break is triggered, but remote KGDB is unverified. |
| One program against another | Every task runs with `uid`/`gid` 0 (`kernel/include/task/task.h` marks both as stubs). VFS mode bits do not provide an ownership model: opens do not check them, and only memfs applies a coarse write-bit check; `SYS_ACCESS` validates mode bits and an execute permission bit, but there is no complete ownership model. Any task can signal any PID (`sys_kill` has no ownership check), and every program shares `/persist`. |
| Accidental or malicious file damage by a program | A user program has full access to every file on the mounted volume and to permissive device nodes (`/dev/*` register as mode `0666`). The editor and file tools are not sandboxed. |
| Offline disk attacker | `/persist` is plaintext and its checksums (BLAKE2b data/metadata and CRC32C directory hashes) are unkeyed. An attacker can modify data and recompute checksums; there is no encryption-at-rest key. |
| Resource exhaustion | There is no OOM killer, swapping, or CPU quota. User faults can receive `SIGBUS`, and user-facing page-table construction allocation failures are recoverable (newly allocated page-table frames are released and the error is propagated); structural kernel-heap accounting corruption, kernel page-table corruption, and kernel faults still panic, and any program can consume memory or CPU. |
| Rollback to an older valid image | The loader verifies integrity, not freshness. A validly signed older `kernel.bin` plus `kernel.sig` pair still boots. There are no TPM NV counters or anti-rollback state. |
| Release substitution | Bundle manifests are unsigned SHA-256 lists. Anyone who can replace the bundle can replace its manifest; the documented model is local builds or a trusted transfer. |
| A trusted program that is compromised | Compromise of any program the owner runs is equivalent to compromising the owner's data; there is no privilege boundary to stop it. |
| Network peers | The G14 stack has no authentication, firewall, or userland API. When a supported e1000 NIC and host forwarding are configured, the kernel UDP echo service on port 7 accepts unauthenticated datagrams. The release workflow configures no forwarding, but network absence is not an enforced security control. |
| Microarchitectural and side channels | No ASLR (the ELF loader uses a deterministic base), no KPTI-style page-table isolation (the kernel is mapped in every address space), no SMAP user-copy enforcement, and no speculative-execution mitigations are claimed. |
| Physical hardware | Physical firmware, physical TPMs, and physical machines are unverified; physical durability and power loss are H0/H1 research. |
| Secrets and cryptographic keys | No secret store exists. `/dev/random` mixes timer and keyboard samples into an XOR pool; it is not a vetted CSPRNG. TPM `GetRandom` is available only when a TPM is present and is not wired into a key store. TPM sealing, PCR-bound keys, and key recovery are not implemented. |

## Selected operational assumptions

The decision is valid only while all of these hold:

- The host and its filesystem are trusted to run the VM and to protect its
  files. Host access control is the real confidentiality boundary for
  `/persist` and backups.
- Console access is equivalent to full guest authority; it is limited to the
  owner or an administrator.
- The owner runs only programs they are willing to trust with all guest data.
- The release profile is intended to be offline: the G15 workflow configures no
  host forwarding and the supported network driver binds only to the e1000 test
  device. Network absence is not an enforced security control, and the G14
  profile is a test harness, not a service.
- Releases come from a local build or an integrity-verified bundle supplied by
  a trusted channel. Publisher authenticity is not assumed.
- Wall-clock time comes from the host RTC and is informational, not a security
  input. There is no authenticated time source.
- Backups are treated as confidential: a stopped-VM backup contains the full
  plaintext data volume and firmware state.

## Out of scope (explicitly not claimed)

- Multi-user accounts, login, sessions, or console authentication.
- Enforced file ownership, permissions, ACLs, or `setuid` semantics.
- Privilege separation between programs, sandboxing, or capability-based
  confinement at runtime.
- Secret storage, key management, disk encryption, or TPM-sealed data.
- Remote attestation, measured-boot verification by a third party, or
  anti-rollback.
- Signed release manifests or claims about who built a bundle.
- Network services, firewalls, or remote administration.
- Defenses against a hostile hypervisor or host administrator.
- Side-channel and microarchitectural hardening.
- Physical-machine security, physical Secure Boot enrollment, or physical TPM
  behavior.
- Denial-of-service resistance.

## Minimum requirements before stronger claims

No identity, permission, secret, or exposure feature is added without a defined
threat, entry criteria, and a named acceptance test. The proposed gates below
are **not scheduled**; promoting one requires a roadmap decision.

| Feature | Entry criteria | Minimum implementation | Proposed gate |
| --- | --- | --- | --- |
| User identity and authentication | A named use case for more than one trust domain, or remote console access | Login or session establishment, per-task credentials set at `exec`, no ambient root, auditable credential transitions | G17 (proposed) |
| Enforced file permissions | Identity model in place | Owner/mode checks on open, read, write, unlink, rename, mkdir, and exec; make VFS mode bits an enforced ownership model; tests for allowed and denied access including `..` and device paths | G17 (proposed) |
| Privileged operations | A userland need for `mount`, reboot, time set, or device control | Narrow syscall plus capability/credential check, explicit audit, and no shell-only bypass that silently widens authority | G17 (proposed) |
| Secret storage and encryption at rest | A defined secrecy goal that distinguishes offline-media protection from live-host protection | Key generation from a vetted entropy source or TPM, TPM-sealed volume key bound to the expected PCRs, anti-rollback state, rotation and recovery procedure; test wrong PCR, missing TPM, copied disk, and old image | G18 (proposed) |
| Signed release manifests | Distribution beyond a locally built or trusted bundle | Offline release-key provisioning, detached manifest signature, verification at install/upgrade/restore, and key rotation/revocation | G19 (proposed; overlaps the open P6 item) |
| Remote attestation | An external verifier and a decision that local measurement is insufficient | TPM quote over selected PCRs, event-log validation, freshness/nonce handling, and verifier failure behavior | Not scheduled; currently a non-goal |
| Network services | An explicit requirement to expose a service, not just test connectivity | Authenticated/limited protocol handling, rate limiting, input bounds, a socket ABI, and a documented exposure model | Revise this document first |

Two rules apply to all of the above:

- A control is claimed only after a named test exercises it. Source presence is
  not evidence; use [STATUS_MATRIX.md](../STATUS_MATRIX.md).
- Any implementation that changes what the guest protects must update this
  document and the roadmap decision log first.

## Decision change process

Revisit this decision if any of the following becomes a requirement:

- storing credentials, keys, or personal data that must stay confidential from
  the host or from an offline disk attacker;
- more than one user or trust domain on the same VM;
- remote console or network administration;
- running untrusted third-party binaries;
- distributing releases to anyone outside the build owner;
- claiming physical-machine or attested-boot security.

A revision must state the asset, the threat, the trust boundary, the entry
criteria, and the acceptance test. Until then, the single-user trusted-console
model is the only supported claim.

## Evidence and review record

- Decision recorded: 2026-12-09 by the project maintainer as the T3 outcome.
- Model owner: project maintainer; review at the next release-gate review or on
  any revision trigger above.
- Supporting gates: `make test`, `make memory-test`, `make secureboot-test`,
  `make tpm-test`, `make measured-boot-test`, `make btrfs-test`,
  `make storage-crash-test`, `make btrfs-fsck`, `make scheduler-test`,
  `make concurrency-test`, `make vm-storage-test`, `make vm-release-test`,
  `make vm-userland-test`, `make vm-network-test`.
- Evidence caveat: `make vm-release-test` is the G15 gate for the release
  workflow, but the release hardening changes in the current revision have not
  yet produced a recorded passing run. Until they do, treat the G15 protection
  as implemented and locally exercised, not verified for this revision.

## References

- [ROADMAP.md](../ROADMAP.md) — T0–T3 scope, gates, and decision log
- [STATUS_MATRIX.md](../STATUS_MATRIX.md) — verified/unverified boundary
- [SECURE_BOOT.md](SECURE_BOOT.md) — key hierarchy, enrollment, limitations
- [VM_RELEASE.md](VM_RELEASE.md) — release profile, integrity contract, backup
- [VM_STORAGE.md](VM_STORAGE.md) — `/persist` layout and version gate
- [NETWORK.md](NETWORK.md) — G14 scope and exposure
- [SYSCALL_ABI.md](SYSCALL_ABI.md) — user/kernel boundary and pointer rules
- [USER_MODE_PROGRAMMING.md](USER_MODE_PROGRAMMING.md) — userland model
