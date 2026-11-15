#ifndef _PIPE_H
#define _PIPE_H

#include <stdint.h>
#include <stddef.h>

/* Pipe implementation: ring buffer for inter-process communication */

#define PIPE_BUFFER_SIZE 4096
#define PIPE_MAX_PIPES 64
#define PIPE_FD_BASE 0x10000

typedef struct {
    uint8_t buffer[PIPE_BUFFER_SIZE];
    uint32_t read_pos;   /* Read pointer */
    uint32_t write_pos;  /* Write pointer */
    int readers;         /* Count of open read ends */
    int writers;         /* Count of open write ends */
    int closed;          /* Both ends closed */
} pipe_t;

extern pipe_t pipes[PIPE_MAX_PIPES];

/* Create a new pipe, returns fd for read end, *write_fd gets write end fd */
int pipe_create(int* write_fd);
int pipe_fd_id(int fd);
int pipe_fd_is_write(int fd);

/* Read from pipe (called by vfs_read) */
int pipe_read(pipe_t* pipe, void* buffer, uint32_t size);

/* Write to pipe (called by vfs_write) */
int pipe_write(pipe_t* pipe, const void* buffer, uint32_t size);

/* Close one end of pipe */
void pipe_close_end(pipe_t* pipe, int is_write_end);

#endif
