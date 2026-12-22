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
        int written = write(out_fd, buf, n);
        if (written != n) {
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

static int cmd_list(const char* path) {
    vfs_dirent_t entries[64];
    int count = readdir(path, entries, 64);
    if (count < 0) {
        printf("Error: Cannot list %s\n", path);
        return 1;
    }
    printf("[fileutil] ls %s\n", path);
    int files = 0, dirs = 0;
    for (int i = 0; i < count; i++) {
        char full[MAXLINE];
        char* end = full;
        size_t plen = strlen(path);
        if (plen >= sizeof(full) - 2) continue;
        memcpy(full, path, plen);
        end += plen;
        if (plen == 0 || path[plen - 1] != '/') *end++ = '/';
        size_t nlen = strlen(entries[i].name);
        if (nlen > (size_t)(full + sizeof(full) - 1 - end)) continue;
        memcpy(end, entries[i].name, nlen + 1);

        int is_dir = (entries[i].type & 0xF000) == 0x4000;
        int size = -1;
        vfs_stat_t st;
        if (stat(full, &st) == 0) {
            is_dir = (st.mode & 0xF000) == 0x4000;
            size = (int)st.size;
        }
        if (is_dir) {
            dirs++;
            printf("  d %d %s/\n", size, entries[i].name);
        } else {
            files++;
            printf("  - %d %s\n", size, entries[i].name);
        }
    }
    printf("[fileutil] %d file(s), %d directory entries\n", files, dirs);
    return 0;
}

static int cmd_move(const char* src, const char* dst) {
    if (rename(src, dst) != 0) {
        printf("Error: Cannot move %s to %s\n", src, dst);
        return 1;
    }
    printf("Moved %s to %s\n", src, dst);
    return 0;
}

static int cmd_remove(const char* path) {
    if (unlink(path) != 0) {
        printf("Error: Cannot remove %s\n", path);
        return 1;
    }
    printf("Removed %s\n", path);
    return 0;
}

static int cmd_truncate(const char* path) {
    int fd = openat(AT_FDCWD, path, O_WRONLY | O_TRUNC, 0);
    if (fd < 0) {
        printf("Error: Cannot truncate %s\n", path);
        return 1;
    }
    if (fsync(fd) != 0) {
        printf("Error: Cannot sync truncated file %s\n", path);
        close(fd);
        return 1;
    }
    close(fd);
    printf("Truncated %s\n", path);
    return 0;
}

/* Deterministic fill pattern shared with the host verifier. Each line is
 * <line_len> bytes including the trailing newline: a fixed 10-byte marker
 * "L%08u:" followed by lowercase letters derived from the line and column. */
static int parse_uint_arg(const char* text, uint32_t* out) {
    if (!text || !text[0] || !out) return -1;
    uint32_t value = 0;
    for (const char* p = text; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
        uint32_t digit = (uint32_t)(*p - '0');
        if (value > (0xFFFFFFFFu - digit) / 10u) return -1;
        value = value * 10u + digit;
    }
    *out = value;
    return 0;
}

static void fill_line(char* dst, uint32_t line, uint32_t line_len) {
    uint32_t n = line;
    for (int i = 8; i >= 1; i--) {
        dst[i] = (char)('0' + (n % 10u));
        n /= 10u;
    }
    dst[0] = 'L';
    dst[9] = ':';
    for (uint32_t col = 10; col + 1 < line_len; col++) {
        dst[col] = (char)('a' + ((line * 7u + (col - 10u) * 3u) % 26u));
    }
    dst[line_len - 1] = '\n';
}

static int cmd_fill(const char* path, const char* size_text,
                    const char* line_text) {
    uint32_t bytes = 0;
    uint32_t line_len = 1024;
    if (!path || !path[0] || parse_uint_arg(size_text, &bytes) != 0) {
        printf("Usage: fileutil fill <path> <bytes> [line_len]\n");
        return 1;
    }
    if (line_text && line_text[0] &&
        parse_uint_arg(line_text, &line_len) != 0) {
        printf("Error: invalid line length\n");
        return 1;
    }
    if (line_len < 16 || line_len > MAXLINE ||
        bytes == 0 || (bytes % line_len) != 0) {
        printf("Error: size must be a non-zero multiple of line length (16..1024)\n");
        return 1;
    }
    int fd = openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        printf("Error: Cannot create %s\n", path);
        return 1;
    }
    uint32_t chunk_cap = 64u * 1024u;
    char* chunk = (char*)malloc(chunk_cap);
    if (!chunk) {
        printf("Error: out of memory\n");
        close(fd);
        return 1;
    }
    uint32_t chunk_len = 0;
    uint32_t line_count = bytes / line_len;
    for (uint32_t line = 0; line < line_count; line++) {
        if (chunk_len + line_len > chunk_cap) {
            uint32_t off = 0;
            while (off < chunk_len) {
                int w = write(fd, chunk + off, chunk_len - off);
                if (w <= 0) {
                    printf("Error: write failed\n");
                    free(chunk);
                    close(fd);
                    return 1;
                }
                off += (uint32_t)w;
            }
            chunk_len = 0;
        }
        fill_line(chunk + chunk_len, line, line_len);
        chunk_len += line_len;
    }
    if (chunk_len > 0) {
        uint32_t off = 0;
        while (off < chunk_len) {
            int w = write(fd, chunk + off, chunk_len - off);
            if (w <= 0) {
                printf("Error: write failed\n");
                free(chunk);
                close(fd);
                return 1;
            }
            off += (uint32_t)w;
        }
    }
    free(chunk);
    if (fsync(fd) != 0) {
        printf("Error: sync failed\n");
        close(fd);
        return 1;
    }
    close(fd);
    printf("[fileutil] wrote %u bytes (%u lines, line=%u) to %s\n",
           bytes, line_count, line_len, path);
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
        printf("    ls [dir]         - List a directory (default /persist)\n");
        printf("    mv <src> <dst>   - Move or rename a file\n");
        printf("    rm <file>        - Remove a file\n");
        printf("    truncate <file>  - Truncate a file to zero bytes\n");
        printf("    dump <file>      - Hex dump file\n");
        printf("    fill <path> <bytes> [line_len] - Write deterministic test data\n");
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

    if (strcmp(argv[1], "ls") == 0) {
        return cmd_list(argc < 3 ? "/persist" : argv[2]);
    }

    if (strcmp(argv[1], "mv") == 0) {
        if (argc < 4) {
            printf("Usage: fileutil mv <src> <dst>\n");
            return 1;
        }
        return cmd_move(argv[2], argv[3]);
    }

    if (strcmp(argv[1], "rm") == 0) {
        if (argc < 3) {
            printf("Usage: fileutil rm <file>\n");
            return 1;
        }
        return cmd_remove(argv[2]);
    }

    if (strcmp(argv[1], "truncate") == 0) {
        if (argc < 3) {
            printf("Usage: fileutil truncate <file>\n");
            return 1;
        }
        return cmd_truncate(argv[2]);
    }

    if (strcmp(argv[1], "fill") == 0) {
        if (argc < 4) {
            printf("Usage: fileutil fill <path> <bytes> [line_len]\n");
            return 1;
        }
        return cmd_fill(argv[2], argv[3], argc > 4 ? argv[4] : NULL);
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
