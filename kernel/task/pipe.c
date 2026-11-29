#include <task/pipe.h>
#include <mm/heap.h>
#include <drivers/serial.h>
#include <lib/string.h>

pipe_t pipes[PIPE_MAX_PIPES];
static int pipes_used = 0;

int pipe_create(int* write_fd) {
    if (!write_fd) return -1;
    if (pipes_used >= PIPE_MAX_PIPES) return -1;
    
    pipe_t* p = &pipes[pipes_used];
    memset(p, 0, sizeof(*p));
    p->readers = 1;
    p->writers = 1;
    
    int pipe_id = pipes_used++;
    
    /* Encode pipe ID + end type in file descriptor */
    /* Read end: (pipe_id << 1) | 0 */
    /* Write end: (pipe_id << 1) | 1 */
    int read_fd = PIPE_FD_BASE + (pipe_id << 1);
    *write_fd = read_fd | 1;
    
    serial_printf("[pipe] Created pipe %d: read_fd=%d, write_fd=%d\n", pipe_id, read_fd, *write_fd);
    return read_fd;
}

int pipe_fd_id(int fd) {
    if (fd < PIPE_FD_BASE) return -1;
    int pipe_id = (fd - PIPE_FD_BASE) >> 1;
    return pipe_id < pipes_used ? pipe_id : -1;
}

int pipe_fd_is_write(int fd) {
    return pipe_fd_id(fd) >= 0 && ((fd - PIPE_FD_BASE) & 1);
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
    if (pipe->writers == 0 || pipe->readers == 0) return -1; /* EPIPE */
    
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
        if (pipe->writers > 0) pipe->writers--;
    } else {
        if (pipe->readers > 0) pipe->readers--;
    }
    if (pipe->readers == 0 && pipe->writers == 0) {
        pipe->closed = 1;
    }
}
