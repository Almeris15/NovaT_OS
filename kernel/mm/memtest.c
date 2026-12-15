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
#include <task/task.h>
#include <fs/vfs.h>
#include <exec/dynlink.h>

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

/* Deterministic kernel-heap failure at syscall-reachable callers.
 *
 * Runs from scheduler_bootstrap() after the VFS and embedded user archive are
 * initialized but before scheduler tasks start, so injection cannot affect
 * another task. Each case must return an error, leave heap accounting
 * unchanged, and keep later allocations usable. */
void memory_heap_failure_selftest(void) {
#if MEMORY_TEST
    uint32_t used_before = 0;
    uint32_t used_after = 0;
    int failures = 0;

    serial_puts("[memtest] kernel heap failure-injection start\n");

    /* sys_fork: task_create fails on the task-structure allocation. */
    heap_get_stats(&used_before, NULL);
    heap_test_fail_after(0);
    task_t* task = task_create("heap-oom");
    heap_test_clear_failure();
    heap_get_stats(&used_after, NULL);
    if (task || used_after != used_before) {
        serial_puts("[memtest] heap fail_after task_create FAILED\n");
        if (task) task_delete(task->pid);
        failures++;
    } else {
        serial_puts("[memtest] heap fail_after task_create NULL PASSED\n");
    }

    /* sys_fork: the task structure succeeds, the kernel stack allocation fails,
     * and task_create must free the partial task. */
    heap_get_stats(&used_before, NULL);
    heap_test_fail_after(1);
    task = task_create("heap-oom-stack");
    heap_test_clear_failure();
    heap_get_stats(&used_after, NULL);
    if (task || used_after != used_before) {
        serial_puts("[memtest] heap fail_after task stack cleanup FAILED\n");
        if (task) task_delete(task->pid);
        failures++;
    } else {
        serial_puts("[memtest] heap fail_after task stack cleanup PASSED\n");
    }

    /* VFS: a memfs write must fail without changing the file or leaking the
     * old buffer. */
    {
        const char* path = "/mem/heapfailure";
        static const char seed[] = "seed";
        int vfs_ok = 0;
        vfs_unlink(path);
        if (vfs_create_mem(path, 0, VFS_TYPE_FILE | 0644) == 0) {
            int fd = vfs_open_mode(path, 2);
            if (fd >= 0) {
                if (vfs_write(fd, seed, 4) == 4) {
                    heap_get_stats(&used_before, NULL);
                    heap_test_fail_after(0);
                    int rc = vfs_write(fd, "MORE", 4);
                    heap_test_clear_failure();
                    heap_get_stats(&used_after, NULL);

                    char readback[4];
                    int rfd = vfs_open_mode(path, 0);
                    int n = rfd >= 0 ? vfs_read(rfd, readback, 4) : -1;
                    if (rfd >= 0) vfs_close(rfd);

                    if (rc == -1 && used_after == used_before && n == 4 &&
                        readback[0] == 's' && readback[1] == 'e' &&
                        readback[2] == 'e' && readback[3] == 'd') {
                        vfs_ok = 1;
                    }
                }
                vfs_close(fd);
            }
            vfs_unlink(path);
        }
        if (vfs_ok) {
            serial_puts("[memtest] heap fail_after vfs write rejected PASSED\n");
        } else {
            serial_puts("[memtest] heap fail_after vfs write rejected FAILED\n");
            failures++;
        }
    }

    /* Exec/ELF: the image buffer allocation. /bin/u0test is the packaged
     * program retained in the MEMORY_TEST archive. */
    {
        uint8_t* image = NULL;
        size_t image_size = 0;
        heap_get_stats(&used_before, NULL);
        heap_test_fail_after(0);
        int rc = elf_read_image("/bin/u0test", &image, &image_size);
        heap_test_clear_failure();
        heap_get_stats(&used_after, NULL);
        if (rc == 0 || image != NULL || image_size != 0 ||
            used_after != used_before) {
            serial_puts("[memtest] heap fail_after elf read rejected FAILED\n");
            if (image) free(image);
            failures++;
        } else {
            serial_puts("[memtest] heap fail_after elf read rejected PASSED\n");
        }
    }

    /* Allocation must still work after every injected failure. */
    void* probe = malloc(64);
    if (!probe) {
        serial_puts("[memtest] kernel heap failure-injection recovery FAILED\n");
        failures++;
    } else {
        free(probe);
        serial_puts("[memtest] kernel heap failure-injection recovery PASSED\n");
    }

    if (failures == 0) {
        serial_puts("[memtest] kernel heap failure injections PASSED\n");
    } else {
        serial_printf("[memtest] kernel heap failure injections FAILED (%d)\n",
                      failures);
    }
#else
    (void)0;
#endif
}
