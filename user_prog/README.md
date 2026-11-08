# User-Program Sources

This directory contains experimental user-program and libc source code. The programs are not currently packaged into the root OS image, and successful compilation does not establish that the kernel can load or run them.

## Build

From the repository root:

```bash
make -C user_prog
```

The separate Makefile expects the cross-compiler configured in `user_prog/Makefile` and writes outputs under `user_prog/build/`. The root `make` does not invoke this build or install its outputs into `build/os.img`.

## Execution status

Examples in the source tree and older documentation may show commands such as `exec /hello` or `exec /test_signals`. These are intended examples, not a verified test procedure: the normal kernel boot path does not initialize the syscall interface, and there is no supported image-install workflow for these programs.

Before treating a program as runnable, the project needs an image population step, a boot-integrated loader/syscall path, and end-to-end QEMU tests. See [User-Mode Guide](../docs/USER_MODE_GUIDE.md) and [Roadmap](../docs/ROADMAP.md).
