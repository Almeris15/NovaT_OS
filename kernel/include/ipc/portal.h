#ifndef _IPC_PORTAL_H
#define _IPC_PORTAL_H

#include <stdint.h>
#include <capability/capability.h>
#include <task.h>

/* Portal operations */
capability_t portal_create(task_t* owner, capability_t cap);
capability_t portal_accept(task_t* receiver, capability_t portal_cap);
int portal_close(task_t* owner, capability_t portal_cap);
int portal_transfer_in_message(ipc_message_t* msg, task_t* from, task_t* to);
void portal_revoke_all(task_t* owner);

#endif