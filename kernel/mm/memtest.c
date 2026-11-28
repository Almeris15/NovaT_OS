/* Kernel-side memory-hardening self-test.
 *
 * This runs only in the MEMORY_TEST profile. It exercises allocator error
 * paths that user mode cannot drive directly: a duplicate frame free, freeing
 * a reserved/invalid frame, kernel-heap OOM, and a duplicate heap free. All
 * failures are reported as markers rather than panics; the memory-test script
 * treats a missing marker as a failure.
 */
#include <stdint.h>
#include <drivers/serial.h>
#include <mm/paging.h>
#include <mm/heap.h>
#include <mm/memtest.h>

void memory_selftest(void) {
#if MEMORY_TEST
    int failures = 0;

    serial_puts("[memtest] kernel allocator self-test start\n");

    uint64_t frame = paging_alloc_frame();
    if (!frame) {
        serial_puts("[memtest] kernel frame allocation FAILED\n");
        failures++;
    } else {
        if (paging_free_frame(frame) != 0) {
            serial_puts("[memtest] kernel frame free FAILED\n");
            failures++;
        }
        if (paging_free_frame(frame) == 0) {
            serial_puts("[memtest] kernel frame double-free accepted FAILED\n");
            failures++;
        } else {
            serial_puts("[memtest] kernel frame double-free rejected\n");
        }
    }

    if (paging_free_frame(0x00100000ULL) == 0) {
        serial_puts("[memtest] kernel reserved-frame free accepted FAILED\n");
        failures++;
    } else {
        serial_puts("[memtest] kernel reserved-frame free rejected\n");
    }

    if (paging_free_frame(0x1234ULL) == 0) {
        serial_puts("[memtest] kernel invalid-frame free accepted FAILED\n");
        failures++;
    } else {
        serial_puts("[memtest] kernel invalid-frame free rejected\n");
    }

    /* The arena is 4 MiB, so an 8 MiB request must return NULL. */
    void* huge = malloc(8U * 1024U * 1024U);
    if (huge) {
        serial_puts("[memtest] kernel heap OOM accepted FAILED\n");
        free(huge);
        failures++;
    } else {
        serial_puts("[memtest] kernel heap OOM returned NULL\n");
    }

    void* block = malloc(64);
    if (!block) {
        serial_puts("[memtest] kernel heap allocation FAILED\n");
        failures++;
    } else {
        free(block);
        free(block); /* must be ignored, not corrupt the free list */
        serial_puts("[memtest] kernel heap duplicate free ignored\n");

        void* after = malloc(64);
        if (!after) {
            serial_puts("[memtest] kernel heap reuse FAILED\n");
            failures++;
        } else {
            free(after);
            serial_puts("[memtest] kernel heap reuse PASSED\n");
        }
    }

    if (failures == 0) {
        serial_puts("[memtest] kernel allocator self-test PASSED\n");
    } else {
        serial_printf("[memtest] kernel allocator self-test FAILED (%d)\n",
                      failures);
    }
#else
    (void)0;
#endif
}
