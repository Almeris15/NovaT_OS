#ifndef _SYSCALL_H
#define _SYSCALL_H

#include <stdint.h>

/* System call numbers */
#define SYS_EXIT   0
#define SYS_WRITE  1
#define SYS_READ   2
#define SYS_GETPID 3
#define SYS_YIELD  4
#define SYS_OPEN   5
#define SYS_CLOSE  6
#define SYS_STAT   7
#define SYS_UNLINK 8
#define SYS_EXEC   9
#define SYS_FORK   10
#define SYS_WAIT   11
#define SYS_KILL   12
#define SYS_SIGNAL 13
#define SYS_PIPE   14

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
int sys_open(const char* path);
int sys_close(int fd);
int sys_stat(const char* path, void* user_stat /* vfs_stat_t */);
int sys_unlink(const char* path);
int sys_exec(const char* path);
int sys_exec_with_args(const char* path, int argc, const char** argv);
int sys_fork(void);
int sys_wait(int* status_out);
int sys_kill(uint32_t pid, int signum);
int sys_signal(int signum, void* handler);
int sys_pipe(int* fds);

#endif
