/* editor.c - Simple text editor for NovaT OS */

#include "libc/libc.h"

#define MAXLINES 8192
#define MAXLINE  1024
#define MAX_FILE_BYTES (8u * 1024u * 1024u)
#define IO_BUF_SIZE (64u * 1024u)

static char* lines[MAXLINES];
static char* load_lines[MAXLINES];
static int numlines = 0;
static char current_file[256] = "";
static struct {
    int kind;       /* 1=append, 2=delete, 3=replace */
    int line;
    char* saved;
} undo;

static void discard_undo(void) {
    if (undo.kind == 2 || undo.kind == 3) free(undo.saved);
    undo.kind = 0;
    undo.saved = NULL;
}

static int contains_text(const char* line, const char* text) {
    size_t n = strlen(text);
    if (!n) return 1;
    for (const char* p = line; *p; p++)
        if (strncmp(p, text, n) == 0) return 1;
    return 0;
}

void print_help(void) {
    printf("Simple Editor Commands:\n");
    printf("  l              - List lines\n");
    printf("  n <text>       - New line with text\n");
    printf("  d <line>       - Delete line\n");
    printf("  e <line> <txt> - Edit line\n");
    printf("  f <text>       - Find text and print matching line numbers\n");
    printf("  u              - Undo the last insert, delete, or edit\n");
    printf("  s <file>       - Save to file\n");
    printf("  o <file>       - Open file\n");
    printf("  c              - Clear all\n");
    printf("  q              - Quit\n");
    printf("  h              - Help\n");
}

void list_lines(void) {
    if (numlines == 0) {
        printf("(empty)\n");
        return;
    }
    for (int i = 0; i < numlines; i++) {
        printf("%3d: %s\n", i + 1, lines[i]);
    }
}

int save_file(const char* filename) {
    if (!filename || !filename[0]) {
        printf("Error: missing filename\n");
        return 1;
    }
    size_t name_len = strlen(filename);
    if (name_len + sizeof(".editor-tmp.bak") > sizeof(current_file)) {
        printf("Error: filename too long\n");
        return 1;
    }
    char temporary[sizeof(current_file)];
    char backup[sizeof(current_file)];
    memcpy(temporary, filename, name_len);
    memcpy(temporary + name_len, ".editor-tmp", sizeof(".editor-tmp"));
    memcpy(backup, temporary, name_len + sizeof(".editor-tmp") - 1);
    memcpy(backup + name_len + sizeof(".editor-tmp") - 1, ".bak",
           sizeof(".bak"));
    int fd = openat(AT_FDCWD, temporary, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        printf("Error: Cannot create temporary save for %s\n", filename);
        return 1;
    }
    char* buffer = (char*)malloc(IO_BUF_SIZE);
    if (!buffer) {
        printf("Error: out of memory for save buffer\n");
        close(fd);
        unlink(temporary);
        return 1;
    }
    size_t buffered = 0;
    size_t total = 0;
    for (int i = 0; i < numlines; i++) {
        size_t len = strlen(lines[i]);
        if (len + 1 > MAX_FILE_BYTES - total) {
            printf("Error: file exceeds 8 MiB save limit\n");
            free(buffer);
            close(fd);
            unlink(temporary);
            return 1;
        }
        total += len + 1;
        if (buffered + len + 1 > IO_BUF_SIZE) {
            if (buffered > 0 && write(fd, buffer, buffered) != (int)buffered) {
                printf("Error: write failed for %s\n", filename);
                free(buffer);
                close(fd);
                unlink(temporary);
                return 1;
            }
            buffered = 0;
        }
        if (len + 1 <= IO_BUF_SIZE) {
            memcpy(buffer + buffered, lines[i], len);
            buffer[buffered + len] = '\n';
            buffered += len + 1;
        } else {
            if (write(fd, lines[i], len) != (int)len ||
                write(fd, "\n", 1) != 1) {
                printf("Error: write failed for %s\n", filename);
                free(buffer);
                close(fd);
                unlink(temporary);
                return 1;
            }
        }
    }
    if (buffered > 0 && write(fd, buffer, buffered) != (int)buffered) {
        printf("Error: write failed for %s\n", filename);
        free(buffer);
        close(fd);
        unlink(temporary);
        return 1;
    }
    free(buffer);
    if (fsync(fd) != 0) {
        printf("Error: sync failed for %s\n", filename);
        close(fd);
        unlink(temporary);
        return 1;
    }
    if (close(fd) != 0) {
        printf("Error: replace failed for %s; original preserved\n", filename);
        unlink(temporary);
        return 1;
    }
    vfs_stat_t existing;
    if (stat(filename, &existing) == 0) {
        vfs_stat_t stale_backup;
        if (stat(backup, &stale_backup) == 0 ||
            rename(filename, backup) != 0) {
            printf("Error: cannot stage existing %s; original preserved\n",
                   filename);
            unlink(temporary);
            return 1;
        }
        if (rename(temporary, filename) != 0) {
            int restored = rename(backup, filename) == 0;
            unlink(temporary);
            if (restored)
                printf("Error: replace failed for %s; original restored\n",
                       filename);
            else
                printf("Error: replace failed; original remains at %s\n",
                       backup);
            return 1;
        }
        (void)unlink(backup);
    } else if (rename(temporary, filename) != 0) {
        printf("Error: replace failed for %s; original preserved\n", filename);
        unlink(temporary);
        return 1;
    }
    strlcpy(current_file, filename, sizeof(current_file));
    printf("Saved %d lines (%u bytes) to %s\n", numlines,
           (unsigned)total, filename);
    return 0;
}

