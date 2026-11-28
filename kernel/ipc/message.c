#include <ipc/message.h>
#include <kernel.h>
#include <mm/heap.h>
#include <task/task.h>
#include <drivers/serial.h>

/* IPC message handling */

int ipc_send_msg(capability_t cap, const ipc_message_t* msg) {
    if (!msg) return -1;
    
    /* Validate capability */
    endpoint_t* ep = cap_lookup_endpoint(cap);
    if (!ep) return -1;
    
    if (!cap_check_rights(cap, CAP_RIGHT_WRITE)) return -1;
    
    /* Fill in sender info */
    ipc_message_t send_msg = *msg;
    task_t* sender = task_current();
    if (sender) {
        send_msg.sender = (uint64_t)sender->cap_table;
    }
    
    return endpoint_send(ep, &send_msg);
}

int ipc_recv_msg(capability_t cap, ipc_message_t* msg) {
    if (!msg) return -1;
    
    endpoint_t* ep = cap_lookup_endpoint(cap);
    if (!ep) return -1;
    
    if (!cap_check_rights(cap, CAP_RIGHT_READ)) return -1;
    
    int rc = endpoint_recv(ep, msg);
    if (rc != 0) {
        /* Block until message available */
        endpoint_wait(ep);
        return endpoint_recv(ep, msg);
    }
    return 0;
}

int ipc_call_msg(capability_t cap, const ipc_message_t* request, ipc_message_t* reply) {
    if (!request || !reply) return -1;
    
    endpoint_t* ep = cap_lookup_endpoint(cap);
    if (!ep) return -1;
    
    if (!cap_check_rights(cap, CAP_RIGHT_CALL)) return -1;
    
    ipc_message_t req = *request;
    req.type = IPC_MSG_CALL;
    req.flags |= IPC_FLAG_REPLY;
    
    task_t* sender = task_current();
    if (sender) {
        req.sender = (uint64_t)sender->cap_table;
    }
    
    int rc = endpoint_send(ep, &req);
    if (rc != 0) return rc;
    
    /* Wait for reply */
    task_t* cur = task_current();
    if (cur) {
        cur->wait_obj = ep;
        cur->state = TASK_BLOCKED;
        sys_yield();
    }
    
    /* Receive reply */
    return endpoint_recv(ep, reply);
}

int ipc_notify_msg(capability_t cap, uint32_t badge) {
    endpoint_t* ep = cap_lookup_endpoint(cap);
    if (!ep) return -1;
    
    if (!cap_check_rights(cap, CAP_RIGHT_WRITE)) return -1;
    
    return endpoint_notify(ep, badge);
}

/* Message validation */
int ipc_validate_message(const ipc_message_t* msg) {
    if (!msg) return -1;
    
    if (msg->cap_count > IPC_MAX_CAPS) return -1;
    if (msg->data_len > IPC_MAX_DATA) return -1;
    
    return 0;
}

/* Capability transfer in messages */
int ipc_transfer_caps(ipc_message_t* msg, task_t* from, task_t* to) {
    if (!msg || msg->cap_count == 0) return 0;
    
    for (uint32_t i = 0; i < msg->cap_count; i++) {
        capability_t cap = msg->caps[i];
        
        /* Validate capability belongs to sender */
        int slot = cap_slot_from_handle(from, (int)cap.obj_id);
        if (slot < 0) return -1;
        
        capability_t sender_cap = cap_get(from, slot);
        if (sender_cap.obj_id != cap.obj_id) return -1;
        
        /* Check GRANT right */
        if (!cap_check_rights(sender_cap, CAP_RIGHT_GRANT)) return -1;
        
        /* Transfer capability */
        cap_transfer(from, to, slot, -1);
    }
    
    return 0;
}