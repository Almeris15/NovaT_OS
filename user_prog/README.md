# User-Program Sources

This directory contains experimental user-program and libc source code. The programs are not currently packaged into the root OS image, and successful compilation does not establish that the kernel can load or run them.

## Build

From the repository root:

```bash
make -C user_prog
```

The separate Makefile expects the cross-compiler configured in `user_prog/Makefile` and writes outputs under `user_prog/build/`. The root `make` does not invoke this build or install its outputs into `build/os.img`.

## Execution status

Examples in the source tree and older documentation may use `exec /hello`.
The supported U0 launch path is `exec /bin/<name> [args...]`; the clean kernel
build packages the static binaries into an embedded `/bin` archive.

See [User-Mode Programming Guide](../docs/reference/USER_MODE_PROGRAMMING.md)
and [Roadmap](../docs/ROADMAP.md).
