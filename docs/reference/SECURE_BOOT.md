# Secure Boot (T0)

NovaT_OS verifies the kernel image on the UEFI boot path. The build signs
`kernel.bin` with a project-owned RSA-2048 key, the loader carries the matching
public key, and the loader refuses to hand off an image whose signature is
missing, malformed, or does not match. Firmware authenticates the loader itself
(`BOOTX64.EFI`) through the standard UEFI Secure Boot `db`.

Status: implemented and gated by `make secureboot-test` (see
[`STATUS_MATRIX.md`](../STATUS_MATRIX.md)). Measured boot (PCRs) is T2 and is not
part of this work.

## Scope

Covered:

- key generation for the kernel signing key and for the loader PK/KEK/db chain;
- a deterministic, detached kernel signature produced by the build;
- loader-side RSA-2048 / SHA-256 verification before handoff, fail closed;
- the boot contract carrying the verified signature record to the kernel;
- an OVMF enrollment tool (`scripts/shell/enroll-ovmf-keys.sh`);
- negative tests for unsigned, truncated, modified, and foreign-key images.

Not covered (see the roadmap):

- TPM 2.0 and PCR validation (T1), measured boot (T2);
- signing the BIOS loader; the BIOS profile has no Secure Boot and boots the
  kernel unsigned, by design;
- a Microsoft-signed shim or third-party CA chain;
- physical-machine enrollment beyond the documented procedure.

## Trust chain

```bash
firmware db  --authenticates-->  BOOTX64.EFI  --authenticates-->  kernel.bin
```

1. Firmware verifies the PE/COFF signature of `BOOTX64.EFI` against the `db`
   certificates (standard UEFI Secure Boot, handled by firmware).
2. `BOOTX64.EFI` verifies `\kernel.sig` against the public key compiled into it.
3. The loader publishes the verified blob through `boot_params_t.signature`; the
   kernel validates the record's bounds and logs
   `[boot] kernel signature=present`.

The loader's own key is compiled in, so a loader can never be built without a
trusted key: `build/trusted_kernel_key.h` is generated from `SECUREBOOT_KEY` and
is a hard dependency of the UEFI build.

## Key hierarchy

| Key | Algorithm | Purpose | Lifetime |
| --- | --------- | ------- | -------- |
| Kernel signing key | RSA-2048, PKCS#1 v1.5 / SHA-256 | Signs `kernel.bin`; public half is compiled into the loader | Long (per release series) |
| PK (Platform Key) | RSA-2048, X.509 | Establishes platform ownership in firmware | Very long |
| KEK (Key Exchange Key) | RSA-2048, X.509 | Authorizes `db`/`dbx` updates | Long |
| db (Signature Database) | RSA-2048, X.509 | Certifies `BOOTX64.EFI` | Long |
| dbx | — | Revocation list (firmware/vendor supplied) | Updated as needed |

The kernel key and the firmware key chain are separate on purpose: rotating the
kernel key does not touch firmware variables, and a compromised firmware key does
not automatically invalidate released kernels.

## Generating keys

Kernel signing key (repository tool, no dependencies):

```bash
python3 scripts/python/novat-sign.py keygen --out /secure/novatos/kernel.key
# writes /secure/novatos/kernel.key (mode 0600) and /secure/novatos/kernel.pub
```

Use `--bits 2048`. The loader implements RSA-2048 only; other sizes are rejected
by the key loader.

Firmware chain (openssl, wrapped by the enrollment tool):

```bash
KEY_DIR=/secure/novatos/fw OUT_DIR=build/secureboot \
  scripts/shell/enroll-ovmf-keys.sh
```

That generates `pk`, `kek`, and `db` key/certificate pairs under `KEY_DIR`
(self-signed, `basicConstraints=CA:TRUE`, ten years) if they do not exist yet.

## Signing the build

The default build signs with the committed QEMU test key so CI has a stable,
reproducible image:

```bash
make uefi-image            # signs build/kernel.bin -> build/kernel.sig
```

A release build points at the project key:

```bash
make SECUREBOOT_KEY=/secure/novatos/kernel.key uefi-image
```

Artifacts:

| File | Contents |
| ---- | -------- |
| `build/kernel.sig` | 272-byte blob: `novat_sig_header_t` (16 bytes) + RSA signature (256 bytes) |
| `build/trusted_kernel_key.h` | Generated public key compiled into the loader |
| `build/os-uefi.img` | FAT image with `\BOOTX64.EFI`, `\kernel.bin`, `\kernel.sig` |

