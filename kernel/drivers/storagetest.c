/* Storage transport self-test (K2a).
 *
 * Runs only in the STORAGE_TEST profile. A deterministic fixture image is
 * attached as a second disk. The test locates it by magic, then exercises ATA
 * PIO, ATA bus-master DMA or AHCI, and the block cache. Failures are reported
 * as markers so the host script can fail the gate without parsing panics.
 */
#include <stdint.h>
#include <drivers/ahci.h>
#include <drivers/ata.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <drivers/storagetest.h>
#include <mm/heap.h>
#include <lib/string.h>

#if defined(STORAGE_TEST) && STORAGE_TEST

#define FIXTURE_MAGIC       "NOVATST0"
#define WRITE_MAGIC         "NOVATWR0"
#define FIXTURE_SCRATCH_LBA 1024u
#define FIXTURE_SCRATCH_LEN 16u
#define FIXTURE_CACHE_LBA   1032u
#define CHUNK_TEST_LBA      256u
#define CHUNK_TEST_SECTORS  300u

static void fixture_sector(uint32_t lba, uint8_t* out) {
    memset(out, 0, 512);
    memcpy(out, FIXTURE_MAGIC, 8);
    out[8] = (uint8_t)(lba & 0xFF);
    out[9] = (uint8_t)((lba >> 8) & 0xFF);
    out[10] = (uint8_t)((lba >> 16) & 0xFF);
    out[11] = (uint8_t)((lba >> 24) & 0xFF);
    uint32_t inv = ~lba;
    out[12] = (uint8_t)(inv & 0xFF);
    out[13] = (uint8_t)((inv >> 8) & 0xFF);
    out[14] = (uint8_t)((inv >> 16) & 0xFF);
    out[15] = (uint8_t)((inv >> 24) & 0xFF);
    for (int i = 16; i < 512; i++) {
        out[i] = (uint8_t)((lba * 7u) + (uint32_t)i * 13u);
    }
}

static void scratch_sector(uint32_t lba, uint8_t* out) {
    memset(out, 0, 512);
    memcpy(out, WRITE_MAGIC, 8);
    out[8] = (uint8_t)(lba & 0xFF);
    out[9] = (uint8_t)((lba >> 8) & 0xFF);
    out[10] = (uint8_t)((lba >> 16) & 0xFF);
    out[11] = (uint8_t)((lba >> 24) & 0xFF);
    uint32_t inv = ~lba;
    out[12] = (uint8_t)(inv & 0xFF);
    out[13] = (uint8_t)((inv >> 8) & 0xFF);
    out[14] = (uint8_t)((inv >> 16) & 0xFF);
    out[15] = (uint8_t)((inv >> 24) & 0xFF);
    for (int i = 16; i < 512; i++) {
        out[i] = (uint8_t)(0xA5u ^ (lba * 31u) ^ (uint32_t)i);
    }
}

static int check_fixture_buffer(const uint8_t* buffer, uint32_t lba, uint16_t count) {
    uint8_t expected[512];
    for (uint16_t sector = 0; sector < count; sector++) {
        fixture_sector(lba + sector, expected);
        if (memcmp(buffer + (uint32_t)sector * 512U, expected, 512) != 0) {
            serial_printf("[storagetest] pattern mismatch lba=%u\n", lba + sector);
            return -1;
        }
    }
    return 0;
}

static int check_scratch_buffer(const uint8_t* buffer, uint32_t lba, uint16_t count) {
    uint8_t expected[512];
    for (uint16_t sector = 0; sector < count; sector++) {
        scratch_sector(lba + sector, expected);
        if (memcmp(buffer + (uint32_t)sector * 512U, expected, 512) != 0) {
            serial_printf("[storagetest] scratch mismatch lba=%u\n", lba + sector);
            return -1;
        }
    }
    return 0;
}