static void free_loaded_lines(int count) {
    for (int j = 0; j < count; j++) {
        free(load_lines[j]);
        load_lines[j] = NULL;
    }
}

int open_file(const char* filename) {
    int fd = open(filename);
    if (fd < 0) {
        printf("Error: Cannot open %s\n", filename);
        return 1;
    }
    char* io_buffer = (char*)malloc(IO_BUF_SIZE);
    if (!io_buffer) {
        printf("Error: out of memory for read buffer\n");
        close(fd);
        return 1;
    }
    int loaded_count = 0;
    char line[MAXLINE];
    int n;
    size_t used = 0;
    size_t total = 0;
    while ((n = read(fd, io_buffer, IO_BUF_SIZE)) > 0) {
        if ((size_t)n > MAX_FILE_BYTES - total) {
            printf("Error: file exceeds editor 8 MiB limit\n");
            close(fd);
            free(io_buffer);
            free_loaded_lines(loaded_count);
            return 1;
        }
        total += (size_t)n;
        for (int i = 0; i < n; i++) {
            if (io_buffer[i] == '\n') {
                if (loaded_count == MAXLINES) {
                    printf("Error: file exceeds editor line limit\n");
                    close(fd);
                    free(io_buffer);
                    free_loaded_lines(loaded_count);
                    return 1;
                }
                line[used] = '\0';
                load_lines[loaded_count] = malloc(used + 1);
                if (!load_lines[loaded_count]) {
                    close(fd);
                    free(io_buffer);
                    free_loaded_lines(loaded_count);
                    return 1;
                }
                strlcpy(load_lines[loaded_count], line, used + 1);
                loaded_count++;
                used = 0;
            } else if (used < MAXLINE - 1 && loaded_count < MAXLINES) {
                line[used++] = io_buffer[i];
            } else {
                printf("Error: line exceeds editor limit\n");
                close(fd);
                free(io_buffer);
                free_loaded_lines(loaded_count);
                return 1;
            }
        }
    }
    free(io_buffer);
    if (n < 0) {
        printf("Error: read failed for %s\n", filename);
        close(fd);
        free_loaded_lines(loaded_count);
        return 1;
    }
    close(fd);
    if (used != 0) {
        if (loaded_count == MAXLINES) {
            free_loaded_lines(loaded_count);
            return 1;
        }
        line[used] = '\0';
        load_lines[loaded_count] = malloc(used + 1);
        if (!load_lines[loaded_count]) {
            free_loaded_lines(loaded_count);
            return 1;
        }
        strlcpy(load_lines[loaded_count], line, used + 1);
        loaded_count++;
    }
    discard_undo();
    for (int i = 0; i < numlines; i++) free(lines[i]);
    numlines = 0;
    for (int i = 0; i < loaded_count; i++) {
        lines[i] = load_lines[i];
        numlines++;
    }
    strlcpy(current_file, filename, sizeof(current_file));
    printf("Loaded %d lines from %s\n", numlines, filename);
    return 0;
}

