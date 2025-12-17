# User Programs for NovaT OS

This directory contains test and demonstration programs for user mode execution in NovaT OS.

## Programs

### hello

A simple hello world program that demonstrates:

- argc/argv parsing
- printf formatting
- malloc/free usage
- Basic string manipulation

Usage:

```bash
exec /hello arg1 arg2 arg3
```

### fibonacci

Computes and displays the Fibonacci sequence:

- Takes optional argument for sequence length (default: 10)
- Uses malloc for dynamic memory allocation
- Demonstrates integer arithmetic

Usage:

```bash
exec /fibonacci
exec /fibonacci 20
```

### test

Comprehensive test program covering:

- String functions (strlen, strcmp, strcat, strcpy)
- Memory functions (malloc, free)
- printf with format specifiers (%d, %s, %x)
- Utility functions (abs, min, max)
- argc/argv parsing

Usage:

```bash
exec /test
exec /test verbose
exec /test arg1 arg2 arg3
```

### test_signals

Comprehensive signal handling test covering:

- Signal registration and handlers
- Signal delivery between processes
- SIGUSR1 and SIGTERM handling
- Graceful process termination on signals

Usage:

```bash
exec /test_signals
# Then use 'kill' command to send signals to the process
```

### test_pipes

Pipe functionality and inter-process communication test covering:

- Pipe creation with SYS_PIPE
- Writing and reading from pipes
- IPC between parent and child processes
- Data transfer validation

Usage:

```bash
exec /test_pipes
```

### test_fork

Fork and copy-on-write implementation test covering:

- Process creation with fork()
- Memory independence after fork (CoW)
- Parent-child relationship verification
- Multiple child process creation

Usage:

```bash
exec /test_fork
```

### test_args_env

Command-line arguments and environment variables test covering:

- argc/argv parsing and validation
- Environment variable access with getenv()
- Setting custom environment variables with setenv()
- String manipulation validation

Usage:

```bash
exec /test_args_env hello world test
```

### test_files

File operations and device file test covering:

- File I/O (open, close, read, write)
- Device files (/dev/null, /dev/zero, /dev/random)
- File stat operations
- Memory filesystem access

Usage:

```bash
exec /test_files
```

## Building

### Prerequisites

- x86_64-elf-gcc cross-compiler
- x86_64-elf-ld linker
- x86_64-elf-objcopy utility
- make

### Build Command

```bash
make clean
make
```

This produces ELF64 executable binaries that can be loaded into NovaT OS user mode.

## Installation

1. Build the programs:

   ```bash
   make
   ```

2. Add executables to your NovaT OS filesystem (typically in /boot or root directory)

3. From the NovaT OS shell, run:

   ```bash
   exec /hello arg1 arg2
   ```

## Program Structure

All programs follow this pattern:

```c
#include "../kernel/libc.h"

int main(int argc, const char** argv) {
    // Your code here
    exit(0);
    return 0;
}
```

**Important**: The x86-64 System V ABI calling convention is used:

- `rdi` = argc (first argument)
- `rsi` = argv pointer (second argument)
- Entry point at 0x400000

## libc Integration

Each program links against `../kernel/libc.c` which provides:

- Standard syscalls (write, read, exit, yield, fork, exec, open, close, etc.)
- Standard library functions:
  - String: strlen, strcmp, strncmp, strcpy, strcat, strncat, strdup
  - Memory: malloc, free, calloc, realloc, memcpy, memset
  - Formatted I/O: printf, sprintf, snprintf
  - Math: abs, min, max

## Debugging

Use the `test` program to verify that libc functions are working correctly:

```bash
exec /test verbose
```

This will output detailed information about function behavior and argv parsing.

## Extending

To create new user programs:

1. Create a new `.c` file in this directory
2. Include `#include "../kernel/libc.h"`
3. Implement `int main(int argc, const char** argv)`
4. Call `exit(0)` to terminate
5. Update the Makefile with a new target
6. Build and test

Example:

```c
#include "../kernel/libc.h"

int main(int argc, const char** argv) {
    printf("Hello from my program\n");
    exit(0);
    return 0;
}
```
