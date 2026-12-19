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
#include <task/pipe.h>
#include <fs/vfs.h>
#include <exec/dynlink.h>
#include <exec/elf.h>
#include <mm/vma.h>
#include <mm/vmm.h>
#include <mm/paging.h>
#include <arch/x86_64/syscall.h>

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

    /* Heap fragmentation/leak accounting and arena integrity. */
    {
        heap_stats_t before, during, after, fragmented;
        heap_get_stats_ex(&before);
        void* a = malloc(32);
        void* b = malloc(64);
        void* c = malloc(128);
        heap_get_stats_ex(&during);
        int stats_ok = a && b && c &&
                       during.live_blocks == before.live_blocks + 3 &&
                       during.live_bytes == before.live_bytes + 32 + 64 + 128 &&
                       during.used_bytes >= before.used_bytes &&
                       heap_check_integrity() == 0;
        if (b) free(b);
        if (stats_ok) {
            heap_get_stats_ex(&fragmented);
            stats_ok = fragmented.live_blocks == before.live_blocks + 2 &&
                       fragmented.live_bytes ==
                           before.live_bytes + 32 + 128 &&
                       fragmented.free_blocks >= 2 &&
                       fragmented.largest_free_block >= 64;
        }
        if (a) free(a);
        if (c) free(c);
        heap_get_stats_ex(&after);
        if (stats_ok && after.live_blocks == before.live_blocks &&
            after.live_bytes == before.live_bytes &&
            heap_check_integrity() == 0) {
            serial_puts("[memtest] heap accounting/fragmentation PASSED\n");
        } else {
            serial_puts("[memtest] heap accounting/fragmentation FAILED\n");
            failures++;
        }
    }

    /* Debug/MEMORY_TEST canary detects a corrupt block without panicking. */
    if (heap_canary_enabled()) {
        void* probe_block = malloc(48);
        int canary_ok = probe_block != NULL && heap_check_integrity() == 0;
        if (canary_ok) {
            if (!heap_test_corrupt_canary(probe_block) ||
                heap_check_integrity() == 0) {
                canary_ok = 0;
            }
            /* Restore the canary and verify the arena is clean again. */
            heap_test_corrupt_canary(probe_block);
            if (heap_check_integrity() != 0) canary_ok = 0;
        }
        if (probe_block) free(probe_block);
        if (canary_ok) {
            serial_puts("[memtest] heap canary detection PASSED\n");
        } else {
            serial_puts("[memtest] heap canary detection FAILED\n");
            failures++;
        }
    } else {
        serial_puts("[memtest] heap canary detection SKIPPED\n");
    }

    /* VMA policy table: coalescing, partial split, protection split,
     * grow-down expansion, contiguous grow-down rule, and overlap rejection. */
    {
        vma_table_t table;
        vma_table_init(&table);
        int vma_ok = vma_count(&table) == 0;
        vma_ok = vma_ok &&
                 vma_add(&table, 0x100000, 0x101000, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, 0) == 0 &&
                 vma_add(&table, 0x101000, 0x102000,
                         PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, 0) == 0 &&
                 vma_add(&table, 0x102000, 0x103000,
                         PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, 0) == 0 &&
                 vma_count(&table) == 1;
        vma_ok = vma_ok &&
                 vma_remove_range(&table, 0x101000, 0x102000) == 0 &&
                 vma_count(&table) == 2 &&
                 !vma_range_overlaps(&table, 0x101000, 0x102000);
        /* Re-adding the hole coalesces both neighbors back into one VMA. */
        vma_ok = vma_ok &&
                 vma_add(&table, 0x101000, 0x102000,
                         PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, 0) == 0 &&
                 vma_count(&table) == 1;
        vma_ok = vma_ok &&
                 vma_protect_range(&table, 0x101000, 0x102000,
                                   PROT_READ) == 0 &&
                 vma_count(&table) == 3 &&
                 vma_find(&table, 0x100000)->prot ==
                     (PROT_READ | PROT_WRITE) &&
                 vma_find(&table, 0x101000)->prot == PROT_READ &&
                 vma_find(&table, 0x102000)->prot ==
                     (PROT_READ | PROT_WRITE);
        vma_ok = vma_ok &&
                 vma_add(&table, 0x102000, 0x103000, PROT_READ,
                         MAP_PRIVATE | MAP_ANONYMOUS, 0) != 0;
        vma_ok = vma_ok &&
                 vma_add(&table, 0x200000, 0x201000,
                         PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_GROWSDOWN,
                         0) == 0;
        vma_t* grow = vma_find_growdown(&table, 0x1FF000);
        vma_ok = vma_ok && grow != NULL &&
                 vma_expand_down(&table, grow, 0x1FF000) == 0 &&
                 grow->start == 0x1FF000 &&
                 vma_find(&table, 0x1FF000) == grow;
        /* Non-contiguous growth must not leave an unmapped hole in the VMA. */
        vma_ok = vma_ok &&
                 vma_expand_down(&table, grow, 0x1FD000) != 0;
        if (vma_ok) {
            serial_puts("[memtest] VMA split/merge/growdown table PASSED\n");
        } else {
            serial_puts("[memtest] VMA split/merge/growdown table FAILED\n");
            failures++;
        }
    }

    /* Page-table exhaustion policy: user-facing mappings are recoverable.
     * Inject failures while vmm_map_page builds the PDPT, PD, and PT for a
     * fresh user address; every failure must return -1 without leaking a
     * frame or leaving a half-built table behind. */
    {
        uint32_t free_before = paging_free_frames();
        page_table_t* pt = vmm_create_page_table();
        int pt_ok = pt != NULL;
        if (pt_ok) {
            const uint64_t test_vaddr = 0x8000000000ULL;
            uint32_t free_with_pt = paging_free_frames();
            for (int allocations = 0; allocations <= 2 && pt_ok; allocations++) {
                uint64_t leaf = paging_alloc_frame();
                if (!leaf) {
                    pt_ok = 0;
                    break;
                }
                paging_test_fail_after(allocations);
                int rc = vmm_map_page(pt, test_vaddr, leaf,
                                      PTE_PRESENT | PTE_WRITE | PTE_USER);
                paging_test_clear_failure();
                if (rc == 0 || paging_free_frame(leaf) != 0 ||
                    paging_free_frames() != free_with_pt) {
                    pt_ok = 0;
                }
            }
            if (pt_ok) {
                uint64_t leaf = paging_alloc_frame();
                if (!leaf ||
                    vmm_map_page(pt, test_vaddr, leaf,
                                 PTE_PRESENT | PTE_WRITE | PTE_USER) != 0) {
                    if (leaf) paging_free_frame(leaf);
                    pt_ok = 0;
                } else {
                    vmm_unmap_page(pt, test_vaddr);
                }
            }
            vmm_destroy_page_table(pt);
        }
        if (pt_ok && paging_free_frames() == free_before) {
            serial_puts("[memtest] page-table exhaustion recoverable PASSED\n");
        } else {
            serial_puts("[memtest] page-table exhaustion recoverable FAILED\n");
            failures++;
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

    /* VFS open/read: memfs metadata and read copies are static-table/stack
     * based, so an injected heap failure must not corrupt the open file or
     * strand accounting. Either a clean error or the normal result is safe. */
    {
        const char* path = "/mem/heapopen";
        static const char payload[] = "open-read";
        int vfs_ok = 0;
        vfs_unlink(path);
        if (vfs_create_mem(path, 0, VFS_TYPE_FILE | 0644) == 0) {
            int wfd = vfs_open_mode(path, 2);
            if (wfd >= 0 && vfs_write(wfd, payload, sizeof(payload) - 1) ==
                                (int)(sizeof(payload) - 1)) {
                vfs_close(wfd);
                char readback[sizeof(payload)];
                heap_get_stats(&used_before, NULL);
                heap_test_fail_after(0);
                int ofd = vfs_open_mode(path, 0);
                int n = ofd >= 0 ? vfs_read(ofd, readback,
                                            sizeof(payload) - 1) : -1;
                if (ofd >= 0) vfs_close(ofd);
                heap_test_clear_failure();
                heap_get_stats(&used_after, NULL);
                if (used_after == used_before &&
                    ((ofd < 0 && n < 0) ||
                     (n == (int)(sizeof(payload) - 1) &&
                      readback[0] == payload[0] &&
                      readback[n - 1] == payload[n - 1]))) {
                    vfs_ok = 1;
                }
            } else if (wfd >= 0) {
                vfs_close(wfd);
            }
            vfs_unlink(path);
        }
        if (vfs_ok) {
            serial_puts("[memtest] heap fail_after vfs open/read safe PASSED\n");
        } else {
            serial_puts("[memtest] heap fail_after vfs open/read safe FAILED\n");
            failures++;
        }
    }

    /* Pipe creation uses a static table; injection must leave the pipe
     * usable/closeable and heap accounting intact. */
    {
        heap_get_stats(&used_before, NULL);
        heap_test_fail_after(0);
        int write_fd = -1;
        int read_fd = pipe_create(&write_fd);
        heap_test_clear_failure();
        heap_get_stats(&used_after, NULL);
        int pipe_ok = used_after == used_before;
        if (read_fd >= 0 && write_fd >= 0) {
            const char byte = 'p';
            char got = 0;
            if (vfs_write(write_fd, &byte, 1) != 1 ||
                vfs_read(read_fd, &got, 1) != 1 || got != 'p') {
                pipe_ok = 0;
            }
            vfs_close(read_fd);
            vfs_close(write_fd);
        } else {
            pipe_ok = 0;
        }
        if (pipe_ok) {
            serial_puts("[memtest] heap fail_after pipe creation safe PASSED\n");
        } else {
            serial_puts("[memtest] heap fail_after pipe creation safe FAILED\n");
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

    /* Exec loader path: allocate a user address space, inject OOM in the
     * image read inside elf_load_with_args_env, and require the load to fail
     * without mapping user pages or leaking heap/task resources. */
    {
        heap_stats_t stats_before, stats_after;
        heap_get_stats_ex(&stats_before);
        task_t* exec_task = task_create("heap-oom-exec");
        int exec_ok = exec_task != NULL;
        if (exec_ok && task_set_usermode(exec_task) != 0) exec_ok = 0;
        if (exec_ok) {
            uint64_t entry = 0;
            heap_test_fail_after(0);
            int rc = elf_load_with_args_env("/bin/u0test", exec_task, &entry,
                                            0, NULL, 0, NULL);
            heap_test_clear_failure();
            exec_ok = rc != 0 && entry == 0 &&
                      !vmm_is_user_accessible(
                          (page_table_t*)exec_task->page_table, 0x400000);
        }
        if (exec_task) task_delete(exec_task->pid);
        heap_get_stats_ex(&stats_after);
        if (exec_ok &&
            stats_after.used_bytes == stats_before.used_bytes &&
            stats_after.live_blocks == stats_before.live_blocks &&
            stats_after.live_bytes == stats_before.live_bytes) {
            serial_puts("[memtest] heap fail_after exec load rollback PASSED\n");
        } else {
            serial_puts("[memtest] heap fail_after exec load rollback FAILED\n");
            failures++;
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
