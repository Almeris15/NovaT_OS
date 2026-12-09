/* fileutil.c - File utilities for NovaT OS */

#include "libc/libc.h"

#define MAXLINE 1024

static int file_size_fd(int fd) {
    char buf[MAXLINE];
    int total = 0;
    int n;
    while ((n = read(fd, buf, MAXLINE)) > 0) {
        total += n;
    }
    close(fd);
    return total;
}

int cmd_size(const char* filename) {
    int fd = open(filename);
    if (fd < 0) {
        printf("Error: Cannot open %s\n", filename);
        return 1;
    }
    int size = file_size_fd(fd);
    printf("%s: %d bytes\n", filename, size);
    return 0;
}

int cmd_type(const char* filename) {
    int fd = open(filename);
    if (fd < 0) {
        printf("Error: Cannot open %s\n", filename);
        return 1;
    }
    char buf[MAXLINE];
    int n;
    while ((n = read(fd, buf, MAXLINE - 1)) > 0) {
        buf[n] = '\0';
        printf("%s", buf);
    }
    close(fd);
    printf("\n");
    return 0;
}

int cmd_copy(const char* src, const char* dst) {
    int in_fd = open(src);
    if (in_fd < 0) {
        printf("Error: Cannot open source %s\n", src);
        return 1;
    }
    int out_fd = openat(AT_FDCWD, dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        printf("Error: Cannot open destination %s\n", dst);
        close(in_fd);
        return 1;
    }
    char buf[MAXLINE];
    int total = 0;
    int n;
    printf("Copying %s to %s\n", src, dst);
    while ((n = read(in_fd, buf, MAXLINE)) > 0) {
        printf("[fileutil] read %d bytes\n", n);
        if (write(out_fd, buf, n) != n) {
            printf("Error: Write failed\n");
            close(in_fd);
            close(out_fd);
            return 1;
        }
        total += n;
    }
    if (n < 0) {
        printf("Error: read failed\n");
        close(in_fd);
        close(out_fd);
        return 1;
    }
    close(in_fd);
    if (fsync(out_fd) != 0) {
        printf("Error: sync failed\n");
        close(out_fd);
        return 1;
    }
    close(out_fd);
    printf("Copied %d bytes from %s to %s\n", total, src, dst);
    return 0;
}

int cmd_dump(const char* filename) {
    int fd = open(filename);
    if (fd < 0) {
        printf("Error: Cannot open %s\n", filename);
        return 1;
    }
    unsigned char buf[16];
    int offset = 0;
    int n;
    while ((n = read(fd, buf, 16)) > 0) {
        printf("%04x: ", offset);
        for (int i = 0; i < n; i++) {
            printf("%02x ", buf[i]);
        }
        for (int i = n; i < 16; i++) {
            printf("   ");
        }
        printf(" |");
        for (int i = 0; i < n; i++) {
            unsigned char c = buf[i];
            printf("%c", (c >= 32 && c < 127) ? c : '.');
        }
        printf("|\n");
        offset += n;
    }
    close(fd);
    return 0;
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        printf("Usage: %s <command> [args]\n", argv[0]);
        printf("  Commands:\n");
        printf("    size <file>      - Show file size\n");
        printf("    copy <src> <dst> - Copy file\n");
        printf("    dump <file>      - Hex dump file\n");
        printf("    type <file>      - Display file contents\n");
        return 1;
    }

    if (strcmp(argv[1], "size") == 0) {
        if (argc < 3) {
            printf("Usage: fileutil size <file>\n");
            return 1;
        }
        return cmd_size(argv[2]);
    }

    if (strcmp(argv[1], "type") == 0) {
        if (argc < 3) {
            printf("Usage: fileutil type <file>\n");
            return 1;
        }
        return cmd_type(argv[2]);
    }

    if (strcmp(argv[1], "copy") == 0) {
        if (argc < 4) {
            printf("Usage: fileutil copy <src> <dst>\n");
            return 1;
        }
        return cmd_copy(argv[2], argv[3]);
    }

    if (strcmp(argv[1], "dump") == 0) {
        if (argc < 3) {
            printf("Usage: fileutil dump <file>\n");
            return 1;
        }
        return cmd_dump(argv[2]);
    }

    printf("Unknown command: %s\n", argv[1]);
    return 1;
}
