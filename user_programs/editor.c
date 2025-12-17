/* editor.c - Simple text editor for NovaT OS */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    FILE* f = fopen(filename, "w");
    if (!f) {
        printf("Error: Cannot create %s\n", filename);
        return 1;
    }
    
    for (int i = 0; i < numlines; i++) {
        fprintf(f, "%s\n", lines[i]);
    }
    fclose(f);
    strcpy(current_file, filename);
    printf("Saved %d lines to %s\n", numlines, filename);
    return 0;
}

int open_file(const char* filename) {
    FILE* f = fopen(filename, "r");
    if (!f) {
        printf("Error: Cannot open %s\n", filename);
        return 1;
    }
    
    /* Clear existing lines */
    for (int i = 0; i < numlines; i++) {
        free(lines[i]);
    }
    numlines = 0;
    
    char buf[MAXLINE];
    while (fgets(buf, sizeof(buf), f) && numlines < MAXLINES) {
        /* Remove trailing newline */
        int len = strlen(buf);
        if (len > 0 && buf[len - 1] == '\n') {
            buf[len - 1] = '\0';
        }
        
        lines[numlines] = (char*)malloc(strlen(buf) + 1);
        if (!lines[numlines]) {
            printf("Out of memory\n");
            fclose(f);
            return 1;
        }
        strcpy(lines[numlines], buf);
        numlines++;
    }
    
    fclose(f);
    strcpy(current_file, filename);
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
        if (!fgets(input, sizeof(input), stdin)) break;
        
        /* Remove trailing newline */
        int len = strlen(input);
        if (len > 0 && input[len - 1] == '\n') {
            input[len - 1] = '\0';
        }
        
        if (strlen(input) == 0) continue;
        
        char cmd = input[0];
        char* args = input + 2;
        
        switch (cmd) {
            case 'l':
                list_lines();
                break;
            
            case 'n':
                if (numlines >= MAXLINES) {
                    printf("Editor full\n");
                } else {
                    lines[numlines] = (char*)malloc(strlen(args) + 1);
                    if (lines[numlines]) {
                        strcpy(lines[numlines], args);
                        printf("Line %d added\n", ++numlines);
                    }
                }
                break;
            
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
                            strcpy(lines[line_num], text);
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