int main(int argc, char* argv[]) {
    printf("NovaT Editor v1.0\n");

    if (argc > 1) {
        if (open_file(argv[1]) != 0) {
            printf("Starting with empty file\n");
        }
    }

    char input[MAXLINE];
    while (1) {
        printf("> ");
        int n = read(0, input, MAXLINE - 1);
        if (n <= 0) break;
        input[n] = '\0';
        /* Remove trailing newline */
        int len = strlen(input);
        if (len > 0 && input[len - 1] == '\n') {
            input[len - 1] = '\0';
            len--;
        }
        if (len == 0) continue;

        char cmd = input[0];
        char* args = input + 2;

        switch (cmd) {
            case 'l':
                list_lines();
                break;
            case 'n': {
                if (numlines >= MAXLINES) {
                    printf("Editor full\n");
                } else {
                    char* added = (char*)malloc(strlen(args) + 1);
                    if (added) {
                        discard_undo();
                        strlcpy(added, args, strlen(args) + 1);
                        lines[numlines] = added;
                        undo.kind = 1;
                        undo.line = numlines;
                        undo.saved = NULL;
                        printf("Line %d added\n", ++numlines);
                    } else printf("Error: out of memory\n");
                }
                break;
            }
            case 'd': {
                int line_num = atoi(args) - 1;
                if (line_num < 0 || line_num >= numlines) {
                    printf("Invalid line\n");
                } else {
                    discard_undo();
                    undo.kind = 2;
                    undo.line = line_num;
                    undo.saved = lines[line_num];
                    for (int i = line_num; i < numlines - 1; i++) {
                        lines[i] = lines[i + 1];
                    }
                    numlines--;
                    printf("Line deleted\n");
                }
                break;
            }
            case 'e': {
                int line_num = atoi(args) - 1;
                char* text = strchr(args, ' ');
                if (!text) {
                    printf("Usage: e <line> <text>\n");
                } else {
                    text++;
                    if (line_num < 0 || line_num >= numlines) {
                        printf("Invalid line\n");
                    } else {
                        char* replacement = (char*)malloc(strlen(text) + 1);
                        if (!replacement) {
                            printf("Error: out of memory\n");
                            break;
                        }
                        discard_undo();
                        strlcpy(replacement, text, strlen(text) + 1);
                        undo.kind = 3;
                        undo.line = line_num;
                        undo.saved = lines[line_num];
                        lines[line_num] = replacement;
                            printf("Line %d updated\n", line_num + 1);
                    }
                }
                break;
            }
            case 'f': {
                if (!args[0]) {
                    printf("Usage: f <text>\n");
                    break;
                }
                int found = 0;
                for (int i = 0; i < numlines; i++) {
                    if (contains_text(lines[i], args)) {
                        printf("%d: %s\n", i + 1, lines[i]);
                        found++;
                    }
                }
                if (!found) printf("No matches\n");
                else printf("%d match(es)\n", found);
                break;
            }
            case 'u':
                if (!undo.kind) {
                    printf("Nothing to undo\n");
                } else if (undo.kind == 1) {
                    free(lines[undo.line]);
                    for (int i = undo.line; i < numlines - 1; i++)
                        lines[i] = lines[i + 1];
                    numlines--;
                    undo.kind = 0;
                    printf("Undo: inserted line removed\n");
                } else if (undo.kind == 2) {
                    for (int i = numlines; i > undo.line; i--)
                        lines[i] = lines[i - 1];
                    lines[undo.line] = undo.saved;
                    numlines++;
                    undo.kind = 0;
                    undo.saved = NULL;
                    printf("Undo: deleted line restored\n");
                } else {
                    free(lines[undo.line]);
                    lines[undo.line] = undo.saved;
                    undo.kind = 0;
                    undo.saved = NULL;
                    printf("Undo: previous line restored\n");
                }
                break;
            case 's':
                save_file(args);
                break;
            case 'o':
                open_file(args);
                break;
            case 'c':
                discard_undo();
                for (int i = 0; i < numlines; i++) free(lines[i]);
                numlines = 0;
                printf("Cleared\n");
                break;
            case 'h':
                print_help();
                break;
            case 'q':
                printf("Goodbye\n");
                discard_undo();
                for (int i = 0; i < numlines; i++) free(lines[i]);
                return 0;
            default:
                printf("Unknown command: %c\n", cmd);
        }
    }
    return 0;
}
