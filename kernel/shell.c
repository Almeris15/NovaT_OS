#include "shell.h"
#include "console.h"
#include "serial.h"
#include "keyboard.h"
#include "string.h"
#include "heap.h"
#include "fs/vfs.h"
#include "fs/btrfs.h"
#include "syscall.h"
#include "paging.h"

#define SHELL_BUF 256

static void shell_prompt(void) {
    console_set_color(VGA_LIGHTGREEN, VGA_BLACK);
    console_write("nova> ");
    console_set_color(VGA_LIGHTGRAY, VGA_BLACK);
}

static int shell_readline(char* buf, int maxlen) {
    int len = 0;
    while (1) {
        char c = keyboard_getchar();
        if (c == '\r' || c == '\n') {
            console_write("\n");
            buf[len] = '\0';
            return len;
        }
        if (c == '\b') {
            if (len > 0) {
                len--;
                console_write("\b \b");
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
    console_write("  ls [path]       - List directory\n");
    console_write("  cat <path>      - Print file contents\n");
    console_write("  touch <path>    - Create empty file (use /mem/...)\n");
    console_write("  rm <path>       - Remove file (use /mem/...)\n");
    console_write("  echo [text] [> | >>] <path> - Print or write text (memfs)\n");
    console_write("  exec <path>     - Execute ELF64 user program\n");
}

static void cmd_clear(void) {
    console_clear();
}

static void cmd_mem(void) {
    uint32_t free = paging_free_frames();
    console_printf("Free frames: %d\n", free);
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
    if (to_read > 4096) to_read = 4096; /* safety */
    char* buf = (char*)malloc((size_t)to_read + 1);
    if (!buf) { console_write("cat: oom\n"); return; }
    int n = vfs_read(fd, buf, (uint32_t)to_read);
    if (n > 0) {
        buf[n] = '\0';
        console_write(buf);
    }
    free(buf);
}

static void cmd_touch(const char* path) {
    if (!path || !path[0]) { console_write("touch: missing path\n"); return; }
    if (strncmp(path, "/mem/", 5) != 0) {
        console_write("touch: only supported under /mem (volatile)\n");
        return;
    }
    extern int vfs_create_mem(const char* path);
    if (vfs_create_mem(path) == 0) {
        console_printf("Created: %s\n", path);
    } else {
        console_printf("touch: failed: %s\n", path);
    }
}

static void cmd_rm(const char* path) {
    if (!path || !path[0]) { console_write("rm: missing path\n"); return; }
    if (vfs_unlink(path) == 0) {
        console_printf("Removed: %s\n", path);
    } else {
        console_printf("rm: failed: %s\n", path);
    }
}

static void cmd_echo(int argc, char* argv[]) {
    /* Forms:
       - echo TEXT               -> print TEXT
       - echo TEXT > /mem/file   -> overwrite file with TEXT
       - echo TEXT >> /mem/file  -> append TEXT to file
    */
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
    if (strncmp(path, "/mem/", 5) != 0) {
        console_write("echo: only supports /mem paths\n");
        return;
    }
    const char* text = argv[1];
    if (!append) {
        /* Overwrite: unlink if exists, then create */
        vfs_unlink(path);
        extern int vfs_create_mem(const char* path);
        vfs_create_mem(path);
    } else {
        /* Ensure exists for append */
        extern int vfs_create_mem(const char* path);
        vfs_create_mem(path);
    }
    int fd = vfs_open(path);
    if (fd < 0) { console_write("echo: cannot open file\n"); return; }
    int n = vfs_write(fd, text, (uint32_t)strlen(text));
    if (n < 0) { console_write("echo: write failed\n"); }
    vfs_close(fd);
}

static void cmd_exec(const char* path) {
    if (!path || !path[0]) { console_write("exec: missing path\n"); return; }
    int rc = sys_exec(path);
    if (rc != 0) {
        console_write("exec: failed to load program\n");
    } else {
        console_write("exec: program loaded; will enter user mode on schedule\n");
    }
}

void shell_run(void) {
    char line[SHELL_BUF];
    char* argv[8];
    console_write("Simple shell. Type 'help'.\n");
    for (;;) {
        shell_prompt();
        int len = shell_readline(line, SHELL_BUF);
        if (len <= 0) continue;
        int argc = tokenize(line, argv, 8);
        if (argc == 0) continue;
        if (strcmp(argv[0], "help") == 0) { cmd_help(); continue; }
        if (strcmp(argv[0], "clear") == 0) { cmd_clear(); continue; }
        if (strcmp(argv[0], "mem") == 0) { cmd_mem(); continue; }
        if (strcmp(argv[0], "ls") == 0) { cmd_ls(argc > 1 ? argv[1] : "/"); continue; }
        if (strcmp(argv[0], "cat") == 0) { cmd_cat(argc > 1 ? argv[1] : NULL); continue; }
        if (strcmp(argv[0], "touch") == 0) { cmd_touch(argc > 1 ? argv[1] : NULL); continue; }
        if (strcmp(argv[0], "rm") == 0) { cmd_rm(argc > 1 ? argv[1] : NULL); continue; }
        if (strcmp(argv[0], "echo") == 0) { cmd_echo(argc, argv); continue; }
        if (strcmp(argv[0], "exec") == 0) { cmd_exec(argc > 1 ? argv[1] : NULL); continue; }
        console_write("Unknown command. Type 'help'.\n");
    }
}
