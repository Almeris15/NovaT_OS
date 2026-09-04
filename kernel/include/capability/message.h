#ifndef _CAP_MESSAGE_H
#define _CAP_MESSAGE_H

#include <stdint.h>
#include <capability/capability.h>

/* IPC Message - public API */

#define IPC_MAX_DATA 120
#define IPC_MAX_CAPS 2

typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t sender;           /* Kernel-filled: sender's capability table */
    uint64_t data[IPC_MAX_DATA / 8];
    capability_t caps[IPC_MAX_CAPS];
    uint32_t cap_count;
    uint32_t data_len;
} ipc_message_t;

/* Message types */
#define IPC_MSG_NORMAL    0  /* Async message */
#define IPC_MSG_CALL      1  /* Synchronous call */
#define IPC_MSG_REPLY     2  /* Reply to call */
#define IPC_MSG_NOTIFY    3  /* Notification (badge only) */
#define IPC_MSG_CAP_XFER  4  /* Capability transfer */

/* Message flags */
#define IPC_FLAG_BLOCKING   (1 << 0)
#define IPC_FLAG_NONBLOCK   (1 << 1)
#define IPC_FLAG_REPLY      (1 << 2)

/* Send message to endpoint */
int ipc_send(capability_t cap, const ipc_message_t* msg);

/* Receive message from endpoint */
int ipc_recv(capability_t cap, ipc_message_t* msg);

/* Synchronous call (send + wait for reply) */
int ipc_call(capability_t cap, const ipc_message_t* request, ipc_message_t* reply);

/* Send notification (lightweight) */
int ipc_notify(capability_t cap, uint32_t badge);

#endif