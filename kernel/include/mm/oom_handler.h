#ifndef __OOM_HANDLER_H__
#define __OOM_HANDLER_H__

#include <stdint.h>

/*
 * Controlled out-of-memory handling.
 *
 * Allocation sites that can be driven by ring 3 check the free-frame
 * watermark first and report a fault instead of dereferencing a null frame.
 * mmap reports MAP_FAILED when the allocator returns no frame. Kernel-only
 * paths may still panic when their failure indicates a kernel bug.
 */

/* Return codes for oom_check_frames(). Only OOM_OK means "go ahead". */
#define OOM_OK              0   /* Enough frames for the request */
#define OOM_NOFRAMES       -1   /* The free-frame allocator is exhausted */
#define OOM_PAGE_TABLE     -2   /* Reserved: page-table page unavailable */
#define OOM_GUARD_PAGE     -3   /* Reserved: guard page could not be mapped */

/* Log the controlled-OOM watermark during VMM initialization. */
void oom_init(void);

/* Number of frames the physical allocator reports as free. */
uint32_t oom_free_frames(void);

/*
 * Check whether at least `frames_needed` frames are free.
 * Returns OOM_OK or OOM_NOFRAMES. Never panics.
 */
int oom_check_frames(uint32_t frames_needed);

#endif /* __OOM_HANDLER_H__ */
