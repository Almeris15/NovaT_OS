/* xHCI self-test (K2b).
 *
 * Phase 3 asserts the full class-driver path: controller bring-up, a hub with
 * a keyboard behind it, report-protocol HID input, a BOT/SCSI mass-storage
 * disk registered as `usb0`, and a read/write/verify cycle over the fixture's
 * scratch region. The host script injects keys, drives hotplug through the
 * QEMU monitor, verifies the shell still runs, and re-checks the fixture image
 * with scripts/python/create-storage-fixture.py --verify.
 *
 * Failures are reported as `[usbtest] ... FAIL` markers instead of aborting the
 * boot so the host script can show the serial log.
 */
#include <drivers/block.h>
#include <drivers/serial.h>
#include <drivers/usbmsc.h>
#include <drivers/usbtest.h>
#include <drivers/xhci.h>
#include <lib/string.h>

#define USBTEST_MIN_DEVICES        3   /* hub + keyboard + disk */
#define USBTEST_MIN_HID_KEYBOARDS  1
#define USBTEST_MIN_HUBS           1
#define USBTEST_MSC_NAME           "usb0"
#define USBTEST_SECTOR_SIZE        512u
#define USBTEST_SCRATCH_LBA        1024u
#define USBTEST_SCRATCH_SECTORS    16u
#define USBTEST_CHUNK_SECTORS      8u

#if defined(USB_TEST) && USB_TEST

static uint8_t usbtest_chunk[USBTEST_CHUNK_SECTORS * USBTEST_SECTOR_SIZE];

/* Build one sector of the fixture's scratch region. This mirrors
 * scratch_sector() in scripts/python/create-storage-fixture.py so the host can
 * verify the image byte-for-byte after the kernel writes it. */
static void usbtest_scratch_sector(uint32_t lba, uint8_t* sector) {
    memset(sector, 0, USBTEST_SECTOR_SIZE);
    memcpy(sector, "NOVATWR0", 8);
    sector[8] = (uint8_t)lba;
    sector[9] = (uint8_t)(lba >> 8);
    sector[10] = (uint8_t)(lba >> 16);
    sector[11] = (uint8_t)(lba >> 24);
    uint32_t inverted = ~lba;
    sector[12] = (uint8_t)inverted;
    sector[13] = (uint8_t)(inverted >> 8);
    sector[14] = (uint8_t)(inverted >> 16);
    sector[15] = (uint8_t)(inverted >> 24);
    for (uint32_t i = 16; i < USBTEST_SECTOR_SIZE; i++) {
        sector[i] = (uint8_t)(0xA5u ^ (lba * 31u) ^ i);
    }
}

static int usbtest_msc_read_only(void) {
    uint8_t sector[USBTEST_SECTOR_SIZE];
    if (block_read(USBTEST_MSC_NAME, 0, 1, sector) != 1) {
        serial_puts("[usbtest] FAIL: USB MSC read of LBA 0 failed\n");
        return -1;
    }
    if (memcmp(sector, "NOVATST0", 8) != 0) {
        serial_puts("[usbtest] FAIL: USB MSC fixture magic mismatch\n");
        return -1;
    }
    serial_puts("[usbtest] MSC read PASS\n");
    return 0;
}

static int usbtest_msc_write(void) {
    for (uint32_t chunk = 0; chunk < USBTEST_SCRATCH_SECTORS;
         chunk += USBTEST_CHUNK_SECTORS) {
        for (uint32_t i = 0; i < USBTEST_CHUNK_SECTORS; i++) {
            usbtest_scratch_sector(USBTEST_SCRATCH_LBA + chunk + i,
                                   usbtest_chunk +
                                   i * USBTEST_SECTOR_SIZE);
        }
        if (block_write(USBTEST_MSC_NAME, USBTEST_SCRATCH_LBA + chunk,
                        USBTEST_CHUNK_SECTORS, usbtest_chunk) !=
            (int)USBTEST_CHUNK_SECTORS) {
            serial_printf("[usbtest] FAIL: USB MSC write at LBA %u failed\n",
                          USBTEST_SCRATCH_LBA + chunk);
            return -1;
        }
    }

    if (block_sync(USBTEST_MSC_NAME) != 0) {
        serial_puts("[usbtest] FAIL: USB MSC synchronize cache failed\n");
        return -1;
    }
    serial_puts("[usbtest] MSC write PASS\n");
    return 0;
}

