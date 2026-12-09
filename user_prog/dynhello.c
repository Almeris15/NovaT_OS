/* U1 smoke: a no-libc PIE with a DT_RELA R_X86_64_RELATIVE relocation.
 * The relocation initializes `message` from a link-time address and proves
 * the kernel applies the PIE load bias before entering the image. */
static const char greeting[] = "[U1] dynamic PIE relocation PASS\n";
static const char* volatile message = greeting;

static long call3(long number, long a1, long a2, long a3) {
    long result;
    __asm__ __volatile__("syscall"
                         : "=a"(result)
                         : "a"(number), "D"(a1), "S"(a2), "d"(a3)
                         : "rcx", "r11", "memory");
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

__attribute__((noreturn)) void _start(void) {
    const char* p = message;
    unsigned long n = 0;
    while (p[n]) n++;
    /* Exercise anonymous mmap, mprotect, and munmap alongside ET_DYN
     * relocation. MAP_PRIVATE|MAP_ANONYMOUS, fd=-1, offset=0. */
    void* page = (void*)call6(16, 0, 4096, 3, 0x22, -1, 0);
    if ((long)page < 0 ||
        call3(23, (long)page, 4096, 1) != 0 ||
        call3(23, (long)page, 4096, 3) != 0 ||
        call3(17, (long)page, 4096, 0) != 0) {
        call3(1, 2, (long)"[U1] memory API FAIL\n", 21);
        call3(0, 1, 0, 0);
        for (;;) __asm__ __volatile__("hlt");
    }
    call3(1, 1, (long)p, (long)n);
    call3(0, 0, 0, 0);
    for (;;) __asm__ __volatile__("hlt");
}
