#ifndef _PERSIST_H
#define _PERSIST_H

#include <stddef.h>

/*
 * S5 VM-only persistent data volume.
 *
 * The supported layout is a second raw IDE disk carrying NovaT's writable Btrfs
 * extension (the NVTALLOC allocator state block and the NovaT redo journal),
 * mounted at /persist. The boot image stays replaceable and independent. Both
 * calls are optional: any failure leaves the normal recovery shell available
 * and never modifies media that was not accepted by the filesystem.
 */

/* Discover the second block device and mount it read-write at /persist.
 * Returns 0 on success. */
int persist_mount(void);

/* Install /persist/init from /bin/persist_init when it is missing, then read it
 * back through the mounted filesystem into memory for the boot launch path.
 * Returns 0 when a valid ELF is ready. */
int persist_prepare_init(void);

/* Image loaded by persist_prepare_init(), or NULL. */
const void* persist_init_image(size_t* size);

#endif