PKCS#1 v1.5 is deterministic, so the same key and kernel produce byte-identical
signatures and the build stays reproducible.

Host-side verification:

```bash
python3 scripts/python/novat-sign.py verify \
  --key tests/secureboot/keys/kernel-test.pub \
  --input build/kernel.bin --sig build/kernel.sig
```

## Signature blob

```bash
offset  size  field
0       4     magic       "NSIG" (0x4749534E)
4       2     version     1
6       2     algorithm   1 = BOOT_SIG_ALG_RSA2048_SHA256
8       4     image_size  bytes covered by the signature
12      4     key_id      identifier of the signing key
16      256   signature   RSA-2048 big-endian signature
```

The signature covers exactly the `kernel.bin` file bytes. `image_size` must equal
the kernel file size and the loader checks it before doing any RSA work.

## What the loader enforces

Before leaving boot services the loader:

1. checks the kernel header magic and image-format version;
2. opens `\kernel.sig`; a missing file, a wrong size, or an unreadable file is
   fatal (`kernel signature is missing or unreadable`);
3. checks the blob magic, version, algorithm, and `image_size`;
4. hashes the kernel image with SHA-256 and verifies the RSA signature against
   the compiled-in modulus (`kernel signature verification failed`);
5. only then sets up page tables, exits boot services, and jumps to the kernel.

Failure messages are printed through the firmware console (and therefore to the
serial log in the QEMU profiles). There is no "continue anyway" path and no
build flag that disables verification: an image without a valid signature does
not boot.

The loader is intentionally not a general-purpose verifier: it supports one
algorithm, one key, and one image layout. Adding algorithms means bumping
`BOOT_SIG_ALG_*` and the blob version together.

## Firmware enrollment

### QEMU / OVMF

```bash
make uefi-image
scripts/shell/enroll-ovmf-keys.sh        # keys in build/secureboot/keys
python3 scripts/python/create-uefi-image.py \
  build/secureboot/BOOTX64.EFI build/kernel.bin build/kernel.sig build/secureboot/signed.img

qemu-system-x86_64 -machine q35,accel=tcg -m 128M \
  -drive if=pflash,format=raw,unit=0,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.secboot.fd \
  -drive if=pflash,format=raw,unit=1,file=build/secureboot/OVMF_VARS.secboot.fd \
  -drive if=none,id=uefi,format=raw,file=build/secureboot/signed.img \
  -device qemu-xhci -device usb-storage,drive=uefi,bootindex=1 \
  -display none -serial file:serial.log -monitor none
```

Requirements: `sbsigntool` (`sbsign`), `python3-virt-firmware`
(`virt-fw-vars`), `openssl`, and the `OVMF_CODE_4M.secboot.fd` /
`OVMF_VARS_4M.fd` pair from the `ovmf` package.

`virt-fw-vars --sb` sets `SecureBootEnable=1` and writes PK/KEK/db into the
variable store, so the firmware boots in user mode with our keys.

### Physical machine (H0/H1)

Do this only after the machine's first read-only boot is recorded and its
recovery path is documented (see `ROADMAP.md`, support policy).

1. Confirm the machine supports UEFI Secure Boot and enter setup mode: clear the
   platform keys in firmware setup (or use the vendor's "reset to setup mode"
   action). Secure Boot must report *setup mode*, not *user mode*.
2. Enroll the keys. Either use the firmware's own key management UI to import
   `pk.crt`, `kek.crt`, and `db.crt` from the ESP, or use `sbctl`:

   ```bash
   sbctl create-keys                 # or copy the project keys to /usr/share/secureboot
   sbctl enroll-keys --microsoft     # keep the Microsoft certs for option ROMs
   ```

3. Sign the loader with the db key and verify:

   ```bash
   sbsign --key db.key --cert db.crt --output BOOTX64.EFI BOOTX64.EFI
   sbverify --cert db.crt BOOTX64.EFI
   ```

4. Boot from removable media and record the result in
   `reference/HARDWARE_MATRIX.md`.

Keep the firmware in setup mode until the read-only boot record exists: an
enrolled machine with an unsigned loader will not boot.

## Key storage

