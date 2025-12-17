#include "pipe.h"
#include "heap.h"
#include "serial.h"
#include "string.h"

#define MAX_PIPES 64
static pipe_t pipes[MAX_PIPES];
static int pipes_used = 0;

int pipe_create(int* write_fd) {
    if (!write_fd) return -1;
    if (pipes_used >= MAX_PIPES) return -1;
    
    pipe_t* p = &pipes[pipes_used];
    memset(p, 0, sizeof(*p));
    p->readers = 1;
    p->writers = 1;
    
    int pipe_id = pipes_used++;
    
    /* Encode pipe ID + end type in file descriptor */
    /* Read end: (pipe_id << 1) | 0 */
    /* Write end: (pipe_id << 1) | 1 */
    int read_fd = (pipe_id << 1) | 0;
    *write_fd = (pipe_id << 1) | 1;
    
    serial_printf("[pipe] Created pipe %d: read_fd=%d, write_fd=%d\n", pipe_id, read_fd, *write_fd);
    return read_fd;
}

static pipe_t* get_pipe(int fd) {
    int pipe_id = fd >> 1;
    if (pipe_id < 0 || pipe_id >= pipes_used) return NULL;
    return &pipes[pipe_id];
}

int pipe_read(pipe_t* pipe, void* buffer, uint32_t size) {
    if (!pipe || !buffer || size == 0) return -1;
    if (pipe->closed && pipe->read_pos == pipe->write_pos) return 0; /* EOF */
    
    uint8_t* buf = (uint8_t*)buffer;
    uint32_t bytes_read = 0;
    
    while (bytes_read < size && pipe->read_pos != pipe->write_pos) {
        buf[bytes_read++] = pipe->buffer[pipe->read_pos];
        pipe->read_pos = (pipe->read_pos + 1) % PIPE_BUFFER_SIZE;
    }
    
    return (int)bytes_read;
}

int pipe_write(pipe_t* pipe, const void* buffer, uint32_t size) {
    if (!pipe || !buffer || size == 0) return 0;
    if (pipe->writers == 0) return -1; /* EPIPE: no writers */
    
    const uint8_t* buf = (const uint8_t*)buffer;
    uint32_t bytes_written = 0;
    
    while (bytes_written < size) {
        uint32_t next_write = (pipe->write_pos + 1) % PIPE_BUFFER_SIZE;
        if (next_write == pipe->read_pos) {
            /* Buffer full */
            if (bytes_written > 0) break;
            return -1; /* EAGAIN or block */
        }
        pipe->buffer[pipe->write_pos] = buf[bytes_written++];
        pipe->write_pos = next_write;
    }
    
    return (int)bytes_written;
}

void pipe_close_end(pipe_t* pipe, int is_write_end) {
    if (!pipe) return;
    if (is_write_end) {
        pipe->writers--;
    } else {
        pipe->readers--;
    }
    if (pipe->readers == 0 && pipe->writers == 0) {
        pipe->closed = 1;
    }
}

/* Helper: check if fd is a pipe */
int is_pipe_fd(int fd) {
    return (fd & 0x80000000) == 0 && (fd >> 1) < pipes_used;
}
