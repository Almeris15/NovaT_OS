/* User-mode hello program - prints via sys_write, then yields to the scheduler. */
__attribute__((used)) void _start(void) {
    const char msg[] = "Hello from user mode!\n";
    __asm__ __volatile__(
        "mov $1, %%rax\n"      /* syscall number: sys_write */
        "mov $1, %%rdi\n"      /* fd: stdout */
        "mov %0, %%rsi\n"      /* buf */
        "mov %1, %%rdx\n"      /* count, excluding the terminating NUL */
        "syscall\n"
        "mov $0, %%rax\n"      /* syscall number: sys_exit */
        "xor %%rdi, %%rdi\n"   /* exit status */
        "syscall\n"
        :
        : "r"(msg), "i"(sizeof(msg) - 1)
        : "rax", "rdi", "rsi", "rdx", "memory"
    );
    /* Keep the task contained if sys_exit unexpectedly returns. */
    for (;;) __asm__ __volatile__("1: jmp 1b");
}
