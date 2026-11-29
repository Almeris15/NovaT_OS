#include <capability/capability.h>
#include <task/task.h>
#include <arch/x86_64/syscall.h>
#include <mm/heap.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <panic.h>

static cap_kernel_t cap_kernel = { .endpoints = NULL, .next_obj_id = 1 };

/* Capability table functions */
void cap_table_init(cap_table_t* table) {
    if (!table) return;
    memset(table->slots, 0, sizeof(table->slots));
    table->count = 0;
    table->next_free = 0;
}

int cap_table_alloc_slot(cap_table_t* table) {
    if (!table) return -1;
    
    for (uint32_t i = table->next_free; i < MAX_CAPABILITIES; i++) {
        if (!table->slots[i].valid) {
            table->next_free = i + 1;
            return (int)i;
        }
    }
    /* Wrap around */
    for (uint32_t i = 0; i < table->next_free; i++) {
        if (!table->slots[i].valid) {
            table->next_free = i + 1;
            return (int)i;
        }
    }
    return -1; /* Full */
}

void cap_table_free_slot(cap_table_t* table, int slot) {
    if (!table || slot < 0 || slot >= MAX_CAPABILITIES) return;
    if (table->slots[slot].valid) {
        table->slots[slot].valid = 0;
        table->count--;
        if ((uint32_t)slot < table->next_free) {
            table->next_free = slot;
        }
    }
}

/* Initialize capability system */
void cap_init(void) {
    cap_kernel.endpoints = NULL;
    cap_kernel.next_obj_id = 1;
    serial_puts("[cap] Capability system initialized\n");
}

/* Create a new endpoint */
capability_t cap_endpoint_create(uint32_t default_rights) {
    endpoint_t* ep = (endpoint_t*)malloc(sizeof(endpoint_t));
    if (!ep) {
        capability_t null_cap = {0};
        return null_cap;
    }
    
    ep->id = cap_kernel.next_obj_id++;
    ep->rights = default_rights;
    ep->owner = task_current();
    ipc_queue_init(&ep->recv_queue);
    ep->wait_queue = NULL;
    ep->next = cap_kernel.endpoints;
    cap_kernel.endpoints = ep;
    
    capability_t cap = {
        .obj_id = ep->id,
        .rights = default_rights,
        .gen = 1,
        .reserved = 0
    };
    
    /* Auto-install in current task's capability table */
    task_t* cur = task_current();
    if (cur && cur->cap_table) {
        int slot = cap_table_alloc_slot(cur->cap_table);
        if (slot >= 0) {
            cur->cap_table->slots[slot].valid = 1;
            cur->cap_table->slots[slot].cap = cap;
            cur->cap_table->slots[slot].obj_type = CAP_OBJ_ENDPOINT;
            cur->cap_table->count++;
        }
    }
    
    serial_printf("[cap] Created endpoint id=%llu, rights=0x%x\n", ep->id, default_rights);
    return cap;
}

/* Grant capability to existing endpoint with specific rights */
capability_t cap_endpoint_grant(endpoint_t* ep, uint32_t rights) {
    if (!ep) {
        capability_t null_cap = {0};
        return null_cap;
    }
    
    capability_t cap = {
        .obj_id = ep->id,
        .rights = rights & ep->rights,  /* Can only grant subset of endpoint's rights */
        .gen = ep->gen,
        .reserved = 0
    };
    
    return cap;
}

/* Look up endpoint from capability */
endpoint_t* cap_lookup_endpoint(capability_t cap) {
    for (endpoint_t* ep = cap_kernel.endpoints; ep; ep = ep->next) {
        if (ep->id == cap.obj_id) {
            /* Check generation (anti-forgery) */
            if (ep->gen != cap.gen) {
                return NULL; /* Stale capability */
            }
            return ep;
        }
    }
    return NULL;
}

/* Check capability rights */
int cap_check_rights(capability_t cap, uint32_t required_rights) {
    return (cap.rights & required_rights) == required_rights;
}

