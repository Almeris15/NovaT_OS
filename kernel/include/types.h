#ifndef _TYPES_H
#define _TYPES_H

#include <stdint.h>
#include <stddef.h>

/* Common kernel types */

/* Process/Thread IDs */
typedef uint32_t pid_t;
typedef uint32_t tid_t;
typedef uint32_t uid_t;
typedef uint32_t gid_t;

/* Capability handle */
typedef uint32_t cap_handle_t;

/* Virtual/Physical addresses */
typedef uint64_t vaddr_t;
typedef uint64_t paddr_t;

/* Page/Frame numbers */
typedef uint64_t vpage_t;
typedef uint64_t pframe_t;

/* Capability rights */
typedef uint32_t cap_rights_t;

/* Object types */
typedef uint32_t obj_type_t;

/* File descriptors */
typedef int fd_t;

/* Signals */
typedef uint32_t sigset_t;
typedef void (*sighandler_t)(int);

/* Time */
typedef uint64_t ticks_t;
typedef uint64_t msec_t;

/* Boolean */
typedef int bool_t;
#define TRUE  1
#define FALSE 0

/* NULL */
#ifndef NULL
#define NULL ((void*)0)
#endif

/* Min/Max */
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define MAX(a,b) ((a) > (b) ? (a) : (b))

/* Alignment */
#define ALIGN_UP(x, a) (((x) + (a) - 1) & ~((a) - 1))
#define ALIGN_DOWN(x, a) ((x) & ~((a) - 1))

/* Page constants */
#define PAGE_SIZE 4096
#define PAGE_SHIFT 12
#define PAGE_MASK (~(PAGE_SIZE - 1))

/* Kernel/User space */
#define KERNEL_BASE 0xFFFF800000000000ULL
#define USER_BASE   0x0000000000400000ULL
#define USER_STACK_TOP 0x00007FFFFFFFFFFFULL

/* Capability constants */
#define MAX_CAPABILITIES 128
#define IPC_MAX_DATA 120
#define IPC_MAX_CAPS 2

/* Endian */
#define LITTLE_ENDIAN 1
#define BYTE_ORDER LITTLE_ENDIAN

#endif