# Concept Note: An OS Without Legacy Compatibility

> This is a design discussion, not a description of NovaT_OS's implemented features, requirements, or roadmap. NovaT_OS currently boots through separate BIOS and UEFI loaders in QEMU; its compatibility policy is now recorded in the scope and non-goals section of [ROADMAP.md](ROADMAP.md).

## The trade-off

An operating system can choose not to preserve compatibility with older application interfaces, device drivers, firmware modes, or file formats. That can reduce the amount of behavior the system must maintain, but it also excludes existing software and hardware and raises the cost of migration.

“No retrocompatibility” is not a single technical setting. A project can make a different choice for each boundary:

| Boundary | Possible policy decision |
| --- | --- |
| Application ABI | Preserve selected stable interfaces, or require applications to be rebuilt |
| Driver model | Support only a deliberately selected set of modern devices |
| Firmware | Support UEFI, BIOS, or both as separate boot paths |
| File formats | Support a small documented set and reject unsupported formats |
| User interface | Evolve freely, or preserve defined interaction contracts |

These are independent decisions. For example, dropping an old application ABI does not require dropping BIOS support, and supporting BIOS does not imply support for legacy applications.

## Questions for a clean-slate design

1. Which hardware and firmware profiles are explicit support targets?
2. Which interfaces must remain stable for programs and drivers?
3. How will unsupported devices, filesystems, and executable formats fail safely?
4. What migration, compatibility, or emulation tools are needed?
5. How will the project test security and reliability gains rather than assume them?

Less compatibility can simplify a design, but it does not automatically make a system more secure, faster, or easier to maintain. Those outcomes depend on implementation quality and testing.

## Relationship to NovaT_OS

NovaT_OS's committed goal is to boot in named virtual-machine profiles and on 2-3
named physical reference machines. The project has chosen a compatibility policy at
each boundary rather than a blanket "no legacy" rule:

- **Firmware:** BIOS and UEFI are both supported, as separately tested loader profiles.
- **Applications:** static binaries only for now; dynamic linking is deferred but committed.
- **Drivers:** a deliberately small, validated set (ATA/AHCI storage, PS/2 or USB HID
  input, USB mass storage); other device classes are non-goals or deferred.
- **File formats:** Btrfs read and then single-device write support; unsupported
  formats must fail safely.
- **Trust:** Secure Boot with project-owned keys and measured boot via TPM 2.0;
  no third-party CA chain or TPM 1.2.

The committed scope, non-goals, and acceptance criteria are in
[ROADMAP.md](ROADMAP.md), and current evidence is in [STATUS_MATRIX.md](STATUS_MATRIX.md).
