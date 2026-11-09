# Concept Note: An OS Without Legacy Compatibility

> This is a design discussion, not a description of NovaT_OS's implemented features, requirements, or roadmap. NovaT_OS currently has a BIOS-based QEMU boot path; it has no established compatibility policy or bare-metal support matrix.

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

NovaT_OS's current development goal is to boot in named virtual-machine profiles and on at least one selected physical reference machine. That requires an explicit boot-compatibility policy and measured device support; it does not imply a goal of rejecting all legacy hardware. The current supported behavior and planned milestones are documented separately in [Project Status](PROJECT_STATUS.md) and [Roadmap](ROADMAP.md).
