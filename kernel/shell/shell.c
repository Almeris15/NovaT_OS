#include <shell/shell.h>
#include <drivers/console.h>
#include <drivers/serial.h>
#include <drivers/keyboard.h>
#include <drivers/keymap.h>
#include <drivers/time.h>
#include <drivers/timer.h>
#include <net/net.h>
#include <net/ipv6.h>
#include <lib/string.h>
#include <mm/heap.h>
#include <fs/vfs.h>
#include <fs/btrfs.h>
#include <arch/x86_64/syscall.h>
#include <arch/x86_64/idt.h>
#include <mm/paging.h>
#include <task/task.h>
#include <stdint.h>

#define SHELL_BUF 256
#define MAX_PATH 256

static char current_dir[MAX_PATH] = "/";  /* Track current working directory */

/* Shell environment. Stored as NAME=VALUE strings copied into a fixed table so
 * exec can hand a stable envp vector to user programs. Defaults match the
 * packaged user-program layout under /bin. */
#define SHELL_ENV_MAX 16
#define SHELL_ENV_ENTRY_MAX 128

static char shell_env_store[SHELL_ENV_MAX][SHELL_ENV_ENTRY_MAX];
static char* shell_env_table[SHELL_ENV_MAX + 1];
static int shell_env_count;
static int shell_env_ready;

static int shell_env_index(const char* name) {
    size_t n = strlen(name);
    for (int i = 0; i < shell_env_count; i++) {
        if (strncmp(shell_env_table[i], name, n) == 0 && shell_env_table[i][n] == '=')
            return i;
    }
    return -1;
}

static const char* shell_env_get(const char* name) {
    int idx = shell_env_index(name);
    if (idx < 0) return NULL;
    return shell_env_table[idx] + strlen(name) + 1;
}

static int shell_env_set(const char* name, const char* value) {
    if (!name || !name[0] || !value) return -1;
    size_t nlen = strlen(name);
    size_t vlen = strlen(value);
    for (size_t i = 0; i < nlen; i++) {
        if (name[i] == '=') return -1;
    }
    if (nlen + 1 + vlen + 1 > SHELL_ENV_ENTRY_MAX) return -1;

    int idx = shell_env_index(name);
    if (idx < 0) {
        if (shell_env_count >= SHELL_ENV_MAX) return -1;
        idx = shell_env_count++;
        shell_env_table[idx] = shell_env_store[idx];
        shell_env_table[shell_env_count] = NULL;
    }
    char* dst = shell_env_store[idx];
    memcpy(dst, name, nlen);
    dst[nlen] = '=';
    memcpy(dst + nlen + 1, value, vlen + 1);
    return 0;
}

static int shell_env_unset(const char* name) {
    int idx = shell_env_index(name);
    if (idx < 0) return -1;
    /* Keep the vector dense: move the last entry into the freed slot. */
    shell_env_count--;
    if (idx != shell_env_count) {
        shell_env_table[idx] = shell_env_table[shell_env_count];
    }
    shell_env_table[shell_env_count] = NULL;
    return 0;
}

static void shell_env_init(void) {
    if (shell_env_ready) return;
    shell_env_ready = 1;
    shell_env_set("PATH", "/bin");
    shell_env_set("HOME", "/");
    shell_env_set("USER", "root");
}

static void shell_prompt(void) {
    console_set_color(VGA_LIGHTGREEN, VGA_BLACK);
    console_printf("nova:%s> ", current_dir);
    console_set_color(VGA_LIGHTGRAY, VGA_BLACK);
}

static int shell_readline(char* buf, int maxlen) {
    int len = 0;
    while (1) {
        char c = keyboard_getchar_nb();
        if (c == 0) {
            /* No key available: yield so the scheduler can run other tasks
             * (e.g. user-mode hello) instead of spinning in hlt. */
            sys_yield();
            continue;
        }
        if (c == '\r' || c == '\n') {
            console_write("\n");
            buf[len] = '\0';
            return len;
        }
        if (c == '\b' || c == 0x7F) {
            if (len > 0) {
                len--;
                console_write("\b \b");
            }
            continue;
        }
        /* Ctrl+Z (ASCII 26) - Send SIGTSTP to foreground process group */
        if (c == 26) {
            task_t* current = task_current();
            if (current && current->pgid != 0) {
                /* Send SIGTSTP to all tasks in the foreground process group */
                extern task_t* task_head;
                for (task_t* t = task_head; t; t = t->next) {
                    if (t->pgid == current->pgid && t != current) {
                        extern int sys_kill(uint32_t pid, int signum);
                        sys_kill(t->pid, 20); /* SIGTSTP */
                    }
                }
                console_write("^Z\n");
                console_write("[Stopped]\n");
                shell_prompt();
                len = 0;
            }
            continue;
        }
        if (len < maxlen - 1 && c >= 32 && c < 127) {
            buf[len++] = c;
            console_putchar(c);
        }
    }
}

static int tokenize(char* line, char* argv[], int maxv) {
    int argc = 0;
    char* p = line;
    while (*p && argc < maxv) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) { *p = '\0'; p++; }
    }
    return argc;
}

