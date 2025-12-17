# Quick Start Guide

## Build

```bash
# Build kernel
make clean && make

# Build user test programs
cd user_programs && make && cd ..
```

## Run

```bash
make run
```

Launches QEMU with framebuffer display.

## Shell Commands

```bash
> help              # Show all 18 commands
> clear             # Clear screen
> pwd               # Show directory
> ls /              # List files
> top               # Show processes + memory
> date              # Show uptime
> ps                # List all processes
```

## Test Features

```bash
> exec /test_signals           # Signal handling
> exec /test_pipes             # Pipe IPC
> exec /test_fork              # Process creation
> exec /test_args_env arg1 arg2  # Arguments/environment
> exec /test_files             # File I/O & devices
```

## Testing Signals

```bash
> exec /test_signals
> kill <pid> 15    # Send SIGTERM
```

## Testing IPC

```bash
> exec /test_pipes
> exec /test_fork
```

## Testing User Programs

```bash
> exec /test_args_env hello world
> exec /test_files
```

---

## Shell Commands Reference

| Command | Usage | Example |
|---------|-------|---------|
| help | Show this help | `> help` |
| clear | Clear screen | `> clear` |
| mem | Show free memory | `> mem` |
| ps | List processes | `> ps` |
| top | Show tasks + memory | `> top` |
| date | Show uptime | `> date` |
| ls | List directory | `> ls /` |
| cd | Change directory | `> cd /mem` |
| pwd | Print working dir | `> pwd` |
| mkdir | Create directory | `> mkdir /mem/test` |
| cat | Print file | `> cat /mem/test.txt` |
| touch | Create file | `> touch /mem/test.txt` |
| rm | Remove file | `> rm /mem/test.txt` |
| echo | Print text | `> echo hello` |
| exec | Run program | `> exec /test_signals` |
| kill | Send signal | `> kill 5 15` |
| testpipe | Test pipes | `> testpipe` |
| testdev | Test devices | `> testdev` |

---

## Monitoring Process Execution

**View running processes:**

```bash
> ps
```

**View system stats:**

```bash
> top
```

**View uptime:**

```bash
> date
```

---

## Troubleshooting

### Program won't execute

- Ensure it's built: `make -C user_programs`
- Check file exists: `> ls /` should show programs
- Verify it's ELF64: Use `file` command on host

### Signal not delivered

- Check process ID: `> ps`
- Verify PID in kill command: `> kill <correct_pid>`
- Use SIGTERM first (signal 15), then SIGKILL (signal 9)

### Pipe test hangs

- Normal behavior if waiting for data
- Use Ctrl+C in QEMU to interrupt
- Check both processes created successfully: `> ps`

### Memory issues

- Check free memory: `> mem`
- File system operations use /mem (volatile): `> echo test > /mem/file`

---

## Testing Sequence

Recommended testing order:

1. **Basic Shell** - `> help`, `> ps`, `> top`
2. **File Operations** - `> exec /test_files`
3. **Process Creation** - `> exec /test_fork`
4. **IPC** - `> exec /test_pipes`
5. **Arguments** - `> exec /test_args_env arg1 arg2`
6. **Signals** - `> exec /test_signals` then `> kill <pid>`

---

## Notes

- All test programs are statically linked with kernel libc
- Programs run in user mode with restricted privileges
- Signals work across process boundaries
- Pipes enable inter-process communication
- Fork creates independent process copies
- Environment variables persist through process lifetime

---

## Log Viewing

In QEMU:

- Press `Ctrl+Alt+Shift+2` for QEMU monitor
- Press `Ctrl+Alt+Shift+1` to return to console

For serial output:

- Check `console.c` for debug configuration
- Modify `SERIAL_PORT` if needed
