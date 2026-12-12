/* U1 dlopen/dlsym/dlclose test. Runs without a PT_INTERP: the kernel maps a
 * shared object, applies its relocations, and exposes it through the syscall
 * registry. The program does not need libc. */

#define SYS_EXIT    0
#define SYS_WRITE   1
#define SYS_DLOPEN  24
#define SYS_DLSYM   25
#define SYS_DLCLOSE 26
#define SYS_EXEC     9

#define RTLD_NOW 2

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

__attribute__((noreturn)) void _start(void) {
    static const char pass[] = "[U1] dlopen/dlsym/dlclose PASS\n";

    long handle = call2(SYS_DLOPEN, (long)"/bin/libtest.so", RTLD_NOW);
    if (handle <= 0) fail("[U1] dlopen FAIL\n");

    long value_sym = call2(SYS_DLSYM, handle, (long)"libtest_value");
    if (value_sym == 0) fail("[U1] dlsym libtest_value FAIL\n");
    int (*value_fn)(void) = (int (*)(void))value_sym;
    if (value_fn() != 42) fail("[U1] dlsym value call FAIL\n");

    long add_sym = call2(SYS_DLSYM, handle, (long)"libtest_add");
    if (add_sym == 0) fail("[U1] dlsym libtest_add FAIL\n");
    int (*add_fn)(int, int) = (int (*)(int, int))add_sym;
    if (add_fn(40, 2) != 42) fail("[U1] dlsym add call FAIL\n");

    /* A rejected exec must preserve the current image's dynamic objects. */
    if (call2(SYS_EXEC, (long)"/bin/no-such-image", 0) == 0)
        fail("[U1] rejected exec unexpectedly succeeded\n");
    value_sym = call2(SYS_DLSYM, handle, (long)"libtest_value");
    if (!value_sym || ((int (*)(void))value_sym)() != 42)
        fail("[U1] rejected exec discarded live object\n");

    if (call2(SYS_DLCLOSE, handle, 0) != 0)
        fail("[U1] dlclose FAIL\n");

    /* dlclose on a parent object must release its DT_NEEDED reference. */
    long dep_handle = call2(SYS_DLOPEN, (long)"/bin/libdep.so", RTLD_NOW);
    if (dep_handle <= 0) fail("[U1] dependent dlopen FAIL\n");
    long dep_sym = call2(SYS_DLSYM, dep_handle, (long)"libdep_value");
    if (!dep_sym || ((int (*)(void))dep_sym)() != 42)
        fail("[U1] dependent dlsym/call FAIL\n");
    if (call2(SYS_DLCLOSE, dep_handle, 0) != 0)
        fail("[U1] dependent dlclose FAIL\n");

    done(pass);
}