static void cmd_help(void) {
    console_write("Commands:\n");
    console_write("  help            - Show this help\n");
    console_write("  clear           - Clear screen\n");
    console_write("  mem             - Show free frames\n");
    console_write("  ps              - List all tasks\n");
    console_write("  jobs            - List background jobs\n");
    console_write("  fg [job]        - Bring job to foreground\n");
    console_write("  bg [job]        - Resume job in background\n");
    console_write("  ls [path]       - List directory\n");
    console_write("  cd <path>       - Change directory (cd / or cd /mem or cd ..)\n");
    console_write("  pwd             - Print working directory\n");
    console_write("  mkdir <path>    - Create directory (/mem or writable /disk)\n");
    console_write("  cat <path>      - Print file contents\n");
    console_write("  stat <path>     - Show file type, mode, size and ownership\n");
    console_write("  mount <dev> [path] [rw] - Mount a Btrfs image (default /disk, read-only)\n");
    console_write("  touch <path>    - Create empty file (/mem or writable /disk)\n");
    console_write("  rm <path>       - Remove file\n");
    console_write("  mv <old> <new>  - Rename a file or directory\n");
    console_write("  echo [text] [> | >>] <path> - Print or write text (memfs or writable /disk)\n");
    console_write("  truncate <path> <size> - Truncate or extend a file (writable /disk)\n");
    console_write("  sync            - Flush writes (every write is already durable)\n");
    console_write("  exec <path> [args...] - Execute ELF64 user program from /bin or /mem\n");
    console_write("  env             - List environment variables\n");
    console_write("  setenv NAME VAL - Set an environment variable\n");
    console_write("  unsetenv NAME   - Remove an environment variable\n");
    console_write("  kill <pid> [sig] - Send signal to process (default SIGTERM)\n");
    console_write("  testpipe        - Test pipe functionality\n");
    console_write("  testdev         - Test /dev/ device files\n");
    console_write("  top             - Show running tasks and memory\n");
    console_write("  irqs            - Show interrupt and spurious-IRQ counters\n");
    console_write("  ifconfig        - Show NIC link, MAC, IPv4/IPv6 configuration and counters\n");
    console_write("  ping <ip>       - Send four ICMP echo requests\n");
    console_write("  ping6 <ip>      - Send an ICMPv6 echo request\n");
    console_write("  date            - Show wall clock (UTC) and uptime\n");
    console_write("  keymap [us|fr]  - Show or select the keyboard layout\n");
    console_write("  reboot          - Reboot this QEMU VM\n");
    console_write("  shutdown        - Shut down this QEMU VM\n");
}

static void cmd_clear(void) {
    console_clear();
}

static void cmd_mem(void) {
    uint32_t free = paging_free_frames();
    console_printf("Free frames: %d\n", free);
}

static void cmd_irqs(void) {
    irq_print_stats();
}

static void cmd_ps(void) {
    task_list_all();
}

static void cmd_ls(const char* path) {
    const char* p = (path && path[0]) ? path : "/";
    console_printf("Listing %s...\n", p);
    /* Prefer VFS to allow memfs listing */
    vfs_readdir(p);
}

static void cmd_cat(const char* path) {
    if (!path || !path[0]) {
        console_write("cat: missing path\n");
        return;
    }
    vfs_stat_t st;
    if (vfs_stat(path, &st) != 0) {
        console_write("cat: cannot stat\n");
        return;
    }
    int fd = vfs_open(path);
    if (fd < 0) {
        console_write("cat: cannot open\n");
        return;
    }
    uint64_t to_read = st.size;
    if (to_read > 65536) to_read = 65536; /* bounded kernel report */
    char* buf = (char*)malloc((size_t)to_read + 1);
    if (!buf) { console_write("cat: oom\n"); vfs_close(fd); return; }
    int n = vfs_read(fd, buf, (uint32_t)to_read);
    if (n > 0) {
        buf[n] = '\0';
        console_write(buf);
    }
    vfs_close(fd);
    free(buf);
}

static void cmd_stat(const char* path) {
    if (!path || !path[0]) { console_write("stat: missing path\n"); return; }
    vfs_stat_t st;
    if (vfs_stat(path, &st) != 0) {
        console_printf("stat: cannot stat %s\n", path);
        return;
    }
    const char* type = "file";
    if ((st.mode & 0xF000) == VFS_TYPE_DIR) type = "dir";
    else if ((st.mode & 0xF000) == 0x6000) type = "device";
    console_printf("  File: %s\n", path);
    console_printf("  Type: %s  Mode: %x  Links: %u\n", type,
                   (uint64_t)(st.mode & 0xFFF), (uint32_t)st.nlink);
    console_printf("  Size: %u bytes  Uid: %u  Gid: %u\n",
                   (uint32_t)st.size, (uint32_t)st.uid, (uint32_t)st.gid);
}

