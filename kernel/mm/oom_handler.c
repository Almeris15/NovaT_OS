/*
 * Controlled OOM checks for user-fault paths.
 *
 * The page-fault handler calls oom_check_frames() before allocating a frame
 * so an exhausted allocator becomes a SIGBUS to the faulting task rather
 * than an unhandled kernel failure. This file deliberately holds no policy:
 * the signal is chosen by the VMM, which knows whether the fault came from
 * the stack, a CoW page, or an anonymous mapping.
 */
#include <mm/oom_handler.h>
#include <mm/paging.h>
#include <drivers/serial.h>

void oom_init(void) {
    serial_printf("[oom] controlled OOM handling enabled (%u free frames)\n",
                  paging_free_frames());
}

uint32_t oom_free_frames(void) {
    return paging_free_frames();
}

int oom_check_frames(uint32_t frames_needed) {
    if (frames_needed == 0) {
        return OOM_OK;
    }
    return oom_free_frames() >= frames_needed ? OOM_OK : OOM_NOFRAMES;
}
