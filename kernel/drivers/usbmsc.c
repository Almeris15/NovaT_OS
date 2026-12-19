/* USB mass-storage class driver (K2b).
 *
 * Implements the bulk-only transport (BOT) and the small SCSI command set
 * needed to expose a USB disk through the kernel block layer. The xHCI driver
 * supplies control and bulk transport callbacks, so this module contains no
 * controller state and no DMA management.
 *
 * Every command runs synchronously:
 *
 *     CBW (bulk OUT) -> optional data (bulk IN/OUT) -> CSW (bulk IN)
 *
 * The data stage is limited to one page (4096 bytes, eight 512-byte sectors)
 * because the transport copies through a single controller DMA page.
 */
#include <stdint.h>
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/serial.h>
#include <drivers/usb.h>
#include <drivers/usbmsc.h>
#include <lib/string.h>
#include <task/io_lock.h>

#define USBMSC_MAX_DEVICES   4
#define USBMSC_CHUNK_SECTORS 8u
#define USBMSC_SECTOR_SIZE   512u
#define USBMSC_INQUIRY_SIZE  36u

typedef struct {
    int in_use;
    usb_msc_transport_t transport;
    uint8_t interface;
    uint8_t ep_in;
    uint8_t ep_out;
    uint32_t tag;
    uint64_t sector_count;
    char name[BLOCK_NAME_MAX];
} usbmsc_dev_t;

static usbmsc_dev_t msc_devices[USBMSC_MAX_DEVICES];
static int msc_device_count;
static uint32_t next_device_index;
static uint8_t transfer_buffer[USBMSC_CHUNK_SECTORS * USBMSC_SECTOR_SIZE]
    __attribute__((aligned(16)));

