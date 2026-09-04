#include <capability/capability.h>
#include "endpoint.h"
#include <kernel.h>
#include <mm/heap.h>
#include <task/task.h>
#include <drivers/serial.h>
#include <string.h>

/* Capability table management */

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
    for (uint32_t i = 0; i < table->next_free; i++) {
        if (!table->slots[i].valid) {
            table->next_free = i + 1;
            return (int)i;
        }
    }
    return -1;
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

capability_t cap_get(task_t* task, int slot) {
    capability_t null_cap = {0};
    if (!task || !task->cap_table) return null_cap;
    if (slot < 0 || slot >= MAX_CAPABILITIES) return null_cap;
    if (!task->cap_table->slots[slot].valid) return null_cap;
    return task->cap_table->slots[slot].cap;
}

int cap_transfer(task_t* from, task_t* to, int from_slot, int to_slot) {
    if (!from || !to || !from->cap_table || !to->cap_table) return -1;
    if (from_slot < 0 || from_slot >= MAX_CAPABILITIES) return -1;
    if (!from->cap_table->slots[from_slot].valid) return -1;
    
    capability_t cap = from->cap_table->slots[from_slot].cap;
    uint32_t obj_type = from->cap_table->slots[from_slot].obj_type;
    
    cap_table_free_slot(from->cap_table, from_slot);
    
    int slot;
    if (to_slot >= 0) {
        if (to_slot >= MAX_CAPABILITIES) return -1;
        cap_table_free_slot(to->cap_table, to_slot);
        to->cap_table->slots[to_slot].valid = 1;
        to->cap_table->slots[to_slot].cap = cap;
        to->cap_table->slots[to_slot].obj_type = obj_type;
        to->cap_table->count++;
        slot = to_slot;
    } else {
        slot = cap_table_alloc_slot(to->cap_table);
        if (slot < 0) return -1;
        to->cap_table->slots[slot].valid = 1;
        to->cap_table->slots[slot].cap = cap;
        to->cap_table->slots[slot].obj_type = obj_type;
        to->cap_table->count++;
    }
    
    return slot;
}

int cap_copy(task_t* task, int from_slot, int to_slot) {
    if (!task || !task->cap_table) return -1;
    if (from_slot < 0 || from_slot >= MAX_CAPABILITIES) return -1;
    if (!task->cap_table->slots[from_slot].valid) return -1;
    
    capability_t cap = task->cap_table->slots[from_slot].cap;
    uint32_t obj_type = task->cap_table->slots[from_slot].obj_type;
    
    if (!cap_check_rights(cap, CAP_RIGHT_GRANT)) return -1;
    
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

int cap_revoke(task_t* task, int slot) {
    if (!task || !task->cap_table) return -1;
    if (slot < 0 || slot >= MAX_CAPABILITIES) return -1;
    if (!task->cap_table->slots[slot].valid) return -1;
    
    capability_t cap = task->cap_table->slots[slot].cap;
    
    if (!cap_check_rights(cap, CAP_RIGHT_REVOKE)) return -1;
    
    cap_table_free_slot(task->cap_table, slot);
    return 0;
}

/* Capability lookup */
endpoint_t* cap_lookup_endpoint(capability_t cap) {
    /* This would be implemented with a global endpoint registry */
    /* For now, return NULL - needs integration with endpoint.c */
    (void)cap;
    return NULL;
}

int cap_check_rights(capability_t cap, uint32_t required_rights) {
    return (cap.rights & required_rights) == required_rights;
}