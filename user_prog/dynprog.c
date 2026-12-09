/* U1 dynamic executable: PT_INTERP=/bin/ld.so and DT_NEEDED=libtest.so.
 * Symbol resolution and JUMP_SLOT/GLOB_DAT/RELATIVE relocation are performed
 * by the user-space interpreter; the kernel maps both images. */

#define SYS_EXIT  0
#define SYS_WRITE 1

extern int libtest_value(void);
extern int libtest_add(int a, int b);

static long call3(long number, long a1, long a2, long a3) {
    long result;
    __asm__ __volatile__("syscall"
                         : "=a"(result)
                         : "a"(number), "D"(a1), "S"(a2), "d"(a3)
                         : "rcx", "r11", "memory");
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

__attribute__((noreturn)) void _start(void) {
    static const char pass[] = "[U1] DT_NEEDED via ld.so PASS\n";

    if (libtest_value() != 42)
        fail("[U1] DT_NEEDED symbol value FAIL\n");
    if (libtest_add(20, 22) != 42)
        fail("[U1] DT_NEEDED call FAIL\n");

    call3(SYS_WRITE, 1, (long)pass, (long)text_len(pass));
    call3(SYS_EXIT, 0, 0, 0);
    for (;;) __asm__ __volatile__("hlt");
}
