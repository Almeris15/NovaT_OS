/* editor.c - Simple text editor for NovaT OS */

#include "libc/libc.h"

#define MAXLINES 256
#define MAXLINE  1024

static char* lines[MAXLINES];
static int numlines = 0;
static char current_file[256] = "";

void print_help(void) {
    printf("Simple Editor Commands:\n");
    printf("  l              - List lines\n");
    printf("  n <text>       - New line with text\n");
    printf("  d <line>       - Delete line\n");
    printf("  e <line> <txt> - Edit line\n");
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
    int fd = openat(AT_FDCWD, filename, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        printf("Error: Cannot create %s\n", filename);
        return 1;
    }
    for (int i = 0; i < numlines; i++) {
        size_t len = strlen(lines[i]);
        if (write(fd, lines[i], len) != (int)len ||
            write(fd, "\n", 1) != 1) {
            printf("Error: write failed for %s\n", filename);
            close(fd);
            return 1;
        }
    }
    if (fsync(fd) != 0) {
        printf("Error: sync failed for %s\n", filename);
        close(fd);
        return 1;
    }
    close(fd);
    strlcpy(current_file, filename, sizeof(current_file));
    printf("Saved %d lines to %s\n", numlines, filename);
    return 0;
}

int open_file(const char* filename) {
    int fd = open(filename);
    if (fd < 0) {
        printf("Error: Cannot open %s\n", filename);
        return 1;
    }
    char* loaded[MAXLINES];
    int loaded_count = 0;
    char line[MAXLINE];
    int n;
    size_t used = 0;
    char buf[256];
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                if (loaded_count == MAXLINES) {
                    printf("Error: file exceeds editor line limit\n");
                    close(fd);
                    for (int j = 0; j < loaded_count; j++) free(loaded[j]);
                    return 1;
                }
                line[used] = '\0';
                loaded[loaded_count] = malloc(used + 1);
                if (!loaded[loaded_count]) {
                    close(fd);
                    for (int j = 0; j < loaded_count; j++) free(loaded[j]);
                    return 1;
                }
                strlcpy(loaded[loaded_count], line, used + 1);
                loaded_count++;
                used = 0;
            } else if (used < MAXLINE - 1 && loaded_count < MAXLINES) {
                line[used++] = buf[i];
            } else {
                printf("Error: line exceeds editor limit\n");
                close(fd);
                for (int j = 0; j < loaded_count; j++) free(loaded[j]);
                return 1;
            }
        }
    }
    close(fd);
    if (used != 0) {
        if (loaded_count == MAXLINES) {
            for (int j = 0; j < loaded_count; j++) free(loaded[j]);
            return 1;
        }
        line[used] = '\0';
        loaded[loaded_count] = malloc(used + 1);
        if (!loaded[loaded_count]) {
            for (int j = 0; j < loaded_count; j++) free(loaded[j]);
            return 1;
        }
        strlcpy(loaded[loaded_count], line, used + 1);
        loaded_count++;
    }
    for (int i = 0; i < numlines; i++) free(lines[i]);
    numlines = 0;
    for (int i = 0; i < loaded_count; i++) {
        lines[i] = loaded[i];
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
                    lines[numlines] = (char*)malloc(strlen(args) + 1);
                    if (lines[numlines]) {
                        strlcpy(lines[numlines], args, strlen(args) + 1);
                        printf("Line %d added\n", ++numlines);
                    }
                }
                break;
            }
            case 'd': {
                int line_num = atoi(args) - 1;
                if (line_num < 0 || line_num >= numlines) {
                    printf("Invalid line\n");
                } else {
                    free(lines[line_num]);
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
                        free(lines[line_num]);
                        lines[line_num] = (char*)malloc(strlen(text) + 1);
                        if (lines[line_num]) {
                            strlcpy(lines[line_num], text, strlen(text) + 1);
                            printf("Line %d updated\n", line_num + 1);
                        }
                    }
                }
                break;
            }
            case 's':
                save_file(args);
                break;
            case 'o':
                open_file(args);
                break;
            case 'c':
                for (int i = 0; i < numlines; i++) free(lines[i]);
                numlines = 0;
                printf("Cleared\n");
                break;
            case 'h':
                print_help();
                break;
            case 'q':
                printf("Goodbye\n");
                for (int i = 0; i < numlines; i++) free(lines[i]);
                return 0;
            default:
                printf("Unknown command: %c\n", cmd);
        }
    }
    return 0;
}
