/* fileutil.c - File utilities for NovaT OS */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXLINE 1024

void print_usage(const char* prog) {
    printf("Usage: %s <command> [args]\n", prog);
    printf("  Commands:\n");
    printf("    size <file>      - Show file size\n");
    printf("    copy <src> <dst> - Copy file\n");
    printf("    dump <file>      - Hex dump file\n");
    printf("    type <file>      - Display file contents\n");
}

int cmd_size(const char* filename) {
    FILE* f = fopen(filename, "r");
    if (!f) {
        printf("Error: Cannot open %s\n", filename);
        return 1;
    }
    
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fclose(f);
    
    printf("%s: %ld bytes\n", filename, size);
    return 0;
}

int cmd_type(const char* filename) {
    FILE* f = fopen(filename, "r");
    if (!f) {
        printf("Error: Cannot open %s\n", filename);
        return 1;
    }
    
    char buf[MAXLINE];
    while (fgets(buf, sizeof(buf), f)) {
        printf("%s", buf);
    }
    fclose(f);
    printf("\n");
    return 0;
}

int cmd_copy(const char* src, const char* dst) {
    FILE* in = fopen(src, "r");
    if (!in) {
        printf("Error: Cannot open source %s\n", src);
        return 1;
    }
    
    FILE* out = fopen(dst, "w");
    if (!out) {
        printf("Error: Cannot open destination %s\n", dst);
        fclose(in);
        return 1;
    }
    
    char buf[MAXLINE];
    int bytes = 0;
    int total = 0;
    while ((bytes = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, bytes, out) != bytes) {
            printf("Error: Write failed\n");
            fclose(in);
            fclose(out);
            return 1;
        }
        total += bytes;
    }
    
    fclose(in);
    fclose(out);
    printf("Copied %d bytes from %s to %s\n", total, src, dst);
    return 0;
}

int cmd_dump(const char* filename) {
    FILE* f = fopen(filename, "r");
    if (!f) {
        printf("Error: Cannot open %s\n", filename);
        return 1;
    }
    
    unsigned char buf[16];
    int bytes = 0;
    int offset = 0;
    
    while ((bytes = fread(buf, 1, 16, f)) > 0) {
        printf("%04x: ", offset);
        
        /* Hex bytes */
        for (int i = 0; i < 16; i++) {
            if (i < bytes) {
                printf("%02x ", buf[i]);
            } else {
                printf("   ");
            }
            if (i == 7) printf(" ");
        }
        
        /* ASCII representation */
        printf(" |");
        for (int i = 0; i < bytes; i++) {
            unsigned char c = buf[i];
            printf("%c", (c >= 32 && c < 127) ? c : '.');
        }
        printf("|\n");
        
        offset += bytes;
    }
    
    fclose(f);
    return 0;
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 1;
    }
    
    const char* cmd = argv[1];
    
    if (strcmp(cmd, "size") == 0) {
        if (argc < 3) {
            printf("Usage: fileutil size <file>\n");
            return 1;
        }
        return cmd_size(argv[2]);
    }
    
    if (strcmp(cmd, "type") == 0) {
        if (argc < 3) {
            printf("Usage: fileutil type <file>\n");
            return 1;
        }
        return cmd_type(argv[2]);
    }
    
    if (strcmp(cmd, "copy") == 0) {
        if (argc < 4) {
            printf("Usage: fileutil copy <src> <dst>\n");
            return 1;
        }
        return cmd_copy(argv[2], argv[3]);
    }
    
    if (strcmp(cmd, "dump") == 0) {
        if (argc < 3) {
            printf("Usage: fileutil dump <file>\n");
            return 1;
        }
        return cmd_dump(argv[2]);
    }
    
    printf("Unknown command: %s\n", cmd);
    print_usage(argv[0]);
    return 1;
}