static void cmd_mount(const char* device, const char* path, const char* mode) {
    if (!device || !device[0]) {
        console_write("mount: usage: mount <device> [path] [rw]\n");
        console_write("  devices: run 'ls /dev' or check the boot log for block device names\n");
        return;
    }
    const char* target = (path && path[0]) ? path : "/disk";
    int writable = (mode && strcmp(mode, "rw") == 0);
    if (btrfs_is_mounted()) {
        console_write("mount: a filesystem is already mounted\n");
        return;
    }
    btrfs_set_mount_path(target);
    if ((writable ? btrfs_mount_rw(device) : btrfs_mount(device)) != 0) {
        console_printf("mount: %s could not be mounted at %s\n", device, target);
        return;
    }
    console_printf("mount: %s mounted %s at %s (label \"%s\")\n",
                   device, writable ? "read-write" : "read-only", target,
                   btrfs_fs.label);
}

static int shell_writable_btrfs_path(const char* path) {
    if (!btrfs_is_mounted() || !btrfs_fs.writable || !path) return 0;
    size_t len = strlen(btrfs_fs.mount_path);
    return strncmp(path, btrfs_fs.mount_path, len) == 0 &&
           (path[len] == '\0' || path[len] == '/');
}

static void cmd_touch(const char* path) {
#if VM_STORAGE_TEST
    serial_printf("[shell-test] touch path=%s mounted=%d writable=%d root=%s\n",
                  path ? path : "(null)", btrfs_fs.mounted,
                  btrfs_fs.writable, btrfs_fs.mount_path);
#endif
    if (!path || !path[0]) { console_write("touch: missing path\n"); return; }
    if (strncmp(path, "/mem/", 5) == 0) {
        if (vfs_create_mem(path, 0, 0644) == 0) {
            console_printf("Created: %s\n", path);
        } else {
            console_printf("touch: failed: %s\n", path);
        }
        return;
    }
#if VM_STORAGE_TEST
    int path_writable = shell_writable_btrfs_path(path);
    serial_printf("[shell-test] touch path writable=%d\n", path_writable);
    if (path_writable) {
        int rc = vfs_create(path, 0644);
        serial_printf("[shell-test] touch create rc=%d\n", rc);
        if (rc == 0) {
#else
    if (shell_writable_btrfs_path(path)) {
        if (vfs_create(path, 0644) == 0) {
#endif
            console_printf("Created: %s\n", path);
        } else {
            console_printf("touch: failed: %s\n", path);
        }
        return;
    }
    console_write("touch: only supported under /mem or a writable /disk mount\n");
}

static void cmd_rm(const char* path) {
    if (!path || !path[0]) { console_write("rm: missing path\n"); return; }
    if (vfs_unlink(path) == 0) {
        console_printf("Removed: %s\n", path);
    } else {
        console_printf("rm: failed: %s\n", path);
    }
}

static int shell_path_exists(const char* path) {
    vfs_stat_t st;
    return vfs_stat(path, &st) == 0;
}

static void cmd_echo(int argc, char* argv[]) {
    /* Forms:
       - echo TEXT               -> print TEXT
       - echo TEXT > <path>      -> overwrite file with TEXT
       - echo TEXT >> <path>     -> append TEXT to file
       Paths may be under /mem or a writable /disk mount. */
    if (argc <= 1) { console_write("\n"); return; }
    if (argc == 2) { console_write(argv[1]); console_write("\n"); return; }
    int append = 0;
    const char* op = argv[2];
    const char* path = NULL;
    if (strcmp(op, ">>") == 0) { append = 1; if (argc > 3) path = argv[3]; }
    else if (strcmp(op, ">") == 0) { append = 0; if (argc > 3) path = argv[3]; }
    else {
        /* Treat argv[2] as path directly: overwrite by default */
        path = argv[2];
        append = 0;
    }
    if (!path || !path[0]) { console_write("echo: missing path\n"); return; }

    int is_mem = (strncmp(path, "/mem/", 5) == 0);
    if (!is_mem && !shell_writable_btrfs_path(path)) {
        console_write("echo: path must be under /mem or a writable /disk mount\n");
        return;
    }

    const char* text = argv[1];
    if (!append) {
        if (is_mem) {
            vfs_unlink(path);
            vfs_create_mem(path, 0, 0644);
        } else {
            int exists = shell_path_exists(path);
            if (!exists) {
                if (vfs_create(path, 0644) != 0) {
                    console_write("echo: cannot create file\n");
                    return;
                }
            } else if (vfs_truncate(path, 0) != 0) {
                console_write("echo: cannot truncate file\n");
                return;
            }
        }
    } else {
        if (is_mem) {
            vfs_create_mem(path, 0, 0644);
        } else if (!shell_path_exists(path) && vfs_create(path, 0644) != 0) {
            console_write("echo: cannot create file\n");
            return;
        }
    }

    int fd = vfs_open(path);
    if (fd < 0) { console_write("echo: cannot open file\n"); return; }
    if (append) {
        vfs_stat_t st;
        if (vfs_stat(path, &st) == 0) {
            (void)vfs_lseek(fd, (int64_t)st.size, 0);
        }
    }
    int n = vfs_write(fd, text, (uint32_t)strlen(text));
    if (n < 0) { console_write("echo: write failed\n"); }
    vfs_close(fd);
}

static void cmd_truncate(const char* path, const char* size_text) {
    if (!path || !path[0] || !size_text || !size_text[0]) {
        console_write("truncate: usage: truncate <path> <size>\n");
        return;
    }
    uint64_t size = 0;
    for (const char* p = size_text; *p; p++) {
        if (*p < '0' || *p > '9') {
            console_write("truncate: size must be a decimal byte count\n");
            return;
        }
        size = size * 10 + (uint64_t)(*p - '0');
    }
    if (vfs_truncate(path, size) == 0) {
        console_printf("Truncated: %s to %u bytes\n", path, (uint32_t)size);
    } else {
        console_printf("truncate: failed: %s\n", path);
    }
}

static void cmd_sync(void) {
    if (btrfs_sync() == 0) {
        console_write("sync: all writes are durable\n");
    } else {
        console_write("sync: failed\n");
    }
}

/* Resolve a bare program name through PATH; paths containing '/' are used as
 * given. Falls back to the original name when nothing matches so the exec
 * syscall can report a failure. */
static int shell_resolve_program(const char* name, char* out, size_t out_len) {
    if (!name || !name[0] || !out || out_len == 0) return -1;
    if (strchr(name, '/')) {
        if (strlen(name) + 1 > out_len) return -1;
        memcpy(out, name, strlen(name) + 1);
        return 0;
    }
    const char* path = shell_env_get("PATH");
    if (!path || !path[0]) path = "/bin";
    size_t nlen = strlen(name);
    while (*path) {
        const char* end = path;
        while (*end && *end != ':') end++;
        size_t dlen = (size_t)(end - path);
        if (dlen + 1 + nlen + 1 <= out_len) {
            memcpy(out, path, dlen);
            out[dlen] = '/';
            memcpy(out + dlen + 1, name, nlen + 1);
            vfs_stat_t st;
            if (vfs_stat(out, &st) == 0 && (st.mode & 0xF000) == VFS_TYPE_FILE)
                return 0;
        }
        if (*end != ':') break;
        path = end + 1;
    }
    if (nlen + 1 > out_len) return -1;
    memcpy(out, name, nlen + 1);
    return 0;
}

static void cmd_exec(int argc, char* argv[]) {
    if (argc < 1 || !argv[0] || !argv[0][0]) {
        console_write("exec: missing path\n");
        return;
    }
    char resolved[MAX_PATH];
    if (shell_resolve_program(argv[0], resolved, sizeof(resolved)) != 0) {
        console_write("exec: path too long\n");
        return;
    }
    /* argv[0] is the program path: pass the whole vector through so the user
     * program sees its own name followed by the supplied arguments. */
    int prog_argc = argc;
    const char** prog_argv = (const char**)argv;

    int rc = sys_exec_with_args_env(resolved, prog_argc, prog_argv,
                                    shell_env_count,
                                    (const char**)(const void*)shell_env_table);
    if (rc != 0) {
        console_write("exec: failed to load program\n");
    } else {
        console_write("exec: program loaded; will enter user mode on schedule\n");
    }
}

static void cmd_env(void) {
    for (int i = 0; i < shell_env_count; i++) {
        console_write(shell_env_table[i]);
        console_write("\n");
    }
}

static void cmd_setenv(int argc, char* argv[]) {
    if (argc < 3) {
        console_write("setenv: usage: setenv NAME VALUE\n");
        return;
    }
    if (shell_env_set(argv[1], argv[2]) != 0) {
        console_write("setenv: invalid name or environment full\n");
    }
}

static void cmd_unsetenv(int argc, char* argv[]) {
    if (argc < 2) {
        console_write("unsetenv: usage: unsetenv NAME\n");
        return;
    }
    if (shell_env_unset(argv[1]) != 0) {
        console_write("unsetenv: variable not found\n");
    }
}

/* Resolve a path: handle /, /mem, .. navigation */
static int resolve_path(const char* input, char* output, size_t max_len) {
    if (!input || !output) return -1;

    if (strcmp(input, "/") == 0) {
        strncpy(output, "/", max_len);
        return 0;
    }

    if (strcmp(input, "..") == 0) {
        /* Go up one level from current_dir */
        if (strcmp(current_dir, "/") == 0) {
            strncpy(output, "/", max_len);
            return 0;
        }
        /* Find last '/' and truncate */
        char* last_slash = (char*)current_dir;
        for (char* p = current_dir; *p; p++) {
            if (*p == '/') last_slash = p;
        }
        if (last_slash == current_dir) {
            strncpy(output, "/", max_len);
        } else {
            size_t len = last_slash - current_dir;
            if (len >= max_len) len = max_len - 1;
            strncpy(output, current_dir, len);
            output[len] = '\0';
        }
        return 0;
    }

    if (input[0] == '/') {
        /* Absolute path */
        strncpy(output, input, max_len);
    } else {
        /* Relative path */
        if (strcmp(current_dir, "/") == 0) {
            snprintf(output, max_len, "/%s", input);
        } else {
            snprintf(output, max_len, "%s/%s", current_dir, input);
        }
    }

    /* Validate path exists before changing to it */
    vfs_stat_t st;
    if (vfs_stat(output, &st) != 0) {
        console_printf("cd: cannot access: %s\n", output);
        return -1;
    }
    return 0;
}

static void cmd_cd(const char* path) {
    if (!path || !path[0]) {
        console_write("cd: missing path\n");
        return;
    }

    char resolved[MAX_PATH];
    if (resolve_path(path, resolved, sizeof(resolved)) != 0) {
        return;
    }

    strncpy(current_dir, resolved, sizeof(current_dir) - 1);
    current_dir[sizeof(current_dir) - 1] = '\0';
}

static void cmd_pwd(void) {
    console_printf("%s\n", current_dir);
}

static void cmd_mkdir(const char* path) {
    if (!path || !path[0]) {
        console_write("mkdir: missing path\n");
        return;
    }

    /* Resolve full path */
    char full_path[MAX_PATH];
    if (path[0] == '/') {
        strncpy(full_path, path, sizeof(full_path) - 1);
    } else {
        if (strcmp(current_dir, "/") == 0) {
            snprintf(full_path, sizeof(full_path), "/%s", path);
        } else {
            snprintf(full_path, sizeof(full_path), "%s/%s", current_dir, path);
        }
    }
    full_path[sizeof(full_path) - 1] = '\0';

    if (strncmp(full_path, "/mem", 4) != 0 &&
        !shell_writable_btrfs_path(full_path)) {
        console_write("mkdir: only supported under /mem or a writable /disk mount\n");
        return;
    }

    if (vfs_mkdir(full_path, 0755) == 0) {
        console_printf("Created directory: %s\n", full_path);
    } else {
        console_printf("mkdir: failed to create: %s\n", full_path);
    }
}

static void cmd_mv(const char* old_path, const char* new_path) {
    if (!old_path || !old_path[0] || !new_path || !new_path[0]) {
        console_write("mv: usage: mv <old> <new>\n");
        return;
    }

    char old_full[MAX_PATH];
    char new_full[MAX_PATH];
    const char* sources[2] = { old_path, new_path };
    char* destinations[2] = { old_full, new_full };
    for (int i = 0; i < 2; i++) {
        if (sources[i][0] == '/') {
            strncpy(destinations[i], sources[i], MAX_PATH - 1);
        } else if (strcmp(current_dir, "/") == 0) {
            snprintf(destinations[i], MAX_PATH, "/%s", sources[i]);
        } else {
            snprintf(destinations[i], MAX_PATH, "%s/%s", current_dir, sources[i]);
        }
        destinations[i][MAX_PATH - 1] = '\0';
    }

    if (vfs_rename(old_full, new_full) == 0) {
        console_printf("Renamed: %s -> %s\n", old_full, new_full);
    } else {
        console_printf("mv: failed: %s -> %s\n", old_full, new_full);
    }
}

static void cmd_kill(int argc, char* argv[]) {
    if (argc < 1 || !argv[0] || !argv[0][0]) {
        console_write("kill: missing PID\n");
        return;
    }
    
    /* Parse PID (simple atoi) */
    uint32_t pid = 0;
    for (const char* p = argv[0]; *p >= '0' && *p <= '9'; p++) {
        pid = pid * 10 + (*p - '0');
    }
    
    if (pid == 0) {
        console_write("kill: invalid PID\n");
        return;
    }
    
    /* Parse signal number (default SIGTERM=15) */
    int signum = 15; /* SIGTERM */
    if (argc > 1 && argv[1] && argv[1][0]) {
        signum = 0;
        for (const char* p = argv[1]; *p >= '0' && *p <= '9'; p++) {
            signum = signum * 10 + (*p - '0');
        }
    }
    
    extern int sys_kill(uint32_t pid, int signum);
    int rc = sys_kill(pid, signum);
    if (rc != 0) {
        console_printf("kill: failed to send signal %d to PID %d\n", signum, pid);
    } else {
        console_printf("Signal %d sent to PID %d\n", signum, pid);
    }
}

static void cmd_testpipe(void) {
    console_write("[Test] Creating pipe...\n");
    int fds[2];
    extern int sys_pipe(int* fds);
    if (sys_pipe(fds) != 0) {
        console_write("testpipe: pipe() failed\n");
        return;
    }
    console_printf("Pipe created: read_fd=%d, write_fd=%d\n", fds[0], fds[1]);
    
    console_write("Writing to pipe...\n");
    const char* msg = "Hello from pipe!";
    extern int vfs_write(int fd, const void* buffer, uint32_t size);
    int written = vfs_write(fds[1], msg, (unsigned int)strlen(msg));
    console_printf("Wrote %d bytes\n", written);
    
    console_write("Reading from pipe...\n");
    char buf[256];
    extern int vfs_read(int fd, void* buffer, uint32_t size);
    int read_cnt = vfs_read(fds[0], buf, sizeof(buf)-1);
    if (read_cnt > 0) {
        buf[read_cnt] = '\0';
        console_printf("Read %d bytes: %s\n", read_cnt, buf);
    } else {
        console_write("Read failed\n");
    }
    
    extern int vfs_close(int fd);
    vfs_close(fds[0]);
    vfs_close(fds[1]);
    console_write("Pipe test complete.\n");
}

static void cmd_testdev(void) {
    console_write("[Test] Testing /dev/ devices...\n");
    
    int fd;
    extern int vfs_open(const char* path);
    extern int vfs_read(int fd, void* buffer, uint32_t size);
    extern int vfs_write(int fd, const void* buffer, uint32_t size);
    extern int vfs_close(int fd);
    
    /* Test /dev/zero */
    console_write("\n/dev/zero test:\n");
    fd = vfs_open("/dev/zero");
    if (fd < 0) {
        console_write("  Failed to open /dev/zero\n");
    } else {
        char buf[16];
        int n = vfs_read(fd, buf, sizeof(buf));
        console_printf("  Read %d bytes (should be zeros)\n", n);
        vfs_close(fd);
    }
    
    /* Test /dev/null */
    console_write("\n/dev/null test:\n");
    fd = vfs_open("/dev/null");
    if (fd < 0) {
        console_write("  Failed to open /dev/null\n");
    } else {
        const char* msg = "This should disappear";
        int n = vfs_write(fd, msg, (unsigned int)strlen(msg));
        console_printf("  Wrote %d bytes (silently discarded)\n", n);
        vfs_close(fd);
    }
    
    /* Test /dev/random */
    console_write("\n/dev/random test:\n");
    fd = vfs_open("/dev/random");
    if (fd < 0) {
        console_write("  Failed to open /dev/random\n");
    } else {
        unsigned char buf[8];
        int n = vfs_read(fd, buf, sizeof(buf));
        if (n > 0) {
            console_printf("  Read %d bytes: ", n);
            for (int i = 0; i < n; i++) console_printf("%02x ", buf[i]);
            console_write("\n");
        }
        vfs_close(fd);
    }
    
    console_write("\n/dev/ test complete.\n");
}

static void cmd_top(void) {
    extern uint64_t timer_get_ticks(void);
    console_write("=== Running Tasks ===\n");
    task_list_all();
    console_write("\n=== Memory Status ===\n");
    uint32_t free = paging_free_frames();
    /* 4 KiB frames; keep the MB figure in tenths so no floating point is
     * needed inside the kernel. */
    uint32_t tenths_mb = (free * 40u) / 1024u;
    console_printf("Free frames: %u (%u.%u MB)\n",
                   free, tenths_mb / 10u, tenths_mb % 10u);
}

static void cmd_ifconfig(void) {
    const net_info_t* nic = net_info();
    if (!nic->present) {
        console_write("net0: no supported NIC\n");
        return;
    }

    char ip[16], mask[16], gateway[16];
    net_format_ipv4(nic->ip, ip, sizeof(ip));
    net_format_ipv4(nic->netmask, mask, sizeof(mask));
    net_format_ipv4(nic->gateway, gateway, sizeof(gateway));

    console_printf("net0: link %s\n", nic->link_up ? "up" : "down");
    console_printf("      ether %02x:%02x:%02x:%02x:%02x:%02x\n",
                   nic->mac[0], nic->mac[1], nic->mac[2], nic->mac[3],
                   nic->mac[4], nic->mac[5]);
    console_printf("      inet %s netmask %s gateway %s\n", ip, mask, gateway);
    char ip6[48], gateway6[48];
    net6_format_address(net6_address(), ip6, sizeof(ip6));
    net6_format_address(net6_gateway(), gateway6, sizeof(gateway6));
    console_printf("      inet6 %s/64 gateway %s\n", ip6, gateway6);
    console_printf("      RX %llu packets (%llu errors), TX %llu packets (%llu errors)\n",
                   (unsigned long long)nic->rx_packets,
                   (unsigned long long)nic->rx_errors,
                   (unsigned long long)nic->tx_packets,
                   (unsigned long long)nic->tx_errors);
    console_printf("      ARP req/resp %llu/%llu ICMP req/resp %llu/%llu UDP %llu\n",
                   (unsigned long long)nic->arp_requests,
                   (unsigned long long)nic->arp_replies,
                   (unsigned long long)nic->icmp_requests,
                   (unsigned long long)nic->icmp_replies,
                   (unsigned long long)nic->udp_datagrams);
}

static void cmd_ping(const char* target) {
    uint32_t ip;
    if (!target || net_parse_ipv4(target, &ip) != 0) {
        console_write("usage: ping a.b.c.d\n");
        return;
    }
    if (!net_present()) {
        console_write("ping: no supported NIC\n");
        return;
    }

    char text[16];
    net_format_ipv4(ip, text, sizeof(text));
    console_printf("PING %s (32 bytes)\n", text);

    int received = 0;
    uint32_t total_ms = 0;
    for (unsigned seq = 1; seq <= 4; seq++) {
        uint32_t rtt = 0;
        if (net_ping(ip, 1000, &rtt) == 0) {
            received++;
            total_ms += rtt;
            console_printf("64 bytes from %s: seq=%u time=%u ms\n",
                           text, seq, rtt);
        } else {
            console_printf("Request timeout for seq=%u\n", seq);
        }
    }
    console_printf("%d packets transmitted, %d received, %d%% loss, avg %u ms\n",
                   4, received, (4 - received) * 100 / 4,
                   received ? total_ms / (uint32_t)received : 0);
}

static void cmd_date(void) {
    if (time_realtime_valid()) {
        uint64_t ns = 0;
        char stamp[32];
        if (time_realtime_ns(&ns) == 0) {
            time_format_utc(ns / 1000000000ULL, stamp, sizeof(stamp));
            console_printf("Date: %s\n", stamp);
        } else {
            console_write("Date: unavailable\n");
        }
    } else {
        console_write("Date: unavailable (no valid RTC)\n");
    }

    uint32_t total = timer_get_seconds();
    uint32_t days = total / 86400u;
    uint32_t hours = (total % 86400u) / 3600u;
    uint32_t minutes = (total % 3600u) / 60u;
    uint32_t secs = total % 60u;
    console_printf("Uptime: %u days %02u:%02u:%02u (%u seconds)\n",
                   days, hours, minutes, secs, total);
}

static void cmd_keymap(const char* name) {
    if (!name || !name[0]) {
        console_printf("Keyboard layout: %s\n", keymap_label(keymap_current()));
        console_write("Available: us (QWERTY), fr (AZERTY)\n");
        console_write("Usage: keymap <us|fr>\n");
        return;
    }
    if (keymap_set_by_name(name) != 0) {
        console_printf("keymap: unknown layout '%s' (available: us, fr)\n", name);
        return;
    }
    console_printf("Keyboard layout: %s\n", keymap_label(keymap_current()));
}

/* ============ Job Control Commands ============ */

static void cmd_jobs(void) {
    console_write("=== Background Jobs ===\n");
    task_t* task = task_current();
    if (!task) return;
    
    /* Walk through tasks and find those in background (different pgid than shell) */
    extern task_t* task_head;
    extern task_t* task_current(void);
    task_t* current = task_current();
    uint32_t shell_pgid = current ? current->pgid : 0;
    
    int job_num = 1;
    for (task_t* t = task_head; t; t = t->next) {
        if (t->state == TASK_READY || t->state == TASK_RUNNING) {
            /* Check if this task is a child of shell and in different process group */
            if (t->parent == current && t->pgid != shell_pgid) {
                console_printf("[%d]  Running  %s (pid=%u, pgid=%u)\n", 
                               job_num++, t->name, t->pid, t->pgid);
            }
        }
    }
    
    if (job_num == 1) {
        console_write("No active background jobs\n");
    }
}

static void cmd_fg(int argc, char* argv[]) {
    (void)argc; (void)argv;
    /* For simplicity, just list jobs - full implementation needs job tracking */
    console_write("fg: not fully implemented yet\n");
    cmd_jobs();
}

static void cmd_bg(int argc, char* argv[]) {
    (void)argc; (void)argv;
    /* For simplicity, just list jobs - full implementation needs job tracking */
    console_write("bg: not fully implemented yet\n");
    cmd_jobs();
}

static void cmd_ping6(const char* target) {
    uint8_t address[NET6_ADDR_LEN];
    if (!target || net6_parse_address(target, address) != 0) {
        console_write("usage: ping6 IPv6-address\n");
        return;
    }
    if (!net6_ready()) {
        console_write("ping6: no supported NIC\n");
        return;
    }
    char text[48];
    net6_format_address(address, text, sizeof(text));
    console_printf("PING6 %s\n", text);
    uint32_t rtt = 0;
    if (net6_ping(address, 2000, &rtt) == 0)
        console_printf("64 bytes from %s: time=%u ms\n", text, rtt);
    else
        console_printf("ping6: timeout for %s\n", text);
}

static void cmd_reboot(void) {
    serial_puts("[lifecycle] guest reboot requested\n");
    console_write("Rebooting...\n");
    __asm__ __volatile__("cli");
    /* Request a platform reset through the standard 8042 keyboard controller. */
    __asm__ __volatile__("outb %0, %1" : : "a"((uint8_t)0xFE), "Nd"((uint16_t)0x0064));
    for (;;) __asm__ __volatile__("hlt");
}

static void cmd_shutdown(void) {
    serial_puts("[lifecycle] guest shutdown requested\n");
    console_write("Shutting down...\n");
    __asm__ __volatile__("cli");
    /* QEMU/Bochs system power-off port used by the VM-only lifecycle profile. */
    __asm__ __volatile__("outw %0, %1" : : "a"((uint16_t)0x2000), "Nd"((uint16_t)0xB004));
    /* Deterministic QEMU test-device fallback: terminate the VM process. */
    __asm__ __volatile__("outl %0, %1" : : "a"((uint32_t)0x10), "Nd"((uint16_t)0x00F4));
    for (;;) __asm__ __volatile__("hlt");
}

void shell_run(void) {
    char line[SHELL_BUF];
    char* argv[8];
    shell_env_init();
    serial_puts("[shell] ready\n");
    console_write("Simple shell. Type 'help'.\n");
    for (;;) {
        shell_prompt();
        int len = shell_readline(line, SHELL_BUF);
        if (len <= 0) continue;
        int argc = tokenize(line, argv, 8);
        if (argc == 0) continue;
#if VM_STORAGE_TEST
        serial_printf("[shell-test] command=%s\n", argv[0]);
#endif
        if (strcmp(argv[0], "help") == 0) { cmd_help(); continue; }
        if (strcmp(argv[0], "reboot") == 0) { cmd_reboot(); continue; }
        if (strcmp(argv[0], "shutdown") == 0) { cmd_shutdown(); continue; }
        if (strcmp(argv[0], "clear") == 0) { cmd_clear(); continue; }
        if (strcmp(argv[0], "mem") == 0) { cmd_mem(); continue; }
        if (strcmp(argv[0], "irqs") == 0) { cmd_irqs(); continue; }
        if (strcmp(argv[0], "ifconfig") == 0) { cmd_ifconfig(); continue; }
        if (strcmp(argv[0], "ping") == 0) {
            cmd_ping(argc > 1 ? argv[1] : NULL);
            continue;
        }
        if (strcmp(argv[0], "ping6") == 0) {
            cmd_ping6(argc > 1 ? argv[1] : NULL);
            continue;
        }
        if (strcmp(argv[0], "ps") == 0) { cmd_ps(); continue; }
        if (strcmp(argv[0], "ls") == 0) { cmd_ls(argc > 1 ? argv[1] : "/"); continue; }
        if (strcmp(argv[0], "pwd") == 0) { cmd_pwd(); continue; }
        if (strcmp(argv[0], "cd") == 0) { cmd_cd(argc > 1 ? argv[1] : "/"); continue; }
        if (strcmp(argv[0], "mkdir") == 0) { cmd_mkdir(argc > 1 ? argv[1] : NULL); continue; }
        if (strcmp(argv[0], "cat") == 0) { cmd_cat(argc > 1 ? argv[1] : NULL); continue; }
        if (strcmp(argv[0], "stat") == 0) { cmd_stat(argc > 1 ? argv[1] : NULL); continue; }
        if (strcmp(argv[0], "mount") == 0) {
            cmd_mount(argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL,
                      argc > 3 ? argv[3] : NULL);
            continue;
        }
        if (strcmp(argv[0], "touch") == 0) { cmd_touch(argc > 1 ? argv[1] : NULL); continue; }
        if (strcmp(argv[0], "rm") == 0) { cmd_rm(argc > 1 ? argv[1] : NULL); continue; }
        if (strcmp(argv[0], "mv") == 0) {
            cmd_mv(argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
            continue;
        }
        if (strcmp(argv[0], "echo") == 0) {
            cmd_echo(argc, argv);
            continue;
        }
        if (strcmp(argv[0], "truncate") == 0) {
            cmd_truncate(argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
            continue;
        }
        if (strcmp(argv[0], "sync") == 0) {
            cmd_sync();
            continue;
        }
        if (strcmp(argv[0], "exec") == 0) { 
            /* Pass all argv starting from index 1 (the program path and its args) */
            if (argc > 1) {
                cmd_exec(argc - 1, &argv[1]);
            } else {
                console_write("exec: missing path\n");
            }
            continue;
        }
        if (strcmp(argv[0], "env") == 0) { cmd_env(); continue; }
        if (strcmp(argv[0], "setenv") == 0) { cmd_setenv(argc, argv); continue; }
        if (strcmp(argv[0], "unsetenv") == 0) { cmd_unsetenv(argc, argv); continue; }
        if (strcmp(argv[0], "kill") == 0) {
            /* Pass all argv starting from index 1 (PID and optional signal) */
            if (argc > 1) {
                cmd_kill(argc - 1, &argv[1]);
            } else {
                console_write("kill: missing PID\n");
            }
            continue;
        }
        if (strcmp(argv[0], "testpipe") == 0) {
            cmd_testpipe();
            continue;
        }
        if (strcmp(argv[0], "testdev") == 0) {
            cmd_testdev();
            continue;
        }
        if (strcmp(argv[0], "top") == 0) {
            cmd_top();
            continue;
        }
        if (strcmp(argv[0], "date") == 0) {
            cmd_date();
            continue;
        }
        if (strcmp(argv[0], "keymap") == 0) {
            cmd_keymap(argc > 1 ? argv[1] : 0);
            continue;
        }
        if (strcmp(argv[0], "jobs") == 0) {
            cmd_jobs();
            continue;
        }
        if (strcmp(argv[0], "fg") == 0) {
            cmd_fg(argc, argv);
            continue;
        }
        if (strcmp(argv[0], "bg") == 0) {
            cmd_bg(argc, argv);
            continue;
        }
        console_write("Unknown command. Type 'help'.\n");
    }
}
