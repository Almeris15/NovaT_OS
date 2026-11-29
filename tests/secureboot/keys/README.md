# Secure Boot test keys

`kernel-test.key` / `kernel-test.pub` are a **test-only** RSA-2048 key pair used by
`make secureboot-test` and by the default `make` build in this repository.

They are committed on purpose:

- the QEMU gate needs a stable key so a test image can be verified outside the
  build that produced it;
- PKCS#1 v1.5 signatures are deterministic, so a fixed key keeps the signed
  kernel reproducible.

They are **not** project release keys:

- never enroll `kernel-test.pub` in firmware `db` on a physical machine;
- never sign a release image with `kernel-test.key`;
- the private half is public in this repository, so anyone can forge a signature
  that the loader would accept.

Release images are signed with a project key generated outside the repository
(`make SECUREBOOT_KEY=/secure/novatos/kernel.key`). See
[`docs/reference/SECURE_BOOT.md`](../../../docs/reference/SECURE_BOOT.md) for key
generation, storage, rotation, and recovery.
