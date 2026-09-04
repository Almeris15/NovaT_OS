#ifndef _CAP_ENDPOINT_H
#define _CAP_ENDPOINT_H

#include <stdint.h>
#include <capability/capability.h>

/* Endpoint capability - public API */

/* Endpoint rights */
#define EP_RIGHT_READ    CAP_RIGHT_READ
#define EP_RIGHT_WRITE   CAP_RIGHT_WRITE
#define EP_RIGHT_CALL    CAP_RIGHT_CALL
#define EP_RIGHT_GRANT   CAP_RIGHT_GRANT
#define EP_RIGHT_REVOKE  CAP_RIGHT_REVOKE
#define EP_RIGHT_MANAGE  CAP_RIGHT_MANAGE
#define EP_RIGHT_ALL     CAP_RIGHT_ALL

/* Create a new endpoint */
capability_t endpoint_create(uint32_t rights);

/* Destroy an endpoint (requires MANAGE right) */
int endpoint_destroy(capability_t cap);

/* Get endpoint info */
typedef struct {
    uint64_t id;
    uint32_t rights;
    uint32_t queue_depth;
    uint32_t max_queue_depth;
} endpoint_info_t;

int endpoint_get_info(capability_t cap, endpoint_info_t* info);

#endif