- Private keys never enter the repository. The only committed key pair is
  `tests/secureboot/keys/`, which is explicitly test-only
  (`tests/secureboot/keys/README.md`).
- Release keys live outside the tree (`/secure/novatos/...`), mode `0600`, owned
  by the release account, on an encrypted volume.
- CI never holds a release key: CI signs with the committed test key and its
  artifacts are not release artifacts.
- `toolchain.lock` and `build/log/versions.txt` record what produced an image; a
  release record should also list the signing key `key_id` (printed by
  `novat-sign.py sign`).
- Back up the key and its certificate separately from the build host. A lost
  kernel key is recoverable (see rotation); a lost PK/KEK private key means
  firmware re-enrollment.

## Rotation

Kernel signing key (no firmware change needed):

1. Generate a new key (`novat-sign.py keygen`).
2. Build and release with `SECUREBOOT_KEY=<new key>`; the new public key is
   compiled into the new loader.
3. Keep the old key only long enough to verify previously released images.
4. Existing images keep booting: each loader trusts exactly the key it was built
   with. There is no key list in the loader, so rotation is "new loader, new
   key" rather than "old loader accepts both".

Firmware chain (PK/KEK/db):

1. Add the new certificate to `db` (and `KEK`) while the old one is still
   trusted; sign the new loader with the new key.
2. Boot the new loader, confirm it works.
3. Remove the old `db` entry; then replace `KEK`, then `PK`.
4. Record the change and the new certificate fingerprints.

Never replace `PK` before `KEK`/`db` are updated, or the machine stops accepting
variable updates and needs a firmware reset.

## Recovery

Compromised or leaked kernel key:

- generate a new key, rebuild and re-release; the old key only affects images
  signed with it;
- because the loader pins one key, an attacker with the old key cannot make an
  existing *new* loader accept their image;
- if the compromised key was also used for a released loader, treat that loader
  as untrusted and ship a new one.

Compromised db key:

1. Boot into firmware setup with the platform in setup mode (clear PK).
2. Enroll a fresh PK/KEK/db and a freshly signed loader.
3. If the firmware allows `dbx` updates, revoke the compromised certificate
   first; otherwise reflash/clear firmware variables per the vendor procedure.
4. Record the incident and rotate the kernel key too if it was co-located.

Lost PK private key (cannot update variables):

- use the firmware's "reset platform keys"/CMOS-clear procedure documented for
  that machine model, then re-enroll;
- the machine boots unsigned removable media only if Secure Boot is disabled in
  setup, which is the documented last-resort recovery path.

A machine that will not boot must still reach firmware setup; keep the firmware
setup key (usually F2/Del/F12) documented per machine in
`reference/HARDWARE_MATRIX.md`.

## Tests

`make secureboot-test` runs five cases:

| Case | Expectation |
| ---- | ----------- |
| signed kernel | boots to `[shell] ready`, loader logs `kernel signature verified`, kernel logs `[boot] kernel signature=present` |
| unsigned kernel (no `\kernel.sig`) | loader rejects: `kernel signature is missing or unreadable` |
| truncated signature blob | loader rejects: `kernel signature is missing or unreadable` |
| kernel modified after signing | loader rejects: `kernel signature verification failed` |
| signature from a different key | loader rejects: `kernel signature verification failed` |

It also verifies the blob host-side with `novat-sign.py verify` before booting.
Every negative case additionally asserts that the shell was never reached.

The gate runs the loader-enforced chain. The firmware-enforced stage (OVMF with
enrolled keys and a signed `BOOTX64.EFI`) is exercised manually with
`scripts/shell/enroll-ovmf-keys.sh`; it needs `sbsign`/`virt-fw-vars`, which CI's
pinned image does not install by default.

## Limitations

- The loader verifies integrity, not freshness: an attacker who can replace both
  `kernel.bin` and `kernel.sig` with a validly signed older pair still boots.
  Anti-rollback needs TPM NV counters (T1/T2).
- The kernel re-validates the signature *record* (bounds, algorithm, image
  bounds) but does not re-verify the RSA signature; the loader is the trust
  boundary. An attacker who can patch the loader can patch the kernel too.
- The BIOS profile does not verify anything; Secure Boot is a UEFI feature.
- No TPM, no PCR sealing, no measured boot: see T1/T2.
- The committed test key is public. It must never be enrolled on hardware.
