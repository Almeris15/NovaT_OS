#include <task/ipc.h>

void ipc_queue_init(ipc_queue_t* q) {
    q->head = 0;
    q->tail = 0;
    q->count = 0;
}

int ipc_send(ipc_queue_t* q, uint64_t msg) {
    if (q->count == IPC_QUEUE_CAP) {
        return -1; /* full */
    }
    q->buffer[q->tail] = msg;
    q->tail = (q->tail + 1) % IPC_QUEUE_CAP;
    q->count++;
    return 0;
}

int ipc_recv(ipc_queue_t* q, uint64_t* out_msg) {
    if (q->count == 0) {
        return -1; /* empty */
    }
    if (out_msg) {
        *out_msg = q->buffer[q->head];
    }
    q->head = (q->head + 1) % IPC_QUEUE_CAP;
    q->count--;
    return 0;
}

int ipc_try_peek(ipc_queue_t* q, uint64_t* out_msg) {
    if (q->count == 0) {
        return -1;
    }
    if (out_msg) {
        *out_msg = q->buffer[q->head];
    }
    return 0;
}
