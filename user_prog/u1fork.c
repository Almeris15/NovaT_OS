/* U1 fork + file-backed MAP_SHARED interaction test.
 *
 * Covers three properties the single-process shmtest cannot reach:
 *   - a child inherits the shared alias and its write is visible to the parent
 *     (MAP_SHARED stays shared across fork, it must not become private),
 *   - the child exiting without munmap must release its reference instead of
 *     leaking the registry slot (70 distinct offsets > the 64-slot table),
 *   - the last reference to a writable mapping flushes the page to the file.
 * Runs without libc; only the syscall ABI is used. */

#define SYS_EXIT   0
#define SYS_WRITE  1
#define SYS_READ   2
#define SYS_CLOSE  6
#define SYS_FORK   11
#define SYS_WAIT   12
#define SYS_MMAP   16
#define SYS_MUNMAP 17
#define SYS_OPENAT 36

#define AT_FDCWD   (-100)
#define O_RDONLY   0
#define O_RDWR     2
#define O_CREAT    0x40
#define PROT_READ  1
#define PROT_WRITE 2
#define MAP_SHARED 1

#define LEAK_ITERATIONS 70

static unsigned char page[4096];

static long call2(long number, long a1, long a2) {
    long result;
    __asm__ __volatile__("syscall"
                         : "=a"(result)
                         : "a"(number), "D"(a1), "S"(a2)
                         : "rcx", "r11", "memory");
    return result;
}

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

static long open_file(const char* path, long flags, long mode) {
    return call4(SYS_OPENAT, AT_FDCWD, (long)path, flags, mode);
}

static void wait_one_child(void) {
    /* sys_wait() may block and return 0 without reaping; loop until a child
     * was actually collected so each loop iteration releases exactly one
     * child address space. NULL status is supported. */
    long pid;
    do {
        pid = call2(SYS_WAIT, 0, 0);
    } while (pid == 0);
}

__attribute__((noreturn)) void _start(void) {
    static const char path[] = "/mem/u1fork";
    static const char pass[] = "[U1] fork + MAP_SHARED PASS\n";

    for (unsigned long i = 0; i < sizeof(page); i++) page[i] = 'A';

    /* Seed a one-page file with 'A'. */
    long fd = open_file(path, O_RDWR | O_CREAT, 0644);
    if (fd < 0) fail("[U1] fork-shm create FAIL\n");
    if (call3(SYS_WRITE, fd, (long)page, sizeof(page)) != (long)sizeof(page))
        fail("[U1] fork-shm initialize FAIL\n");
    call3(SYS_CLOSE, fd, 0, 0);

    fd = open_file(path, O_RDWR, 0);
    if (fd < 0) fail("[U1] fork-shm open FAIL\n");

    long mapping = call6(SYS_MMAP, 0, 4096, PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, 0);
    if (mapping < 0) fail("[U1] fork-shm mmap FAIL\n");
    unsigned char* shared = (unsigned char*)mapping;
    if (shared[0] != 'A') fail("[U1] fork-shm initial contents FAIL\n");

    long pid = call2(SYS_FORK, 0, 0);
    if (pid == 0) {
        /* Child: the alias is inherited and stays shared. */
        if (shared[0] != 'A') fail("[U1] fork-shm child view FAIL\n");
        shared[0] = 'B';
        call3(SYS_EXIT, 0, 0, 0);
        for (;;) __asm__ __volatile__("hlt");
    }
    if (pid < 0) fail("[U1] fork-shm fork FAIL\n");
    wait_one_child();
    if (shared[0] != 'B') fail("[U1] fork-shm child write not visible FAIL\n");

    if (call3(SYS_MUNMAP, mapping, 4096, 0) != 0)
        fail("[U1] fork-shm munmap FAIL\n");

    /* The last reference was dropped: the page must be flushed to the file. */
    fd = open_file(path, O_RDONLY, 0);
    if (fd < 0) fail("[U1] fork-shm reopen FAIL\n");
    if (call3(SYS_READ, fd, (long)page, sizeof(page)) != (long)sizeof(page))
        fail("[U1] fork-shm read FAIL\n");
    call3(SYS_CLOSE, fd, 0, 0);
    if (page[0] != 'B') fail("[U1] fork-shm flush FAIL\n");

    /* A child that exits without munmap must release its shared reference.
     * 70 distinct offsets exceed the 64-entry registry, so a leak shows up as
     * a failing mmap here. */
    fd = open_file(path, O_RDONLY, 0);
    if (fd < 0) fail("[U1] fork-shm leak open FAIL\n");
    for (int i = 0; i < LEAK_ITERATIONS; i++) {
        long child = call2(SYS_FORK, 0, 0);
        if (child == 0) {
            long alias = call6(SYS_MMAP, 0, 4096, PROT_READ, MAP_SHARED, fd,
                               (long)(i + 1) * 4096);
            if (alias < 0) fail("[U1] fork-shm child mmap FAIL\n");
            /* Deliberately no munmap: exit must release the reference. */
            call3(SYS_EXIT, 0, 0, 0);
            for (;;) __asm__ __volatile__("hlt");
        }
        if (child < 0) fail("[U1] fork-shm leak fork FAIL\n");
        wait_one_child();
    }
    call3(SYS_CLOSE, fd, 0, 0);

    done(pass);
}
