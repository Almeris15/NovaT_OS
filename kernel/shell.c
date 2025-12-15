#include "shell.h"
#include "console.h"
#include "serial.h"
#include "keyboard.h"
#include "string.h"
#include "heap.h"
#include "fs/vfs.h"
#include "fs/btrfs.h"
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
    btrfs_readdir(p);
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
        console_write("Unknown command. Type 'help'.\n");
    }
}