static uint32_t read_be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void write_be32(uint8_t* p, uint32_t value) {
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static int msc_bot_reset(usbmsc_dev_t* m) {
    uint8_t request_type = (uint8_t)(USB_REQ_DIR_OUT | USB_REQ_TYPE_CLASS |
                                     USB_REQ_RECIP_INTERFACE);
    int result = m->transport.control(m->transport.ctx, request_type,
                                      USB_MSC_REQ_RESET, 0, m->interface,
                                      NULL, 0);
    if (result != 0) {
        serial_printf("[usbmsc] %s: reset request failed\n", m->name);
        return -1;
    }

    /* A failed command leaves either bulk endpoint halted. Clear both halt
     * conditions after the class reset; failures here are not fatal because
     * the endpoint may never have been halted in the first place. */
    request_type = (uint8_t)(USB_REQ_DIR_OUT | USB_REQ_TYPE_STANDARD |
                             USB_REQ_RECIP_ENDPOINT);
    (void)m->transport.control(m->transport.ctx, request_type,
                               USB_REQ_CLEAR_FEATURE,
                               USB_FEATURE_ENDPOINT_HALT, m->ep_in, NULL, 0);
    (void)m->transport.control(m->transport.ctx, request_type,
                               USB_REQ_CLEAR_FEATURE,
                               USB_FEATURE_ENDPOINT_HALT, m->ep_out, NULL, 0);
    return 0;
}

static int msc_command(usbmsc_dev_t* m, const uint8_t* cdb, uint8_t cdb_length,
                       int dir_in, void* data, uint32_t length) {
    usb_bot_cbw_t cbw;
    usb_bot_csw_t csw;

    memset(&cbw, 0, sizeof(cbw));
    cbw.signature = USB_BOT_CBW_SIGNATURE;
    cbw.tag = ++m->tag;
    cbw.data_length = length;
    cbw.flags = dir_in ? 0x80u : 0x00u;
    cbw.lun = 0;
    cbw.cdb_length = cdb_length;
    memcpy(cbw.cdb, cdb, cdb_length);

    int result = m->transport.bulk(m->transport.ctx, m->ep_out, &cbw,
                                   sizeof(cbw));
    if (result != (int)sizeof(cbw)) {
        serial_printf("[usbmsc] %s: CBW failed (%d)\n", m->name, result);
        return -1;
    }

    if (length != 0) {
        int ep = dir_in ? m->ep_in : m->ep_out;
        result = m->transport.bulk(m->transport.ctx, ep, data, length);
        if (result < 0 || (uint32_t)result != length) {
            serial_printf("[usbmsc] %s: data stage failed (%d/%u)\n",
                          m->name, result, length);
            (void)msc_bot_reset(m);
            return -1;
        }
    }

    memset(&csw, 0, sizeof(csw));
    result = m->transport.bulk(m->transport.ctx, m->ep_in, &csw,
                               sizeof(csw));
    if (result != (int)sizeof(csw)) {
        serial_printf("[usbmsc] %s: CSW failed (%d)\n", m->name, result);
        (void)msc_bot_reset(m);
        return -1;
    }
    if (csw.signature != USB_BOT_CSW_SIGNATURE || csw.tag != m->tag) {
        serial_printf("[usbmsc] %s: bad CSW signature/tag\n", m->name);
        (void)msc_bot_reset(m);
        return -1;
    }
    if (csw.status != USB_BOT_CSW_PASSED) {
        serial_printf("[usbmsc] %s: command %02x status %u\n", m->name,
                      cdb[0], csw.status);
        if (csw.status == USB_BOT_CSW_PHASE) (void)msc_bot_reset(m);
        return -1;
    }
    return 0;
}

static int msc_inquiry(usbmsc_dev_t* m) {
    uint8_t cdb[6];
    uint8_t response[USBMSC_INQUIRY_SIZE];
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = USB_SCSI_INQUIRY;
    cdb[4] = USBMSC_INQUIRY_SIZE;
    if (msc_command(m, cdb, sizeof(cdb), 1, response, sizeof(response)) != 0) {
        return -1;
    }
    /* Peripheral device type 0 is a direct-access block device. */
    if ((response[0] & 0x1Fu) != 0) {
        serial_printf("[usbmsc] %s: unsupported device type %u\n", m->name,
                      response[0] & 0x1Fu);
        return -1;
    }
    serial_printf("[usbmsc] %s: inquiry vendor='%.8s' product='%.16s'\n",
                  m->name, (const char*)&response[8], (const char*)&response[16]);
    return 0;
}

static int msc_test_unit_ready(usbmsc_dev_t* m) {
    uint8_t cdb[6];
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = USB_SCSI_TEST_UNIT_READY;
    return msc_command(m, cdb, sizeof(cdb), 0, NULL, 0);
}

/* Consume a pending unit-attention condition. A re-attached disk commonly
 * reports "medium may have changed" on its first TEST UNIT READY. */
static void msc_request_sense(usbmsc_dev_t* m) {
    uint8_t cdb[6];
    uint8_t response[18];
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = USB_SCSI_REQUEST_SENSE;
    cdb[4] = sizeof(response);
    (void)msc_command(m, cdb, sizeof(cdb), 1, response, sizeof(response));
}

static int msc_wait_ready(usbmsc_dev_t* m) {
    for (int attempt = 0; attempt < 10; attempt++) {
        if (msc_test_unit_ready(m) == 0) return 0;
        msc_request_sense(m);
    }
    return -1;
}

static int msc_read_capacity(usbmsc_dev_t* m, uint32_t* last_lba,
                             uint32_t* block_size) {
    uint8_t cdb[10];
    uint8_t response[8];
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = USB_SCSI_READ_CAPACITY_10;
    if (msc_command(m, cdb, sizeof(cdb), 1, response, sizeof(response)) != 0) {
        return -1;
    }
    *last_lba = read_be32(&response[0]);
    *block_size = read_be32(&response[4]);
    return 0;
}

static int msc_read_sectors(usbmsc_dev_t* m, uint32_t lba, uint16_t count,
                            void* buffer) {
    uint8_t cdb[10];
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = USB_SCSI_READ_10;
    write_be32(&cdb[2], lba);
    cdb[7] = (uint8_t)(count >> 8);
    cdb[8] = (uint8_t)count;
    return msc_command(m, cdb, sizeof(cdb), 1, buffer,
                       (uint32_t)count * USBMSC_SECTOR_SIZE);
}

static int msc_write_sectors(usbmsc_dev_t* m, uint32_t lba, uint16_t count,
                             const void* buffer) {
    uint8_t cdb[10];
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = USB_SCSI_WRITE_10;
    write_be32(&cdb[2], lba);
    cdb[7] = (uint8_t)(count >> 8);
    cdb[8] = (uint8_t)count;
    return msc_command(m, cdb, sizeof(cdb), 0, (void*)buffer,
                       (uint32_t)count * USBMSC_SECTOR_SIZE);
}

static int msc_synchronize(usbmsc_dev_t* m) {
    uint8_t cdb[10];
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = USB_SCSI_SYNCHRONIZE_CACHE_10;
    return msc_command(m, cdb, sizeof(cdb), 0, NULL, 0);
}

/* ------------------------------------------------------------------ */
/* Block-device operations                                             */
/* ------------------------------------------------------------------ */

static int msc_ops_read(void* ctx, uint32_t lba, uint16_t count,
                        void* buffer) {
    usbmsc_dev_t* m = (usbmsc_dev_t*)ctx;
    uint8_t* out = (uint8_t*)buffer;
    uint16_t done = 0;

    io_lock();
    while (done < count) {
        uint16_t chunk = (uint16_t)(count - done);
        if (chunk > USBMSC_CHUNK_SECTORS) chunk = USBMSC_CHUNK_SECTORS;
        if (msc_read_sectors(m, lba + done, chunk, transfer_buffer) != 0) {
            io_unlock();
            return -1;
        }
        memcpy(out + (uint32_t)done * USBMSC_SECTOR_SIZE, transfer_buffer,
               (uint32_t)chunk * USBMSC_SECTOR_SIZE);
        done = (uint16_t)(done + chunk);
    }
    io_unlock();
    return (int)count;
}

static int msc_ops_write(void* ctx, uint32_t lba, uint16_t count,
                         const void* buffer) {
    usbmsc_dev_t* m = (usbmsc_dev_t*)ctx;
    const uint8_t* in = (const uint8_t*)buffer;
    uint16_t done = 0;

    io_lock();
    while (done < count) {
        uint16_t chunk = (uint16_t)(count - done);
        if (chunk > USBMSC_CHUNK_SECTORS) chunk = USBMSC_CHUNK_SECTORS;
        memcpy(transfer_buffer, in + (uint32_t)done * USBMSC_SECTOR_SIZE,
               (uint32_t)chunk * USBMSC_SECTOR_SIZE);
        if (msc_write_sectors(m, lba + done, chunk, transfer_buffer) != 0) {
            io_unlock();
            return -1;
        }
        done = (uint16_t)(done + chunk);
    }
    io_unlock();
    return (int)count;
}

static uint64_t msc_ops_size(void* ctx) {
    return ((usbmsc_dev_t*)ctx)->sector_count;
}

static int msc_ops_sync(void* ctx) {
    io_lock();
    int rc = msc_synchronize((usbmsc_dev_t*)ctx);
    io_unlock();
    return rc;
}

static block_ops_t msc_block_ops = {
    .read = msc_ops_read,
    .write = msc_ops_write,
    .get_size = msc_ops_size,
    .sync = msc_ops_sync,
};

/* ------------------------------------------------------------------ */
/* Attach/detach                                                       */
/* ------------------------------------------------------------------ */

static usbmsc_dev_t* msc_alloc(void) {
    for (int i = 0; i < USBMSC_MAX_DEVICES; i++) {
        if (!msc_devices[i].in_use) {
            memset(&msc_devices[i], 0, sizeof(msc_devices[i]));
            return &msc_devices[i];
        }
    }
    return NULL;
}

#if defined(USB_TEST) && USB_TEST
static void msc_check_fixture(usbmsc_dev_t* m) {
    uint8_t buffer[USBMSC_SECTOR_SIZE];
    if (msc_ops_read(m, 0, 1, buffer) != 1) {
        serial_printf("[usbmsc] %s: fixture read FAIL\n", m->name);
        return;
    }
    if (memcmp(buffer, "NOVATST0", 8) == 0) {
        serial_printf("[usbmsc] %s: fixture magic PASS\n", m->name);
    } else {
        serial_printf("[usbmsc] %s: fixture magic FAIL\n", m->name);
    }
}
#endif

static void* usbmsc_attach_locked(const usb_msc_transport_t* transport,
                                  uint8_t interface, uint8_t ep_in,
                                  uint8_t ep_out) {
    if (!transport || !transport->control || !transport->bulk ||
        !transport->ctx || ep_in == 0 || ep_out == 0) {
        return NULL;
    }

    usbmsc_dev_t* m = msc_alloc();
    if (!m) {
        serial_puts("[usbmsc] device table full\n");
        return NULL;
    }

    m->transport = *transport;
    m->interface = interface;
    m->ep_in = ep_in;
    m->ep_out = ep_out;
    m->tag = 0;
    for (unsigned int i = 0; i < sizeof(m->name); i++) m->name[i] = '\0';
    {
        char suffix[12];
        uint32_t value = next_device_index++;
        int digits = 0;
        if (value == 0) suffix[digits++] = '0';
        while (value > 0 && digits < (int)sizeof(suffix)) {
            suffix[digits++] = (char)('0' + (value % 10));
            value /= 10;
        }
        m->name[0] = 'u';
        m->name[1] = 's';
        m->name[2] = 'b';
        for (int i = 0; i < digits; i++) {
            m->name[3 + i] = suffix[digits - 1 - i];
        }
    }

    if (msc_bot_reset(m) != 0) goto fail;
    if (msc_inquiry(m) != 0) {
        (void)msc_bot_reset(m);
        if (msc_inquiry(m) != 0) goto fail;
    }
    if (msc_wait_ready(m) != 0) goto fail;

    uint32_t last_lba = 0;
    uint32_t block_size = 0;
    if (msc_read_capacity(m, &last_lba, &block_size) != 0) goto fail;
    if (block_size != USBMSC_SECTOR_SIZE) {
        serial_printf("[usbmsc] %s: unsupported sector size %u\n", m->name,
                      block_size);
        goto fail;
    }

    m->sector_count = (uint64_t)last_lba + 1u;
    m->in_use = 1;
    if (block_register(m->name, &msc_block_ops, m, USBMSC_SECTOR_SIZE) != 0) {
        m->in_use = 0;
        goto fail;
    }

    msc_device_count++;
    serial_printf("[usbmsc] %s: ready sectors=%u\n", m->name,
                  (unsigned int)(m->sector_count & 0xFFFFFFFFu));
#if defined(USB_TEST) && USB_TEST
    msc_check_fixture(m);
#endif
    return m;

fail:
    serial_printf("[usbmsc] attach failed on interface %u\n", interface);
    memset(m, 0, sizeof(*m));
    return NULL;
}

void* usbmsc_attach(const usb_msc_transport_t* transport, uint8_t interface,
                    uint8_t ep_in, uint8_t ep_out) {
    io_lock();
    void* handle = usbmsc_attach_locked(transport, interface, ep_in, ep_out);
    io_unlock();
    return handle;
}

void usbmsc_detach(void* handle) {
    usbmsc_dev_t* m = (usbmsc_dev_t*)handle;
    if (!m || !m->in_use) return;

    io_lock();
    block_cache_invalidate(m->name);
    (void)block_unregister(m->name);
    serial_printf("[usbmsc] %s: detached\n", m->name);
    msc_device_count--;
    memset(m, 0, sizeof(*m));
    io_unlock();
}

int usbmsc_device_count(void) {
    return msc_device_count;
}
