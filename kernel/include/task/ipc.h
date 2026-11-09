#ifndef _IPC_H
#define _IPC_H

#include <stdint.h>

#define IPC_QUEUE_CAP 16

typedef struct ipc_queue {
    uint64_t buffer[IPC_QUEUE_CAP];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
} ipc_queue_t;

void ipc_queue_init(ipc_queue_t* q);
int ipc_send(ipc_queue_t* q, uint64_t msg);      /* returns 0 on success, -1 if full */
int ipc_recv(ipc_queue_t* q, uint64_t* out_msg); /* returns 0 on success, -1 if empty */
int ipc_try_peek(ipc_queue_t* q, uint64_t* out_msg); /* non-destructive peek */

#endif
