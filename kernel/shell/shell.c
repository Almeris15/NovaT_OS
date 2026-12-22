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
#include <task/service.h>
#include <stdint.h>

#define SHELL_BUF 256
#define MAX_PATH 256

static char current_dir[MAX_PATH] = "/";  /* Track current working directory */
static int shell_script_fd = -1;
enum { SHELL_CAPTURE_INITIAL = 4096 };
enum { SHELL_CAPTURE_LIMIT = 1024 * 1024 };
enum { SHELL_MAX_PIPELINE_STAGES = 4 };
static char* shell_capture;
static size_t shell_capture_len;
static size_t shell_capture_cap;
static int shell_capture_overflow; /* 1=limit, 2=allocation failure */
static int shell_capture_kind; /* 1=pipeline producer, 2=redirection */
static char shell_pipeline_stages[SHELL_MAX_PIPELINE_STAGES][SHELL_BUF];
static int shell_pipeline_stage_count;
static int shell_pipeline_next_stage;
static char* shell_pipeline_data;
static size_t shell_pipeline_len;
static int shell_pipeline_pending;
static int shell_pipeline_input_active;
static int shell_redirect_append;
static char shell_redirect_path[MAX_PATH];

static void shell_capture_char(char ch, void* context) {
    (void)context;
    if (shell_capture_overflow) return;
    if (!shell_capture) {
        shell_capture_overflow = 2;
        return;
    }
    if (shell_capture_len == shell_capture_cap) {
        if (shell_capture_cap >= SHELL_CAPTURE_LIMIT) {
            shell_capture_overflow = 1;
            return;
        }
        size_t new_cap = shell_capture_cap * 2;
        if (new_cap > SHELL_CAPTURE_LIMIT) new_cap = SHELL_CAPTURE_LIMIT;
        char* grown = (char*)realloc(shell_capture, (uint32_t)new_cap);
        if (!grown) {
            shell_capture_overflow = 2;
            return;
        }
        shell_capture = grown;
        shell_capture_cap = new_cap;
    }
    shell_capture[shell_capture_len++] = ch;
}

static void shell_capture_start(int kind) {
    shell_capture = (char*)malloc(SHELL_CAPTURE_INITIAL);
    shell_capture_len = 0;
    shell_capture_cap = shell_capture ? SHELL_CAPTURE_INITIAL : 0;
    shell_capture_overflow = shell_capture ? 0 : 2;
    shell_capture_kind = kind;
    if (shell_capture)
        console_set_output_hook(task_current(), shell_capture_char, NULL);
}

static void shell_capture_finish(void) {
    int kind = shell_capture_kind;
    shell_capture_kind = 0;
    console_clear_output_hook(task_current());
    if (!shell_capture) {
        console_write("shell: output capture allocation failed\n");
        return;
    }
    if (shell_capture_overflow == 2)
        console_write("shell: output capture allocation failed\n");
    else if (shell_capture_overflow)
        console_write("shell: output exceeds the 1 MiB capture limit\n");

    if (kind == 1) {
        if (shell_pipeline_data) {
            free(shell_pipeline_data);
            shell_pipeline_len = 0;
        }
        shell_pipeline_data = shell_capture;
        shell_pipeline_len = shell_capture_len;
        shell_capture = NULL;
        return;
    }

    const char* path = shell_redirect_path;
    int exists = vfs_stat(path, &(vfs_stat_t){0}) == 0;
    if (vfs_is_memfs_path(path)) {
        if (exists && !shell_redirect_append) vfs_unlink(path);
        if (!exists || !shell_redirect_append) {
            if (vfs_create_mem(path, 0, 0644) != 0) {
                console_printf("redirect: cannot create %s\n", path);
                free(shell_capture);
                shell_capture = NULL;
                return;
            }
        }
    } else {
        if (exists && !shell_redirect_append && vfs_truncate(path, 0) != 0) {
            console_printf("redirect: cannot truncate %s\n", path);
            free(shell_capture);
            shell_capture = NULL;
            return;
        }
        if (!exists && vfs_create(path, 0644) != 0) {
            console_printf("redirect: cannot create %s\n", path);
            free(shell_capture);
            shell_capture = NULL;
            return;
        }
    }
    int fd = vfs_open_mode(path, 1);
    if (fd < 0) {
        console_printf("redirect: cannot open %s\n", path);
    } else {
        if (shell_redirect_append && exists) {
            vfs_stat_t st;
            if (vfs_stat(path, &st) == 0)
                (void)vfs_lseek(fd, (int64_t)st.size, 0);
        }
        size_t written = 0;
        while (written < shell_capture_len) {
            uint32_t chunk = (uint32_t)(shell_capture_len - written);
            if (chunk > 4096) chunk = 4096;
            int n = vfs_write(fd, shell_capture + written, chunk);
            if (n <= 0) break;
            written += (size_t)n;
        }
        if (written != shell_capture_len || vfs_fsync(fd) != 0)
            console_printf("redirect: write failed for %s\n", path);
        vfs_close(fd);
    }
    free(shell_capture);
    shell_capture = NULL;
}

