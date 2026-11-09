#ifndef _CAPABILITY_H
#define _CAPABILITY_H

#include <stdint.h>

/* Forward declarations to break circular dependency with task.h */
struct task;
typedef struct task task_t;

#include <task/ipc.h>

/* Capability rights - bitmask of allowed operations */
#define CAP_RIGHT_READ      (1 << 0)  /* Can read from endpoint */
#define CAP_RIGHT_WRITE     (1 << 1)  /* Can write to endpoint */
#define CAP_RIGHT_CALL      (1 << 2)  /* Can call (synchronous RPC) */
#define CAP_RIGHT_GRANT     (1 << 3)  /* Can grant capability to others */
#define CAP_RIGHT_REVOKE    (1 << 4)  /* Can revoke capability */
#define CAP_RIGHT_MANAGE    (1 << 5)  /* Can manage object (destroy, configure) */
#define CAP_RIGHT_ALL       (CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_CALL | \
                             CAP_RIGHT_GRANT | CAP_RIGHT_REVOKE | CAP_RIGHT_MANAGE)

/* Object types that capabilities can reference */
typedef enum {
    CAP_OBJ_ENDPOINT = 1,    /* Message endpoint (IPC) */
    CAP_OBJ_MEMORY = 2,      /* Shared memory region */
    CAP_OBJ_INTERRUPT = 3,   /* Interrupt handler capability */
    CAP_OBJ_PORT = 4,        /* I/O port range */
    CAP_OBJ_DEVICE = 5,      /* Device object */
    CAP_OBJ_THREAD = 6,      /* Thread control */
    CAP_OBJ_PROCESS = 7,     /* Process control */
} cap_obj_type_t;

/* Capability structure - 128-bit (16 bytes) */
typedef struct {
    uint64_t obj_id;         /* Kernel object ID */
    uint32_t rights;         /* Allowed operations */
    uint32_t gen;            /* Generation counter (anti-forgery) */
    uint64_t reserved;       /* Reserved for future use */
} capability_t;

/* Maximum capabilities per task */
#define MAX_CAPABILITIES 128

/* Capability table entry */
typedef struct {
    capability_t cap;
    int valid;               /* Slot in use */
    uint32_t obj_type;       /* Object type for fast dispatch */
} cap_slot_t;

/* Capability table per task */
typedef struct {
    cap_slot_t slots[MAX_CAPABILITIES];
    uint32_t count;          /* Number of valid capabilities */
    uint32_t next_free;      /* Next free slot hint */
} cap_table_t;

/* IPC message structure */
#define IPC_MAX_DATA 120     /* Max inline data bytes (leaves 8 for caps) */

typedef struct {
    uint32_t type;           /* Message type */
    uint32_t flags;          /* Message flags */
    uint64_t sender;         /* Sender capability slot (kernel-filled) */
    uint64_t data[IPC_MAX_DATA / 8];  /* Inline data (15 x 64-bit) */
    capability_t caps[2];    /* Transferred capabilities (max 2 per message) */
    uint32_t cap_count;      /* Number of capabilities in message */
    uint32_t data_len;       /* Valid data bytes */
} ipc_message_t;

/* Message types */
#define IPC_MSG_NORMAL   0   /* Normal async message */
#define IPC_MSG_CALL     1   /* Synchronous call (request) */
#define IPC_MSG_REPLY    2   /* Reply to call */
#define IPC_MSG_NOTIFY   3   /* Notification (no data) */
#define IPC_MSG_CAP_XFER 4   /* Capability transfer */

/* Message flags */
#define IPC_FLAG_BLOCKING   (1 << 0)  /* Block until delivered */
#define IPC_FLAG_NONBLOCK   (1 << 1)  /* Non-blocking send/recv */
#define IPC_FLAG_REPLY      (1 << 2)  /* Expect reply (for CALL) */

/* Endpoint object */
typedef struct endpoint {
    uint64_t id;             /* Unique endpoint ID */
    uint64_t gen;            /* Generation counter (anti-forgery) */
    uint32_t rights;         /* Default rights for new capabilities */
    struct task* owner;      /* Owning task */
    ipc_queue_t recv_queue;  /* Receive queue */
    struct task* wait_queue; /* Tasks waiting to send (blocked on full) */
    struct endpoint* next;   /* Global endpoint list */
} endpoint_t;

/* Kernel capability table (global object registry) */
typedef struct {
    endpoint_t* endpoints;
    uint64_t next_obj_id;
} cap_kernel_t;

/* Initialize capability system */
void cap_init(void);

/* Initialize a capability table */
void cap_table_init(cap_table_t* table);

/* Install a capability into a task's table */
int cap_install(task_t* task, capability_t cap, uint32_t obj_type);

/* Get a capability from a task's table by slot */
capability_t cap_get(task_t* task, int slot);

/* Create a new endpoint */
capability_t cap_endpoint_create(uint32_t default_rights);

/* Create capability to existing endpoint with specific rights */
capability_t cap_endpoint_grant(endpoint_t* ep, uint32_t rights);

/* Look up endpoint from capability */
endpoint_t* cap_lookup_endpoint(capability_t cap);

/* Check capability rights */
int cap_check_rights(capability_t cap, uint32_t required_rights);

/* Transfer capability between tasks */
int cap_transfer(task_t* from, task_t* to, int from_slot, int to_slot);

/* Copy capability to another slot in same task */
int cap_copy(task_t* task, int from_slot, int to_slot);

/* Revoke capability */
int cap_revoke(task_t* task, int slot);

/* IPC operations */
int ipc_send_msg(capability_t cap, ipc_message_t* msg);
int ipc_recv_msg(capability_t cap, ipc_message_t* msg);
int ipc_call(capability_t cap, ipc_message_t* request, ipc_message_t* reply);
int ipc_notify(capability_t cap, uint32_t badge);

/* Get capability slot index from user-provided handle */
int cap_slot_from_handle(task_t* task, int handle);

/* Convert slot index to user handle */
int cap_handle_from_slot(int slot);

#endif