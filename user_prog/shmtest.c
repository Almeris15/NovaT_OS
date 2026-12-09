/* U1 file-backed MAP_SHARED test. Two mappings of the same /mem file share
 * physical frames; writes are visible through the alias and are flushed to the
 * file by msync and munmap. Does not use libc. */

#define SYS_EXIT   0
#define SYS_WRITE  1
#define SYS_READ   2
#define SYS_CLOSE  6
#define SYS_MMAP   16
#define SYS_MUNMAP 17
#define SYS_OPENAT 36
#define SYS_MSYNC  66

#define AT_FDCWD   (-100)
#define O_RDONLY   0
#define O_RDWR     2
#define O_CREAT    0x40
#define PROT_READ  1
#define PROT_WRITE 2
#define MAP_SHARED 1
#define MS_SYNC    4

static unsigned char file_image[8192];

static long call3(long number, long a1, long a2, long a3) {
    long result;
    __asm__ __volatile__("syscall"
                         : "=a"(result)
                         : "a"(number), "D"(a1), "S"(a2), "d"(a3)
                         : "rcx", "r11", "memory");
    return result;
}

static long call4(long number, long a1, long a2, long a3, long a4) {
    long result;
    __asm__ __volatile__("mov %5, %%r10\n\t"
                         "syscall"
                         : "=a"(result)
                         : "a"(number), "D"(a1), "S"(a2), "d"(a3),
                           "r"(a4)
                         : "rcx", "r11", "r10", "memory");
    return result;
}

static long call6(long number, long a1, long a2, long a3,
                  long a4, long a5, long a6) {
    long result;
    __asm__ __volatile__("mov %5, %%r10\n\t"
                         "mov %6, %%r8\n\t"
                         "mov %7, %%r9\n\t"
                         "syscall"
                         : "=a"(result)
                         : "a"(number), "D"(a1), "S"(a2), "d"(a3),
                           "r"(a4), "r"(a5), "r"(a6)
                         : "rcx", "r11", "r10", "r8", "r9", "memory");
    return result;
}

static unsigned long text_len(const char* text) {
    unsigned long length = 0;
    while (text[length]) length++;
    return length;
}

static __attribute__((noreturn)) void fail(const char* text) {
    call3(SYS_WRITE, 2, (long)text, (long)text_len(text));
    call3(SYS_EXIT, 1, 0, 0);
    for (;;) __asm__ __volatile__("hlt");
}

static __attribute__((noreturn)) void done(const char* text) {
    call3(SYS_WRITE, 1, (long)text, (long)text_len(text));
    call3(SYS_EXIT, 0, 0, 0);
    for (;;) __asm__ __volatile__("hlt");
}

static int bytes_equal(const unsigned char* a, const char* b, unsigned long n) {
    for (unsigned long i = 0; i < n; i++) {
        if (a[i] != (unsigned char)b[i]) return 0;
    }
    return 1;
}

__attribute__((noreturn)) void _start(void) {
    static const char path[] = "/mem/u1shm";
    static const char marker[] = "U1-SHARED";
    static const char pass[] = "[U1] file-backed MAP_SHARED PASS\n";

    long fd = call4(SYS_OPENAT, AT_FDCWD, (long)path, O_RDWR | O_CREAT, 0644);
    if (fd < 0) fail("[U1] shared file create FAIL\n");
    if (call3(SYS_WRITE, fd, (long)file_image, sizeof(file_image)) !=
        (long)sizeof(file_image)) {
        fail("[U1] shared file initialize FAIL\n");
    }
    call3(SYS_CLOSE, fd, 0, 0);

    fd = call4(SYS_OPENAT, AT_FDCWD, (long)path, O_RDWR, 0);
    if (fd < 0) fail("[U1] shared file open FAIL\n");

    long m1 = call6(SYS_MMAP, 0, sizeof(file_image),
                    PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    long m2 = call6(SYS_MMAP, 0, sizeof(file_image),
                    PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m1 < 0 || m2 < 0) fail("[U1] shared mmap FAIL\n");

    unsigned char* p1 = (unsigned char*)m1;
    unsigned char* p2 = (unsigned char*)m2;
    for (unsigned long i = 0; marker[i]; i++) {
        p1[64 + i] = (unsigned char)marker[i];
        p1[4096 + 64 + i] = (unsigned char)marker[i];
    }
    if (!bytes_equal(p2 + 64, marker, text_len(marker)) ||
        !bytes_equal(p2 + 4096 + 64, marker, text_len(marker))) {
        fail("[U1] shared alias visibility FAIL\n");
    }
    if (call3(SYS_MSYNC, m1, sizeof(file_image), MS_SYNC) != 0)
        fail("[U1] msync FAIL\n");
    if (call3(SYS_MUNMAP, m1, sizeof(file_image), 0) != 0 ||
        call3(SYS_MUNMAP, m2, sizeof(file_image), 0) != 0) {
        fail("[U1] shared munmap FAIL\n");
    }
    call3(SYS_CLOSE, fd, 0, 0);

    fd = call4(SYS_OPENAT, AT_FDCWD, (long)path, O_RDONLY, 0);
    if (fd < 0) fail("[U1] shared file reopen FAIL\n");
    if (call3(SYS_READ, fd, (long)file_image, sizeof(file_image)) !=
        (long)sizeof(file_image)) {
        fail("[U1] shared file read FAIL\n");
    }
    call3(SYS_CLOSE, fd, 0, 0);

    if (!bytes_equal(file_image + 64, marker, text_len(marker)) ||
        !bytes_equal(file_image + 4096 + 64, marker, text_len(marker))) {
        fail("[U1] shared flush FAIL\n");
    }

    done(pass);
}