static int test_cache(const char* device, int* failures) {
    uint8_t old_sector[512];
    uint8_t new_sector[512];
    uint8_t buffer[512];
    uint8_t direct[512];
    uint32_t hits0 = 0, misses0 = 0, dirty0 = 0;
    uint32_t hits1 = 0, misses1 = 0, dirty1 = 0;

    block_cache_invalidate(device);

    /* Miss then hit. */
    block_cache_get_stats(&hits0, &misses0, &dirty0);
    if (block_cache_read(device, FIXTURE_CACHE_LBA, buffer) != 512 ||
        block_cache_read(device, FIXTURE_CACHE_LBA, buffer) != 512) {
        serial_puts("[storagetest] cache hit FAIL\n");
        (*failures)++;
        return -1;
    }
    block_cache_get_stats(&hits1, &misses1, &dirty1);
    if (hits1 <= hits0 || misses1 <= misses0) {
        serial_puts("[storagetest] cache stats FAIL\n");
        (*failures)++;
    } else {
        serial_puts("[storagetest] cache hit PASS\n");
    }

    /* Cached data must survive a direct device write; invalidate must refresh. */
    block_cache_invalidate(device);
    if (block_read(device, FIXTURE_CACHE_LBA, 1, old_sector) != 1) {
        serial_puts("[storagetest] cache invalidate FAIL\n");
        (*failures)++;
        return -1;
    }
    scratch_sector(FIXTURE_CACHE_LBA, new_sector);
    block_cache_invalidate(device);
    if (block_cache_read(device, FIXTURE_CACHE_LBA, buffer) != 512 ||
        block_write(device, FIXTURE_CACHE_LBA, 1, new_sector) != 1 ||
        block_cache_read(device, FIXTURE_CACHE_LBA, buffer) != 512 ||
        memcmp(buffer, old_sector, 512) != 0) {
        serial_puts("[storagetest] cache invalidate FAIL\n");
        (*failures)++;
    } else {
        block_cache_invalidate(device);
        if (block_cache_read(device, FIXTURE_CACHE_LBA, buffer) != 512 ||
            memcmp(buffer, new_sector, 512) != 0) {
            serial_puts("[storagetest] cache invalidate FAIL\n");
            (*failures)++;
        } else {
            serial_puts("[storagetest] cache invalidate PASS\n");
        }
    }
    block_write(device, FIXTURE_CACHE_LBA, 1, old_sector);

    /* Dirty write is not visible to a direct read until sync. */
    block_cache_invalidate(device);
    if (block_write(device, FIXTURE_CACHE_LBA, 1, old_sector) != 1 ||
        block_cache_write(device, FIXTURE_CACHE_LBA, new_sector) != 512 ||
        block_read(device, FIXTURE_CACHE_LBA, 1, direct) != 1 ||
        memcmp(direct, old_sector, 512) != 0) {
        serial_puts("[storagetest] cache dirty writeback FAIL\n");
        (*failures)++;
    } else {
        block_cache_sync(device);
        if (block_read(device, FIXTURE_CACHE_LBA, 1, direct) != 1 ||
            memcmp(direct, new_sector, 512) != 0) {
            serial_puts("[storagetest] cache dirty writeback FAIL\n");
            (*failures)++;
        } else {
            serial_puts("[storagetest] cache dirty writeback PASS\n");
        }
    }
    block_write(device, FIXTURE_CACHE_LBA, 1, old_sector);

    /* Eviction: touch more sectors than the cache can hold. */
    block_cache_invalidate(device);
    if (block_cache_read(device, 1, buffer) != 512) {
        serial_puts("[storagetest] cache eviction FAIL\n");
        (*failures)++;
    } else {
        for (uint32_t lba = 2; lba <= BLOCK_CACHE_SIZE + 8u; lba++) {
            if (block_cache_read(device, lba, buffer) != 512) {
                serial_puts("[storagetest] cache eviction FAIL\n");
                (*failures)++;
                break;
            }
        }
        block_cache_get_stats(&hits0, &misses0, &dirty0);
        if (block_cache_read(device, 1, buffer) != 512) {
            serial_puts("[storagetest] cache eviction FAIL\n");
            (*failures)++;
        } else {
            block_cache_get_stats(&hits1, &misses1, &dirty1);
            if (misses1 <= misses0) {
                serial_puts("[storagetest] cache eviction FAIL\n");
                (*failures)++;
            } else {
                serial_puts("[storagetest] cache eviction PASS\n");
            }
        }
    }

    /* A dirty victim must be written back when it is evicted. */
    block_cache_invalidate(device);
    if (block_write(device, FIXTURE_CACHE_LBA, 1, old_sector) != 1 ||
        block_cache_write(device, FIXTURE_CACHE_LBA, new_sector) != 512) {
        serial_puts("[storagetest] cache dirty eviction FAIL\n");
        (*failures)++;
    } else {
        for (uint32_t lba = 2; lba <= BLOCK_CACHE_SIZE + 8u; lba++) {
            block_cache_read(device, lba, buffer);
        }
        if (block_read(device, FIXTURE_CACHE_LBA, 1, direct) != 1 ||
            memcmp(direct, new_sector, 512) != 0) {
            serial_puts("[storagetest] cache dirty eviction FAIL\n");
            (*failures)++;
        } else {
            serial_puts("[storagetest] cache dirty eviction PASS\n");
        }
    }
    block_write(device, FIXTURE_CACHE_LBA, 1, old_sector);
    block_cache_invalidate(device);

    return 0;
}

static void write_scratch_buffer(uint8_t* buffer) {
    for (uint16_t sector = 0; sector < FIXTURE_SCRATCH_LEN; sector++) {
        scratch_sector(FIXTURE_SCRATCH_LBA + sector, buffer + (uint32_t)sector * 512U);
    }
}

