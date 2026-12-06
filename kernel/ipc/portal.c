#include <capability/capability.h>
#include <ipc/endpoint.h>
#include <ipc/message.h>
#include <kernel.h>
#include <mm/heap.h>
#include <task/task.h>
#include <drivers/serial.h>
#include <lib/string.h>

/* Portal - capability transfer mechanism */

#define MAX_PORTALS 256

typedef struct {
    uint64_t id;
    task_t* owner;
    capability_t cap;
    int valid;
} portal_t;

static portal_t portals[MAX_PORTALS];
static uint64_t next_portal_id = 1;

/* Create a portal for capability transfer */
capability_t portal_create(task_t* owner, capability_t cap) {
    if (!owner || cap.obj_id == 0) {
        capability_t null_cap = {0};
        return null_cap;
    }
    
    /* Check GRANT right */
    if (!cap_check_rights(cap, CAP_RIGHT_GRANT)) {
        capability_t null_cap = {0};
        return null_cap;
    }
    
    for (int i = 0; i < MAX_PORTALS; i++) {
        if (!portals[i].valid) {
            portals[i].id = next_portal_id++;
            portals[i].owner = owner;
            portals[i].cap = cap;
            portals[i].valid = 1;
            
            capability_t portal_cap = {
                .obj_id = portals[i].id,
                .rights = CAP_RIGHT_GRANT | CAP_RIGHT_READ,
                .gen = 1,
                .reserved = 0
            };
            
            /* Install in owner's capability table */
            int slot = cap_install(owner, portal_cap, CAP_OBJ_PORT);
            if (slot < 0) {
                portals[i].valid = 0;
                capability_t null_cap = {0};
                return null_cap;
            }
            
            return portal_cap;
        }
    }
    
    capability_t null_cap = {0};
    return null_cap;
}

/* Accept a capability through a portal */
capability_t portal_accept(task_t* receiver, capability_t portal_cap) {
    if (!receiver) {
        capability_t null_cap = {0};
        return null_cap;
    }
    
    /* Find portal */
    portal_t* p = NULL;
    for (int i = 0; i < MAX_PORTALS; i++) {
        if (portals[i].valid && portals[i].id == portal_cap.obj_id) {
            p = &portals[i];
            break;
        }
    }
    
    if (!p) {
        capability_t null_cap = {0};
        return null_cap;
    }
    
    /* Check portal rights */
    if (!cap_check_rights(portal_cap, CAP_RIGHT_READ)) {
        capability_t null_cap = {0};
        return null_cap;
    }
    
    /* Transfer capability */
    capability_t transferred = p->cap;
    p->cap = (capability_t){0};
    p->valid = 0;
    
    /* Install in receiver's table */
    int slot = cap_install(receiver, transferred, CAP_OBJ_ENDPOINT);
    if (slot < 0) {
        capability_t null_cap = {0};
        return null_cap;
    }
    
    return transferred;
}

/* Close a portal */
int portal_close(task_t* owner, capability_t portal_cap) {
    if (!owner) return -1;
    
    for (int i = 0; i < MAX_PORTALS; i++) {
        if (portals[i].valid && portals[i].id == portal_cap.obj_id) {
            if (portals[i].owner != owner) return -1;
            
            portals[i].valid = 0;
            portals[i].cap = (capability_t){0};
            portals[i].owner = NULL;
            
            /* Remove from owner's table */
            cap_revoke(owner, (int)portal_cap.obj_id);
            
            return 0;
        }
    }
    
    return -1;
}

/* Transfer capability via message */
int portal_transfer_in_message(ipc_message_t* msg, task_t* from, task_t* to) {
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

/* Revoke all portals owned by a task */
void portal_revoke_all(task_t* owner) {
    if (!owner) return;
    
    for (int i = 0; i < MAX_PORTALS; i++) {
        if (portals[i].valid && portals[i].owner == owner) {
            portals[i].valid = 0;
            portals[i].cap = (capability_t){0};
            portals[i].owner = NULL;
        }
    }
}