static int shell_prepare_pipeline(char* line) {
    char* segments[SHELL_MAX_PIPELINE_STAGES];
    int count = 0;
    char* cursor = line;
    for (;;) {
        char* bar = strchr(cursor, '|');
        if (bar) *bar = '\0';
        char* start = cursor;
        while (*start == ' ' || *start == '\t') start++;
        char* end = start + strlen(start);
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
        if (count >= SHELL_MAX_PIPELINE_STAGES) {
            console_write("shell: too many pipeline stages (max 4)\n");
            return -1;
        }
        if (!*start) {
            console_write("shell: invalid pipeline\n");
            return -1;
        }
        segments[count++] = start;
        if (!bar) break;
        cursor = bar + 1;
    }
    for (int i = 0; i < count; i++) {
        if (strlen(segments[i]) >= SHELL_BUF) {
            console_write("shell: invalid pipeline\n");
            return -1;
        }
        strlcpy(shell_pipeline_stages[i], segments[i], SHELL_BUF);
    }
    shell_pipeline_stage_count = count;
    shell_pipeline_next_stage = 1;
    shell_pipeline_pending = 1;
    strlcpy(line, shell_pipeline_stages[0], SHELL_BUF);
    shell_capture_start(1);
    return 0;
}

static int shell_prepare_command(char* line) {
    if (strchr(line, '|')) {
        return shell_prepare_pipeline(line);
    }

    char* redirect = strchr(line, '>');
    if (!redirect) return 0;
    int append = redirect[1] == '>';
    char* path = redirect + (append ? 2 : 1);
    *redirect = '\0';
    while (*path == ' ' || *path == '\t') path++;
    char* end = path + strlen(path);
    while (end > path && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
    if (!*line || !*path || strlen(path) >= sizeof(shell_redirect_path)) {
        console_write("shell: invalid redirection\n");
        return -1;
    }
    strlcpy(shell_redirect_path, path, sizeof(shell_redirect_path));
    shell_redirect_append = append;
    shell_capture_start(2);
    return 0;
}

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

static void shell_complete_path(char* buf, int* length, int maxlen) {
    int start = *length;
    while (start > 0 && buf[start - 1] != ' ' && buf[start - 1] != '\t')
        start--;
    int token_len = *length - start;
    if (token_len <= 0 || token_len >= MAX_PATH) return;
    char token[MAX_PATH], directory[MAX_PATH], stem[MAX_PATH];
    memcpy(token, buf + start, (size_t)token_len);
    token[token_len] = '\0';

    int slash = -1;
    for (int i = 0; i < token_len; i++)
        if (token[i] == '/') slash = i;
    int stem_start = slash + 1;
    int stem_len = token_len - stem_start;
    memcpy(stem, token + stem_start, (size_t)stem_len);
    stem[stem_len] = '\0';

    if (slash < 0) {
        memcpy(directory, current_dir, strlen(current_dir) + 1);
    } else if (token[0] == '/') {
        memcpy(directory, token, (size_t)slash + 1);
        directory[slash + 1] = '\0';
    } else {
        size_t cwd_len = strlen(current_dir);
        size_t prefix_len = (size_t)slash + 1;
        if (cwd_len + prefix_len + 1 > sizeof(directory)) return;
        memcpy(directory, current_dir, cwd_len);
        if (cwd_len > 1 && current_dir[cwd_len - 1] == '/') cwd_len--;
        size_t separator = (cwd_len == 1 && directory[0] == '/') ? 0 : 1;
        if (separator) directory[cwd_len++] = '/';
        memcpy(directory + cwd_len, token, prefix_len);
        directory[cwd_len + prefix_len] = '\0';
    }
    size_t dir_len = strlen(directory);
    if (dir_len > 1 && directory[dir_len - 1] == '/')
        directory[dir_len - 1] = '\0';

    vfs_dirent_t entries[32];
    int count = vfs_readdir_entries(directory, entries, 32);
    if (count <= 0) return;
    int matches = 0;
    size_t common = MAX_PATH;
    int only_directory = 0;
    for (int i = 0; i < count; i++) {
        if (strncmp(entries[i].name, stem, strlen(stem)) != 0) continue;
        size_t n = strlen(entries[i].name);
        if (matches == 0) {
            common = n;
            only_directory = entries[i].type == VFS_TYPE_DIR;
        } else {
            if (n < common) common = n;
            for (size_t j = 0; j < common; j++)
                if (entries[i].name[j] != entries[0].name[j]) {
                    /* Compute against the first matching name below. */
                    break;
                }
        }
        matches++;
    }
    if (!matches) return;

    /* Find the first matching entry and narrow the shared prefix. */
    const char* first = NULL;
    for (int i = 0; i < count; i++)
        if (strncmp(entries[i].name, stem, strlen(stem)) == 0) {
            first = entries[i].name;
            break;
        }
    if (!first) return;
    common = strlen(first);
    for (int i = 0; i < count; i++) {
        if (strncmp(entries[i].name, stem, strlen(stem)) != 0) continue;
        size_t j = 0, n = strlen(entries[i].name);
        while (j < common && j < n && first[j] == entries[i].name[j]) j++;
        common = j;
    }
    while ((size_t)stem_len < common && *length < maxlen - 1) {
        char ch = first[stem_len++];
        buf[(*length)++] = ch;
        token[token_len++] = ch;
        console_putchar(ch);
    }
    if (matches == 1 && only_directory && *length < maxlen - 1) {
        buf[(*length)++] = '/';
        console_putchar('/');
    } else if (matches == 1 && *length < maxlen - 1) {
        buf[(*length)++] = ' ';
        console_putchar(' ');
    }
}

static int shell_readline(char* buf, int maxlen) {
    enum { HISTORY_SIZE = 8, KEY_UP = 0x80, KEY_DOWN = 0x81 };
    static char history[HISTORY_SIZE][SHELL_BUF];
    static unsigned history_next;
    static unsigned history_count;
    int len = 0;
    int history_pos = -1;
    if (shell_script_fd >= 0) {
        int overflow = 0;
        char ch;
        for (;;) {
            int n = vfs_read(shell_script_fd, &ch, 1);
            if (n <= 0) {
                vfs_close(shell_script_fd);
                shell_script_fd = -1;
                if (len == 0) return 0;
                break;
            }
            if (ch == '\r') continue;
            if (ch == '\n') break;
            if (len < maxlen - 1) buf[len++] = ch;
            else overflow = 1;
        }
        if (overflow) {
            console_write("script: line too long; skipped\n");
            return 0;
        }
        buf[len] = '\0';
        console_printf("[script] %s\n", buf);
        return len;
    }
    while (1) {
        char c = keyboard_getchar_nb();
        if (c == 0) {
            /* No key available: yield so the scheduler can run other tasks
             * (e.g. user-mode hello) instead of spinning in hlt. */
            sys_yield();
            continue;
        }
        if ((unsigned char)c == KEY_UP || (unsigned char)c == KEY_DOWN) {
            if (!history_count) continue;
            if ((unsigned char)c == KEY_UP) {
                if (history_pos < (int)history_count - 1) history_pos++;
            } else if (history_pos >= 0) {
                history_pos--;
            }
            for (int i = 0; i < len; i++) console_write("\b \b");
            len = 0;
            if (history_pos >= 0) {
                unsigned slot = (history_next + HISTORY_SIZE - 1 -
                                 (unsigned)history_pos) % HISTORY_SIZE;
                while (history[slot][len] && len < maxlen - 1) {
                    buf[len] = history[slot][len];
                    console_putchar(buf[len++]);
                }
            }
            continue;
        }
        if (c == '\t') {
            /* Complete command names when editing the first token. */
            static const char* const commands[] = {
                "help", "clear", "mem", "ps", "jobs", "fg", "bg", "ls",
                "cd", "pwd", "mkdir", "cat", "stat", "mount", "touch",
                "rm", "mv", "echo", "truncate", "sync", "exec", "env",
                "setenv", "unsetenv", "kill", "top", "date", "keymap",
                "reboot", "shutdown", "ifconfig", "ping", "ping6", "cp",
                "du", "find", "grep", "source", "chmod", "service"
            };
            int first_token = 1;
            for (int i = 0; i < len; i++)
                if (buf[i] == ' ' || buf[i] == '\t') first_token = 0;
            if (first_token && !strchr(buf, '/')) {
                const char* match = NULL;
                unsigned matches = 0;
                for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
                    if (strncmp(commands[i], buf, (size_t)len) == 0) {
                        match = commands[i];
                        matches++;
                    }
                }
                if (matches == 1 && match) {
                    while (len < maxlen - 1 && match[len]) {
                        buf[len] = match[len];
                        console_putchar(buf[len++]);
                    }
                    if (len < maxlen - 1) {
                        buf[len++] = ' ';
                        console_putchar(' ');
                    }
                } else if (matches == 0) {
                    shell_complete_path(buf, &len, maxlen);
                }
            } else {
                shell_complete_path(buf, &len, maxlen);
            }
            continue;
        }
        if (c == '\r' || c == '\n') {
            console_write("\n");
            buf[len] = '\0';
            if (len) {
                unsigned slot = history_next;
                memcpy(history[slot], buf, (size_t)len + 1);
                history_next = (history_next + 1) % HISTORY_SIZE;
                if (history_count < HISTORY_SIZE) history_count++;
            }
            return len;
        }
        if (c == '\b' || c == 0x7F) {
            if (len > 0) {
                len--;
                console_write("\b \b");
            }
            history_pos = -1;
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
    console_write("  cp <src> <dst>  - Copy a regular file\n");
    console_write("  du [path]       - Show total file bytes (recursive)\n");
    console_write("  find [path] [name] - List paths, optionally by basename\n");
    console_write("  grep <text> <file> - Print matching lines\n");
    console_write("  chmod <mode> <path> - Set permission metadata (no access control)\n");
    console_write("  service <list|start|stop|restart|log> [name] - Manage /persist services\n");
    console_write("  Pipeline: command | command | grep <text> - (up to 4 stages)\n");
    console_write("  Redirection: command > file or command >> file\n");
    console_write("  source <file>   - Run a plain-text script (one command per line)\n");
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

static void cmd_service(int argc, char* argv[]) {
    if (argc < 2 || !argv[1] || !argv[1][0]) {
        console_write("service: usage: service <list|start|stop|restart|log> [name]\n");
        return;
    }
    const char* action = argv[1];
    if (strcmp(action, "list") == 0) {
        service_manager_list();
        return;
    }
    const char* name = argc > 2 ? argv[2] : NULL;
    if (!name || !name[0]) {
        console_printf("service: %s requires a name\n", action);
        return;
    }
    if (strcmp(action, "start") == 0) {
        service_manager_start(name);
    } else if (strcmp(action, "stop") == 0) {
        service_manager_stop(name);
    } else if (strcmp(action, "restart") == 0) {
        service_manager_restart(name);
    } else if (strcmp(action, "log") == 0) {
        service_manager_log(name);
    } else {
        console_write("service: usage: service <list|start|stop|restart|log> [name]\n");
    }
}

static void cmd_ps(void) {
    task_list_all();
}

static void cmd_ls(const char* path) {
    const char* p = (path && path[0]) ? path : "/";
    console_printf("Listing %s...\n", p);
    /* Keep the VFS diagnostic path, and also render entries through the
     * console so shell redirection captures the actual command output. */
    vfs_readdir(p);
    vfs_dirent_t entries[32];
    int count = vfs_readdir_entries(p, entries, 32);
    if (count < 0) {
        console_write("ls: directory listing exceeds the 32-entry display limit\n");
        return;
    }
    for (int i = 0; i < count; i++)
        console_printf("%s%s\n", entries[i].name,
                       entries[i].type == VFS_TYPE_DIR ? "/" : "");
}

static void cmd_cat(const char* path) {
    if (!path || !path[0]) {
        console_write("cat: missing path\n");
        return;
    }
    if (strcmp(path, "-") == 0) {
        if (!shell_pipeline_input_active) {
            console_write("cat: no pipeline input\n");
            return;
        }
        console_write_n(shell_pipeline_data, shell_pipeline_len);
        return;
    }
    int fd = vfs_open_mode(path, 0);
    if (fd < 0) {
        console_printf("cat: cannot open %s\n", path);
        return;
    }
    char* buf = (char*)malloc(4096);
    if (!buf) {
        console_write("cat: oom\n");
        vfs_close(fd);
        return;
    }
    int n;
    while ((n = vfs_read(fd, buf, 4096)) > 0) {
        console_write_n(buf, (size_t)n);
    }
    free(buf);
    vfs_close(fd);
}

static int shell_is_directory(const vfs_stat_t* st) {
    return (st->mode & 0xF000) == VFS_TYPE_DIR;
}

static int shell_contains(const char* text, const char* needle) {
    if (!needle[0]) return 1;
    for (const char* p = text; *p; p++)
        if (strncmp(p, needle, strlen(needle)) == 0) return 1;
    return 0;
}

static void cmd_cp(const char* source, const char* destination) {
    if (!source || !destination) {
        console_write("cp: usage: cp <source> <destination>\n");
        return;
    }
    vfs_stat_t st;
    if (vfs_stat(source, &st) != 0 || shell_is_directory(&st)) {
        console_printf("cp: not a readable file: %s\n", source);
        return;
    }
    int in = vfs_open_mode(source, 0);
    if (in < 0) { console_printf("cp: cannot open %s\n", source); return; }
    if (vfs_stat(destination, &st) != 0 &&
        vfs_create(destination, 0644) != 0 &&
        vfs_create_mem(destination, 0, 0644) != 0) {
        console_printf("cp: cannot create %s\n", destination);
        vfs_close(in);
        return;
    }
    if (vfs_truncate(destination, 0) != 0) {
        console_printf("cp: cannot truncate %s\n", destination);
        vfs_close(in);
        return;
    }
    int out = vfs_open_mode(destination, 1);
    if (out < 0) {
        console_printf("cp: cannot open %s for writing\n", destination);
        vfs_close(in);
        return;
    }
    char buf[1024];
    int failed = 0, n;
    while ((n = vfs_read(in, buf, sizeof(buf))) > 0) {
        if (vfs_write(out, buf, (uint32_t)n) != n) { failed = 1; break; }
    }
    if (n < 0) failed = 1;
    vfs_close(in);
    vfs_close(out);
    console_printf(failed ? "cp: copy failed\n" : "Copied %s to %s\n",
                   source, destination);
}

static uint64_t cmd_du_walk(const char* path, unsigned depth) {
    vfs_stat_t st;
    if (depth > 8 || vfs_stat(path, &st) != 0) return 0;
    uint64_t total = st.size;
    if (!shell_is_directory(&st)) return total;
    vfs_dirent_t entries[32];
    int count = vfs_readdir_entries(path, entries, 32);
    for (int i = 0; i < count; i++) {
        if (!strcmp(entries[i].name, ".") || !strcmp(entries[i].name, ".."))
            continue;
        char child[256];
        size_t plen = strlen(path), nlen = strlen(entries[i].name);
        if (plen + nlen + 2 > sizeof(child)) continue;
        memcpy(child, path, plen);
        if (plen && path[plen - 1] != '/') child[plen++] = '/';
        memcpy(child + plen, entries[i].name, nlen + 1);
        total += cmd_du_walk(child, depth + 1);
    }
    return total;
}

static void cmd_du(const char* path) {
    const char* target = path && path[0] ? path : ".";
    vfs_stat_t st;
    if (vfs_stat(target, &st) != 0) {
        console_printf("du: cannot access %s\n", target);
        return;
    }
    console_printf("%u\t%s\n", (uint32_t)cmd_du_walk(target, 0), target);
}

static void cmd_find_walk(const char* path, const char* name, unsigned depth) {
    if (depth > 8) return;
    vfs_stat_t st;
    if (vfs_stat(path, &st) != 0) return;
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (!name || !name[0] || strcmp(base, name) == 0)
        console_printf("%s\n", path);
    if (!shell_is_directory(&st)) return;
    vfs_dirent_t entries[32];
    int count = vfs_readdir_entries(path, entries, 32);
    for (int i = 0; i < count; i++) {
        if (!strcmp(entries[i].name, ".") || !strcmp(entries[i].name, ".."))
            continue;
        char child[256];
        size_t plen = strlen(path), nlen = strlen(entries[i].name);
        if (plen + nlen + 2 > sizeof(child)) continue;
        memcpy(child, path, plen);
        if (plen && path[plen - 1] != '/') child[plen++] = '/';
        memcpy(child + plen, entries[i].name, nlen + 1);
        cmd_find_walk(child, name, depth + 1);
    }
}

static void cmd_find(const char* path, const char* name) {
    const char* root = path && path[0] ? path : ".";
    vfs_stat_t st;
    if (vfs_stat(root, &st) != 0) {
        console_printf("find: cannot access %s\n", root);
        return;
    }
    cmd_find_walk(root, name, 0);
}

static void cmd_grep(const char* needle, const char* path) {
    if (!needle || !needle[0] || !path || !path[0]) {
        console_write("grep: usage: grep <text> <file>\n");
        return;
    }
    char line[512];
    int length = 0, n, matched = 0;
    char buf[256];
    if (strcmp(path, "-") == 0) {
        if (!shell_pipeline_input_active) {
            console_write("grep: no pipeline input\n");
            return;
        }
        for (size_t i = 0; i < shell_pipeline_len; i++) {
            char ch = shell_pipeline_data[i];
            if (ch == '\n' || length == (int)sizeof(line) - 1) {
                line[length] = '\0';
                if (shell_contains(line, needle)) {
                    console_printf("%s\n", line);
                    matched = 1;
                }
                length = 0;
            } else line[length++] = ch;
        }
        if (length) {
            line[length] = '\0';
            if (shell_contains(line, needle)) {
                console_printf("%s\n", line);
                matched = 1;
            }
        }
        if (!matched) console_write("No matches\n");
        return;
    }
    int fd = vfs_open_mode(path, 0);
    if (fd < 0) { console_printf("grep: cannot open %s\n", path); return; }
    while ((n = vfs_read(fd, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < n; i++) {
            if (buf[i] == '\n' || length == (int)sizeof(line) - 1) {
                line[length] = '\0';
                if (shell_contains(line, needle)) {
                    console_printf("%s:%s\n", path, line);
                    matched = 1;
                }
                length = 0;
            } else line[length++] = buf[i];
        }
    }
    if (length) {
        line[length] = '\0';
        if (shell_contains(line, needle)) console_printf("%s:%s\n", path, line);
    }
    vfs_close(fd);
    (void)matched;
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

static int shell_join_args(char* out, size_t cap, char* argv[], int first,
                           int last) {
    size_t used = 0;
    for (int i = first; i <= last; i++) {
        if (i > first) {
            if (used + 1 >= cap) return -1;
            out[used++] = ' ';
        }
        size_t len = strlen(argv[i]);
        if (used + len >= cap) return -1;
        memcpy(out + used, argv[i], len);
        used += len;
    }
    out[used] = '\0';
    return 0;
}

static void cmd_echo(int argc, char* argv[]) {
    /* Forms:
       - echo TEXT               -> print TEXT (multiple words join with spaces)
       - echo TEXT > <path>      -> overwrite file with TEXT and newline
       - echo TEXT >> <path>     -> append TEXT and newline to file
       - echo TEXT <path>        -> legacy shorthand for writing TEXT
       Paths may be under /mem or a writable /disk mount. */
    if (argc <= 1) { console_write("\n"); return; }
    int op_index = -1;
    int append = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], ">>") == 0) {
            append = 1;
            op_index = i;
            break;
        }
        if (strcmp(argv[i], ">") == 0) {
            append = 0;
            op_index = i;
            break;
        }
    }
    const char* path = NULL;
    int text_last = argc - 1;
    if (op_index < 0 && shell_capture_kind != 2 && argc == 3 &&
        argv[2][0] == '/') {
        /* Backwards-compatible shorthand: echo TEXT /path */
        path = argv[2];
        text_last = 1;
    } else if (op_index >= 0) {
        if (op_index + 1 >= argc) {
            console_write("echo: missing path\n");
            return;
        }
        path = argv[op_index + 1];
        text_last = op_index - 1;
    }
    if (!path) {
        char text[SHELL_BUF];
        if (shell_join_args(text, sizeof(text), argv, 1, argc - 1) != 0) {
            console_write("echo: line too long\n");
            return;
        }
        console_write(text);
        console_write("\n");
        return;
    }
    if (!path[0]) { console_write("echo: missing path\n"); return; }

    int is_mem = (strncmp(path, "/mem/", 5) == 0);
    if (!is_mem && !shell_writable_btrfs_path(path)) {
        console_write("echo: path must be under /mem or a writable /disk mount\n");
        return;
    }

    char text[SHELL_BUF];
    if (text_last < 1) {
        text[0] = '\0';
    } else if (shell_join_args(text, sizeof(text) - 1, argv, 1, text_last) != 0) {
        console_write("echo: line too long\n");
        return;
    }
    size_t text_len = strlen(text);
    text[text_len++] = '\n';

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
    int n = vfs_write(fd, text, (uint32_t)text_len);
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

static void cmd_chmod(const char* mode_text, const char* path) {
    if (!mode_text || !path) {
        console_write("chmod: usage: chmod <octal-mode> <path>\n");
        return;
    }
    uint32_t mode = 0;
    if (!mode_text[0]) {
        console_write("chmod: mode must be octal (000-777)\n");
        return;
    }
    for (const char* p = mode_text; *p; p++) {
        if (*p < '0' || *p > '7' || mode > 0777u / 8u) {
            console_write("chmod: mode must be octal (000-777)\n");
            return;
        }
        mode = mode * 8 + (uint32_t)(*p - '0');
        if (mode > 0777u) {
            console_write("chmod: mode must be octal (000-777)\n");
            return;
        }
    }
    if (vfs_chmod(path, mode) != 0) {
        console_printf("chmod: failed: %s\n", path);
        return;
    }
    console_printf("chmod: %s mode=%03o (metadata only; access is not enforced)\n",
                   path, mode);
}

static void cmd_source(const char* path) {
    if (!path || !path[0]) {
        console_write("source: usage: source <script>\n");
        return;
    }
    if (shell_script_fd >= 0) {
        console_write("source: nested scripts are not supported\n");
        return;
    }
    shell_script_fd = vfs_open_mode(path, 0);
    if (shell_script_fd < 0) {
        console_printf("source: cannot open %s\n", path);
        return;
    }
    console_printf("Running script: %s\n", path);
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
    service_manager_shutdown();
    serial_puts("[lifecycle] guest reboot requested\n");
    console_write("Rebooting...\n");
    __asm__ __volatile__("cli");
    /* Request a platform reset through the standard 8042 keyboard controller. */
    __asm__ __volatile__("outb %0, %1" : : "a"((uint8_t)0xFE), "Nd"((uint16_t)0x0064));
    for (;;) __asm__ __volatile__("hlt");
}

static void cmd_shutdown(void) {
    service_manager_shutdown();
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
        if (shell_pipeline_input_active) {
            free(shell_pipeline_data);
            shell_pipeline_data = NULL;
            shell_pipeline_len = 0;
            shell_pipeline_input_active = 0;
        }
        if (shell_capture_kind) shell_capture_finish();
        int pipeline_consumer = shell_pipeline_pending;
        int len;
        if (pipeline_consumer) {
            shell_pipeline_pending = 0;
            shell_pipeline_input_active = 1;
            strlcpy(line, shell_pipeline_stages[shell_pipeline_next_stage],
                    sizeof(line));
            shell_pipeline_next_stage++;
            if (shell_pipeline_next_stage < shell_pipeline_stage_count) {
                shell_capture_start(1);
                shell_pipeline_pending = 1;
            } else {
                shell_pipeline_stage_count = 0;
                shell_pipeline_next_stage = 0;
            }
            len = (int)strlen(line);
        } else {
            shell_prompt();
            len = shell_readline(line, SHELL_BUF);
        }
        if (len <= 0) continue;
        if (!pipeline_consumer && shell_prepare_command(line) != 0) continue;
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
        if (strcmp(argv[0], "cp") == 0) {
            cmd_cp(argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
            continue;
        }
        if (strcmp(argv[0], "du") == 0) {
            cmd_du(argc > 1 ? argv[1] : NULL);
            continue;
        }
        if (strcmp(argv[0], "find") == 0) {
            cmd_find(argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
            continue;
        }
        if (strcmp(argv[0], "grep") == 0) {
            cmd_grep(argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
            continue;
        }
        if (strcmp(argv[0], "chmod") == 0) {
            cmd_chmod(argc > 1 ? argv[1] : NULL, argc > 2 ? argv[2] : NULL);
            continue;
        }
        if (strcmp(argv[0], "service") == 0) {
            cmd_service(argc, argv);
            continue;
        }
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
        if (strcmp(argv[0], "source") == 0) {
            cmd_source(argc > 1 ? argv[1] : NULL);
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
