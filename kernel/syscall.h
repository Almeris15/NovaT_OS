#ifndef _SYSCALL_H
#define _SYSCALL_H

#include <stdint.h>

/* System call numbers */
#define SYS_EXIT   0
#define SYS_WRITE  1
#define SYS_READ   2
#define SYS_GETPID 3
#define SYS_YIELD  4

/* Initialize syscall mechanism */
void syscall_init(void);

/* Syscall handler (called from assembly) */
uint64_t syscall_handler(uint64_t syscall_num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5);

/* Individual syscall implementations */
void sys_exit(int code);
int sys_write(int fd, const char* buf, int count);
int sys_read(int fd, char* buf, int count);
uint32_t sys_getpid(void);
void sys_yield(void);

#endif