/* Create capability slot in task's table */
int cap_install(task_t* task, capability_t cap, uint32_t obj_type) {
    if (!task || !task->cap_table) return -1;
    
    int slot = cap_table_alloc_slot(task->cap_table);
    if (slot < 0) return -1;
    
    task->cap_table->slots[slot].valid = 1;
    task->cap_table->slots[slot].cap = cap;
    task->cap_table->slots[slot].obj_type = obj_type;
    task->cap_table->count++;
    
    return slot;
}

/* Get capability from task's slot */
capability_t cap_get(task_t* task, int slot) {
    capability_t null_cap = {0};
    if (!task || !task->cap_table) return null_cap;
    if (slot < 0 || slot >= MAX_CAPABILITIES) return null_cap;
    if (!task->cap_table->slots[slot].valid) return null_cap;
    
    return task->cap_table->slots[slot].cap;
}

/* Transfer capability between tasks */
int cap_transfer(task_t* from, task_t* to, int from_slot, int to_slot) {
    if (!from || !to || !from->cap_table || !to->cap_table) return -1;
    if (from_slot < 0 || from_slot >= MAX_CAPABILITIES) return -1;
    if (!from->cap_table->slots[from_slot].valid) return -1;
    
    capability_t cap = from->cap_table->slots[from_slot].cap;
    uint32_t obj_type = from->cap_table->slots[from_slot].obj_type;
    
    /* Remove from source */
    cap_table_free_slot(from->cap_table, from_slot);
    
    /* Install in destination */
    int slot;
    if (to_slot >= 0) {
        /* Specific slot requested */
        if (to_slot >= MAX_CAPABILITIES) return -1;
        cap_table_free_slot(to->cap_table, to_slot); /* Free if occupied */
        to->cap_table->slots[to_slot].valid = 1;
        to->cap_table->slots[to_slot].cap = cap;
        to->cap_table->slots[to_slot].obj_type = obj_type;
        to->cap_table->count++;
        slot = to_slot;
    } else {
        /* Auto-allocate */
        slot = cap_table_alloc_slot(to->cap_table);
        if (slot < 0) return -1;
        to->cap_table->slots[slot].valid = 1;
        to->cap_table->slots[slot].cap = cap;
        to->cap_table->slots[slot].obj_type = obj_type;
        to->cap_table->count++;
    }
    
    return slot;
}

/* Copy capability to another slot in same task */
int cap_copy(task_t* task, int from_slot, int to_slot) {
    if (!task || !task->cap_table) return -1;
    if (from_slot < 0 || from_slot >= MAX_CAPABILITIES) return -1;
    if (!task->cap_table->slots[from_slot].valid) return -1;
    
    capability_t cap = task->cap_table->slots[from_slot].cap;
    uint32_t obj_type = task->cap_table->slots[from_slot].obj_type;
    
    /* Check GRANT right */
    if (!(cap.rights & CAP_RIGHT_GRANT)) {
        return -1; /* Not allowed to grant */
    }
    
    if (to_slot >= 0) {
        if (to_slot >= MAX_CAPABILITIES) return -1;
        cap_table_free_slot(task->cap_table, to_slot);
        task->cap_table->slots[to_slot].valid = 1;
        task->cap_table->slots[to_slot].cap = cap;
        task->cap_table->slots[to_slot].obj_type = obj_type;
        task->cap_table->count++;
        return to_slot;
    } else {
        return cap_install(task, cap, obj_type);
    }
}

/* Revoke capability */
int cap_revoke(task_t* task, int slot) {
    if (!task || !task->cap_table) return -1;
    if (slot < 0 || slot >= MAX_CAPABILITIES) return -1;
    if (!task->cap_table->slots[slot].valid) return -1;
    
    capability_t cap = task->cap_table->slots[slot].cap;
    
    /* Check REVOKE right */
    if (!(cap.rights & CAP_RIGHT_REVOKE)) {
        return -1; /* Not allowed to revoke */
    }
    
    cap_table_free_slot(task->cap_table, slot);
    return 0;
}

