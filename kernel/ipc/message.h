#ifndef _IPC_MESSAGE_H
#define _IPC_MESSAGE_H

#include <stdint.h>
#include <capability/capability.h>

#define IPC_MAX_DATA 120
#define IPC_MAX_CAPS 2

typedef struct {
    uint32_t type;
    uint32_t flags;
    uint64_t sender;
    uint64_t data[IPC_MAX_DATA / 8];
    capability_t caps[IPC_MAX_CAPS];
    uint32_t cap_count;
    uint32_t data_len;
} ipc_message_t;

#define IPC_MSG_NORMAL    0
#define IPC_MSG_CALL      1
#define IPC_MSG_REPLY     2
#define IPC_MSG_NOTIFY    3
#define IPC_MSG_CAP_XFER  4

#define IPC_FLAG_BLOCKING   (1 << 0)
#define IPC_FLAG_NONBLOCK   (1 << 1)
#define IPC_FLAG_REPLY      (1 << 2)

/* Message operations */
int ipc_send_msg(capability_t cap, const ipc_message_t* msg);
int ipc_recv_msg(capability_t cap, ipc_message_t* msg);
int ipc_call_msg(capability_t cap, const ipc_message_t* request, ipc_message_t* reply);
int ipc_notify_msg(capability_t cap, uint32_t badge);

/* Message validation */
int ipc_validate_message(const ipc_message_t* msg);

/* Capability transfer */
int ipc_transfer_caps(ipc_message_t* msg, task_t* from, task_t* to);

#endif