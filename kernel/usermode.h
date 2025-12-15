#ifndef _USERMODE_H
#define _USERMODE_H

#include <stdint.h>

/* Enter user mode and execute function */
void enter_usermode(void (*func)(void), uint64_t user_stack);

/* Helper to create user mode task */
void task_make_usermode(void* task);

#endif