static int test_ata(int index, int* failures) {
    static uint8_t aligned[16384] __attribute__((aligned(4096)));
    static uint8_t compare[16384] __attribute__((aligned(4096)));
    uint8_t sector[512];
    uint8_t* heap = (uint8_t*)malloc(16384 + 512);
    if (!heap) {
        serial_puts("[storagetest] heap allocation FAIL\n");
        (*failures)++;
        return -1;
    }

    /* PIO single-sector and multi-sector reads. */
    int ok = 1;
    for (uint32_t lba = 1; lba <= 8; lba++) {
        if (ata_read_pio(index, lba, 1, sector) != 1 ||
            check_fixture_buffer(sector, lba, 1) != 0) {
            ok = 0;
        }
    }
    if (ata_read_pio(index, 16, 16, aligned) != 16 ||
        check_fixture_buffer(aligned, 16, 16) != 0) {
        ok = 0;
    }
    if (ata_read_pio(index, 32, 8, heap + 3) != 8 ||
        check_fixture_buffer(heap + 3, 32, 8) != 0) {
        ok = 0;
    }
    if (ok) {
        serial_puts("[storagetest] pio read PASS\n");
    } else {
        serial_puts("[storagetest] pio read FAIL\n");
        (*failures)++;
    }

    /* PIO write, flush, read back. */
    write_scratch_buffer(aligned);
    if (ata_write_pio(index, FIXTURE_SCRATCH_LBA, FIXTURE_SCRATCH_LEN, aligned) !=
            (int)FIXTURE_SCRATCH_LEN ||
        ata_flush(index) != 0 ||
        ata_read_pio(index, FIXTURE_SCRATCH_LBA, FIXTURE_SCRATCH_LEN, compare) !=
            (int)FIXTURE_SCRATCH_LEN ||
        check_scratch_buffer(compare, FIXTURE_SCRATCH_LBA, FIXTURE_SCRATCH_LEN) != 0) {
        serial_puts("[storagetest] pio write FAIL\n");
        (*failures)++;
    } else {
        serial_puts("[storagetest] pio write PASS\n");
    }

    /* Bus-master DMA read, including a multi-page and an unaligned buffer. */
    ok = 1;
    if (ata_read_dma(index, 16, 16, aligned) != 16 ||
        check_fixture_buffer(aligned, 16, 16) != 0) {
        ok = 0;
    }
    if (ata_read_dma(index, 64, 32, compare) != 32 ||
        check_fixture_buffer(compare, 64, 32) != 0) {
        ok = 0;
    }
    if (ata_read_dma(index, 96, 8, heap + 3) != 8 ||
        check_fixture_buffer(heap + 3, 96, 8) != 0) {
        ok = 0;
    }
    if (ok) {
        serial_puts("[storagetest] dma read PASS\n");
    } else {
        serial_puts("[storagetest] dma read FAIL\n");
        (*failures)++;
    }

    /* A >256-sector read is split by ata_transfer_chunks(); verify the
     * driver, not just the single-command path above. */
    uint8_t* chunk = (uint8_t*)malloc((uint32_t)CHUNK_TEST_SECTORS * 512U);
    if (!chunk) {
        serial_puts("[storagetest] chunk read FAIL\n");
        (*failures)++;
    } else {
        if (ata_read_sectors(index, CHUNK_TEST_LBA, CHUNK_TEST_SECTORS, chunk) !=
                (int)CHUNK_TEST_SECTORS ||
            check_fixture_buffer(chunk, CHUNK_TEST_LBA, CHUNK_TEST_SECTORS) != 0) {
            serial_puts("[storagetest] chunk read FAIL\n");
            (*failures)++;
        } else {
            serial_puts("[storagetest] chunk read PASS\n");
        }
        free(chunk);
    }

    /* DMA write, flush, read back through PIO. */
    write_scratch_buffer(aligned);
    if (ata_write_dma(index, FIXTURE_SCRATCH_LBA, FIXTURE_SCRATCH_LEN, aligned) !=
            (int)FIXTURE_SCRATCH_LEN ||
        ata_flush(index) != 0 ||
        ata_read_pio(index, FIXTURE_SCRATCH_LBA, FIXTURE_SCRATCH_LEN, compare) !=
            (int)FIXTURE_SCRATCH_LEN ||
        check_scratch_buffer(compare, FIXTURE_SCRATCH_LBA, FIXTURE_SCRATCH_LEN) != 0) {
        serial_puts("[storagetest] dma write FAIL\n");
        (*failures)++;
    } else {
        serial_puts("[storagetest] dma write PASS\n");
    }

    free(heap);
    return 0;
}