/* IPC send message */
int ipc_send_msg(capability_t cap, ipc_message_t* msg) {
    endpoint_t* ep = cap_lookup_endpoint(cap);
    if (!ep) return -1;
    
    /* Check WRITE right */
    if (!cap_check_rights(cap, CAP_RIGHT_WRITE)) return -1;
    
    /* Check queue space */
    if (ep->recv_queue.count >= IPC_QUEUE_CAP) {
        return -1; /* Queue full */
    }
    
    /* Fill in sender info (kernel-trusted) */
    task_t* sender = task_current();
    msg->sender = (sender && sender->cap_table) ? 
                  (uint64_t)sender->cap_table : 0;
    
    /* Copy message to queue */
    ep->recv_queue.buffer[ep->recv_queue.tail] = *(uint64_t*)msg; /* Simplified */
    ep->recv_queue.tail = (ep->recv_queue.tail + 1) % IPC_QUEUE_CAP;
    ep->recv_queue.count++;
    
    /* Wake up any waiting receiver */
    if (ep->wait_queue) {
        task_unblock(ep->wait_queue);
        ep->wait_queue = NULL;
    }
    
    return 0;
}

/* IPC receive message */
int ipc_recv_msg(capability_t cap, ipc_message_t* msg) {
    endpoint_t* ep = cap_lookup_endpoint(cap);
    if (!ep) return -1;
    
    /* Check READ right */
    if (!cap_check_rights(cap, CAP_RIGHT_READ)) return -1;
    
    if (ep->recv_queue.count == 0) {
        /* Block current task */
        task_t* cur = task_current();
        if (cur) {
            cur->wait_obj = ep;
            cur->state = TASK_BLOCKED;
            ep->wait_queue = cur;
            sys_yield();
        }
        return -1; /* Will be retried after unblock */
    }
    
    /* Get message from queue */
    uint64_t raw = ep->recv_queue.buffer[ep->recv_queue.head];
    ep->recv_queue.head = (ep->recv_queue.head + 1) % IPC_QUEUE_CAP;
    ep->recv_queue.count--;
    
    /* Copy to output (simplified - just copy first 64 bits) */
    *(uint64_t*)msg = raw;
    
    return 0;
}

/* Synchronous call (send + wait for reply) */
int ipc_call(capability_t cap, ipc_message_t* request, ipc_message_t* reply) {
    endpoint_t* ep = cap_lookup_endpoint(cap);
    if (!ep) return -1;
    
    /* Check CALL right */
    if (!cap_check_rights(cap, CAP_RIGHT_CALL)) return -1;
    
    request->type = IPC_MSG_CALL;
    request->flags |= IPC_FLAG_REPLY;
    
    /* Send request */
    int rc = ipc_send_msg(cap, request);
    if (rc != 0) return rc;
    
    /* Wait for reply on a temporary endpoint or reply port */
    /* For now, simplified: block until reply arrives */
    task_t* cur = task_current();
    if (cur) {
        cur->wait_obj = ep; /* Use endpoint as wait object */
        cur->state = TASK_BLOCKED;
        sys_yield();
    }
    
    /* After unblock, read reply */
    return ipc_recv_msg(cap, reply);
}

/* Notification (lightweight async signal) */
int ipc_notify(capability_t cap, uint32_t badge) {
    endpoint_t* ep = cap_lookup_endpoint(cap);
    if (!ep) return -1;
    
    if (!cap_check_rights(cap, CAP_RIGHT_WRITE)) return -1;
    
    ipc_message_t msg = {0};
    msg.type = IPC_MSG_NOTIFY;
    msg.data[0] = badge;
    
    return ipc_send_msg(cap, &msg);
}

/* Convert user handle to slot index */
int cap_slot_from_handle(task_t* task, int handle) {
    if (!task || !task->cap_table) return -1;
    if (handle < 0 || handle >= MAX_CAPABILITIES) return -1;
    if (!task->cap_table->slots[handle].valid) return -1;
    return handle;
}

/* Convert slot index to user handle (1:1 mapping for now) */
int cap_handle_from_slot(int slot) {
    return slot;
}
