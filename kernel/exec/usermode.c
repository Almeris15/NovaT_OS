#include <exec/usermode.h>
#include <task/task.h>

void enter_usermode(void (*func)(void), uint64_t user_stack) {
    /* Set up user mode registers and stack */
    __asm__ __volatile__(
        "mov $0x23, %%ax\n"      /* User data segment (0x20 | 3) */
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        
        "mov %0, %%rsp\n"         /* Set user stack */
        "pushq $0x23\n"           /* SS (user data segment) */
        "pushq %0\n"              /* RSP */
        "pushfq\n"                /* RFLAGS */
        "pop %%rax\n"
        "or $0x200, %%rax\n"      /* Enable interrupts */
        "push %%rax\n"
        "pushq $0x1B\n"           /* CS (user code segment: 0x18 | 3) */
        "pushq %1\n"              /* RIP */
        "iretq\n"
        : : "r"(user_stack), "r"(func)
    );
}

void task_make_usermode(void* task_ptr) {
    task_t* task = (task_t*)task_ptr;
    if (!task) return;
    
    /* Mark task as user mode */
    task->ring = 3;
}