static int usbtest_msc_verify(void) {
    uint8_t expected[USBTEST_SECTOR_SIZE];

    for (uint32_t chunk = 0; chunk < USBTEST_SCRATCH_SECTORS;
         chunk += USBTEST_CHUNK_SECTORS) {
        if (block_read(USBTEST_MSC_NAME, USBTEST_SCRATCH_LBA + chunk,
                       USBTEST_CHUNK_SECTORS, usbtest_chunk) !=
            (int)USBTEST_CHUNK_SECTORS) {
            serial_printf("[usbtest] FAIL: USB MSC readback at LBA %u failed\n",
                          USBTEST_SCRATCH_LBA + chunk);
            return -1;
        }
        for (uint32_t i = 0; i < USBTEST_CHUNK_SECTORS; i++) {
            usbtest_scratch_sector(USBTEST_SCRATCH_LBA + chunk + i, expected);
            if (memcmp(usbtest_chunk + i * USBTEST_SECTOR_SIZE, expected,
                       USBTEST_SECTOR_SIZE) != 0) {
                serial_printf("[usbtest] FAIL: USB MSC scratch mismatch at "
                              "LBA %u\n", USBTEST_SCRATCH_LBA + chunk + i);
                return -1;
            }
        }
    }

    serial_puts("[usbtest] MSC scratch verify PASS\n");
    return 0;
}

void usbtest_run(void) {
    if (!xhci_ready()) {
        serial_puts("[usbtest] FAIL: no running xHCI controller\n");
        return;
    }
    serial_puts("[usbtest] controller probe PASS\n");

    int count = xhci_device_count();
    if (count < USBTEST_MIN_DEVICES) {
        serial_printf("[usbtest] FAIL: enumerated %d device(s), expected %d\n",
                      count, USBTEST_MIN_DEVICES);
        return;
    }
    serial_printf("[usbtest] enumeration PASS: %d device(s)\n", count);

    int hubs = xhci_hub_count();
    if (hubs < USBTEST_MIN_HUBS) {
        serial_printf("[usbtest] FAIL: %d hub(s), expected %d\n",
                      hubs, USBTEST_MIN_HUBS);
        return;
    }
    serial_printf("[usbtest] hub PASS: %d hub(s)\n", hubs);

    int keyboards = xhci_hid_keyboard_count();
    if (keyboards < USBTEST_MIN_HID_KEYBOARDS) {
        serial_printf("[usbtest] FAIL: %d HID keyboard(s), expected %d\n",
                      keyboards, USBTEST_MIN_HID_KEYBOARDS);
        return;
    }
    serial_printf("[usbtest] HID keyboard PASS: %d device(s)\n", keyboards);

    int report = xhci_hid_report_count();
    if (report < USBTEST_MIN_HID_KEYBOARDS) {
        serial_printf("[usbtest] FAIL: %d report-protocol keyboard(s), "
                      "expected %d\n", report, USBTEST_MIN_HID_KEYBOARDS);
        return;
    }
    serial_printf("[usbtest] HID report protocol PASS: %d keyboard(s)\n",
                  report);

    if (usbmsc_device_count() < 1) {
        serial_puts("[usbtest] FAIL: no USB mass-storage device\n");
        return;
    }

    uint64_t sectors = block_get_size(USBTEST_MSC_NAME);
    if (sectors == 0) {
        serial_puts("[usbtest] FAIL: USB mass-storage device not registered\n");
        return;
    }
    serial_printf("[usbtest] mass storage PASS: %s sectors=%u\n",
                  USBTEST_MSC_NAME, (unsigned int)(sectors & 0xFFFFFFFFu));

    if (usbtest_msc_read_only() != 0) return;
    if (usbtest_msc_write() != 0) return;
    if (usbtest_msc_verify() != 0) return;
}

#endif /* USB_TEST */