static int test_ahci(int index, int* failures) {
    static uint8_t aligned[16384] __attribute__((aligned(4096)));
    static uint8_t compare[16384] __attribute__((aligned(4096)));
    uint8_t* heap = (uint8_t*)malloc(16384 + 512);
    if (!heap) {
        serial_puts("[storagetest] heap allocation FAIL\n");
        (*failures)++;
        return -1;
    }

    int ok = 1;
    if (ahci_read(index, 1, 16, aligned) != 16 ||
        check_fixture_buffer(aligned, 1, 16) != 0) {
        ok = 0;
    }
    if (ahci_read(index, 64, 32, compare) != 32 ||
        check_fixture_buffer(compare, 64, 32) != 0) {
        ok = 0;
    }
    if (ahci_read(index, 96, 8, heap + 3) != 8 ||
        check_fixture_buffer(heap + 3, 96, 8) != 0) {
        ok = 0;
    }
    if (ok) {
        serial_puts("[storagetest] ahci read PASS\n");
    } else {
        serial_puts("[storagetest] ahci read FAIL\n");
        (*failures)++;
    }

    /* A >256-sector read is split by ahci_transfer(); verify the command
     * chunking rather than only the single-command path above. */
    uint8_t* chunk = (uint8_t*)malloc((uint32_t)CHUNK_TEST_SECTORS * 512U);
    if (!chunk) {
        serial_puts("[storagetest] chunk read FAIL\n");
        (*failures)++;
    } else {
        if (ahci_read(index, CHUNK_TEST_LBA, CHUNK_TEST_SECTORS, chunk) !=
                (int)CHUNK_TEST_SECTORS ||
            check_fixture_buffer(chunk, CHUNK_TEST_LBA, CHUNK_TEST_SECTORS) != 0) {
            serial_puts("[storagetest] chunk read FAIL\n");
            (*failures)++;
        } else {
            serial_puts("[storagetest] chunk read PASS\n");
        }
        free(chunk);
    }

    write_scratch_buffer(aligned);
    if (ahci_write(index, FIXTURE_SCRATCH_LBA, FIXTURE_SCRATCH_LEN, aligned) !=
            (int)FIXTURE_SCRATCH_LEN ||
        ahci_flush(index) != 0 ||
        ahci_read(index, FIXTURE_SCRATCH_LBA, FIXTURE_SCRATCH_LEN, compare) !=
            (int)FIXTURE_SCRATCH_LEN ||
        check_scratch_buffer(compare, FIXTURE_SCRATCH_LBA, FIXTURE_SCRATCH_LEN) != 0) {
        serial_puts("[storagetest] ahci write FAIL\n");
        (*failures)++;
    } else {
        serial_puts("[storagetest] ahci write PASS\n");
    }

    free(heap);
    return 0;
}

void storage_selftest(void) {
    serial_puts("[storagetest] start\n");

    char fixture[BLOCK_NAME_MAX];
    uint8_t buffer[512];
    int found = 0;
    int count = block_get_count();

    for (int i = 0; i < count; i++) {
        const char* name = block_get_name(i);
        if (!name) continue;
        memset(buffer, 0, sizeof(buffer));
        if (block_read(name, 0, 1, buffer) == 1 &&
            memcmp(buffer, FIXTURE_MAGIC, 8) == 0) {
            strncpy(fixture, name, sizeof(fixture) - 1);
            fixture[sizeof(fixture) - 1] = '\0';
            found = 1;
            break;
        }
    }

    if (!found) {
        serial_puts("[storagetest] fixture not found FAIL\n");
        return;
    }

    serial_printf("[storagetest] fixture found name=%s\n", fixture);

    int failures = 0;
    int transport_found = 0;

    for (int i = 0; i < ata_get_drive_count(); i++) {
        const char* name = ata_get_drive_name(i);
        if (name && strcmp(name, fixture) == 0) {
            serial_puts("[storagetest] transport=ata\n");
            test_ata(i, &failures);
            transport_found = 1;
            break;
        }
    }

    if (!transport_found) {
        for (int i = 0; i < ahci_get_port_count(); i++) {
            const char* name = ahci_get_port_name(i);
            if (name && strcmp(name, fixture) == 0) {
                serial_puts("[storagetest] transport=ahci\n");
                test_ahci(i, &failures);
                transport_found = 1;
                break;
            }
        }
    }

    if (!transport_found) {
        serial_puts("[storagetest] transport not found FAIL\n");
        failures++;
    }

    test_cache(fixture, &failures);

    if (failures == 0) {
        serial_puts("[storagetest] PASS\n");
    } else {
        serial_printf("[storagetest] FAIL failures=%d\n", failures);
    }
}

#else
void storage_selftest(void) {
}
#endif
