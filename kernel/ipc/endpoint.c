#include <ipc/endpoint.h>
#include <capability/capability.h>
#include <ipc/message.h>
#include <kernel.h>
#include <mm/heap.h>
#include <task/task.h>
#include <drivers/serial.h>

/* Endpoint object implementation */

static endpoint_t* endpoint_list = NULL;
static uint64_t next_endpoint_id = 1;

endpoint_t* endpoint_alloc(uint32_t rights) {
    endpoint_t* ep = (endpoint_t*)malloc(sizeof(endpoint_t));
    if (!ep) return NULL;
    
    ep->id = next_endpoint_id++;
    ep->rights = rights;
    ep->owner = task_current();
    ep->recv_queue.head = 0;
    ep->recv_queue.tail = 0;
    ep->recv_queue.count = 0;
    ep->wait_queue = NULL;
    ep->next = endpoint_list;
    endpoint_list = ep;
    
    return ep;
}

void endpoint_free(endpoint_t* ep) {
    if (!ep) return;
    
    /* Remove from global list */
    if (endpoint_list == ep) {
        endpoint_list = ep->next;
    } else {
        for (endpoint_t* e = endpoint_list; e; e = e->next) {
            if (e->next == ep) {
                e->next = ep->next;
                break;
            }
        }
    }
    
    free(ep);
}

endpoint_t* endpoint_find(uint64_t id) {
    for (endpoint_t* ep = endpoint_list; ep; ep = ep->next) {
        if (ep->id == id) return ep;
    }
    return NULL;
}

int endpoint_send(endpoint_t* ep, const ipc_message_t* msg) {
    if (!ep || !msg) return -1;
    
    if (ep->recv_queue.count >= IPC_QUEUE_CAP) {
        return -1; /* Queue full */
    }
    
    /* Copy message to queue (simplified - just store pointer) */
    ipc_message_t* queue_msg = (ipc_message_t*)malloc(sizeof(ipc_message_t));
    if (!queue_msg) return -1;
    *queue_msg = *msg;
    
    ep->recv_queue.buffer[ep->recv_queue.tail] = (uint64_t)queue_msg;
    ep->recv_queue.tail = (ep->recv_queue.tail + 1) % IPC_QUEUE_CAP;
    ep->recv_queue.count++;
    
    /* Wake up waiting receiver */
    if (ep->wait_queue) {
        task_unblock(ep->wait_queue);
        ep->wait_queue = NULL;
    }
    
    return 0;
}

int endpoint_recv(endpoint_t* ep, ipc_message_t* msg) {
    if (!ep || !msg) return -1;
    
    if (ep->recv_queue.count == 0) {
        return -1; /* Queue empty */
    }
    
    ipc_message_t* queue_msg = (ipc_message_t*)ep->recv_queue.buffer[ep->recv_queue.head];
    ep->recv_queue.head = (ep->recv_queue.head + 1) % IPC_QUEUE_CAP;
    ep->recv_queue.count--;
    
    *msg = *queue_msg;
    free(queue_msg);
    
    return 0;
}

void endpoint_wait(endpoint_t* ep) {
    task_t* cur = task_current();
    if (!cur) return;
    
    cur->wait_obj = ep;
    cur->state = TASK_BLOCKED;
    ep->wait_queue = cur;
    sys_yield();
}

int endpoint_notify(endpoint_t* ep, uint32_t badge) {
    if (!ep) return -1;
    
    ipc_message_t msg = {0};
    msg.type = IPC_MSG_NOTIFY;
    msg.data[0] = badge;
    
    return endpoint_send(ep, &msg);
}