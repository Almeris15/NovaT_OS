#ifndef _IPC_ENDPOINT_H
#define _IPC_ENDPOINT_H

#include <stdint.h>
#include <capability/capability.h>

typedef struct endpoint endpoint_t;
typedef struct ipc_queue ipc_queue_t;

struct endpoint {
    uint64_t id;
    uint32_t rights;
    task_t* owner;
    ipc_queue_t recv_queue;
    task_t* wait_queue;
    endpoint_t* next;
};

/* Endpoint management */
endpoint_t* endpoint_alloc(uint32_t rights);
void endpoint_free(endpoint_t* ep);
endpoint_t* endpoint_find(uint64_t id);

/* Endpoint operations */
int endpoint_send(endpoint_t* ep, const ipc_message_t* msg);
int endpoint_recv(endpoint_t* ep, ipc_message_t* msg);
void endpoint_wait(endpoint_t* ep);
int endpoint_notify(endpoint_t* ep, uint32_t badge);

#endif