/* xHCI host-controller driver (K2b).
 *
 * Brings the controller up, runs the command and event rings, enumerates
 * root-port devices and devices behind USB 2.0 hubs, and drives the class
 * drivers: a HID keyboard (boot or report protocol) and BOT/SCSI mass storage.
 *
 * Everything is polled. The controller's interrupt enable stays clear, the
 * interrupter's IE bit is cleared, and events are drained from the event ring
 * by command/transfer waiters. That matches the rest of the boot path, which
 * still masks every IRQ except IRQ0/IRQ1.
 *
 * Root-port disconnect/connect events and hub port changes are handled from
 * xhci_poll(), which the shell reaches through the keyboard poll hook. Devices
 * behind a hub are addressed with a route string and, when a full/low-speed
 * device sits behind a high-speed hub, the hub's TT slot/port.
 *
 * DMA buffers come from paging_alloc_frame() and are accessed through the
 * direct-map alias at KERNEL_BASE + phys, so no identity mapping is added to
 * the user half. MMIO is mapped uncached at the same alias.
 */
#include <drivers/keyboard.h>
#include <drivers/pci.h>
#include <drivers/serial.h>
#include <drivers/usb.h>
#include <drivers/usbhid.h>
#include <task/io_lock.h>
#include <drivers/usbmsc.h>
#include <drivers/xhci.h>
#include <mm/paging.h>
#include <mm/vmm.h>
#include <lib/string.h>

#define XHCI_MMIO_PAGES       16          /* 64 KiB covers the register file */
#define XHCI_CMD_TRBS         64          /* including the link TRB */
#define XHCI_EVT_TRBS         64
#define XHCI_EP0_TRBS         16          /* including the link TRB */
#define XHCI_HID_TRBS         16          /* including the link TRB */
#define XHCI_BULK_TRBS        16          /* including the link TRB */
#define XHCI_HID_REPORT_SIZE  8           /* boot-protocol keyboard report */
#define XHCI_MAX_DEVICES      16
#define XHCI_MAX_SCRATCHPADS  64
#define XHCI_MAX_TIER         6
#define XHCI_HUB_DESC_SIZE    16

#define XHCI_CMD_TIMEOUT      2000000
#define XHCI_RESET_TIMEOUT    1000000
#define XHCI_PORT_TIMEOUT     2000000
#define XHCI_ATTACH_POLLS     20000
#define XHCI_HUB_POLL_MASK    0x3FFu
#define XHCI_POLL_ROUNDS      8

typedef struct {
    xhci_trb_t *trbs;
    uint64_t phys;
    uint8_t enqueue;
    uint8_t cycle;
    uint8_t count;   /* TRBs in the segment, including the link TRB */
} xhci_ring_t;

typedef struct {
    int in_use;
    uint8_t slot;
    uint8_t root_port;
    uint32_t route;
    uint8_t speed;
    uint8_t parent_slot;
    uint8_t parent_port;
    uint8_t parent_speed;
    uint8_t tier;
    uint16_t ep0_mps;
    xhci_ring_t ep0_ring;
    uint64_t desc_phys;
    uint8_t *desc;
    usb_device_descriptor_t device_desc;
    uint8_t num_interfaces;
    uint8_t config_value;

    /* HID keyboard, if this device has one. */
    int hid;
    int hid_counted;
    uint8_t hid_interface;
    uint8_t hid_ep_addr;
    uint8_t hid_dci;
    uint16_t hid_mps;
    uint8_t hid_interval;
    uint8_t hid_xfer_len;
    uint8_t hid_report_protocol;
    uint16_t hid_report_desc_len;
    usbhid_report_layout_t hid_layout;
    xhci_ring_t hid_ring;
    uint64_t hid_buf_phys;
    uint8_t* hid_buf;
    int hid_armed;

    /* Bulk endpoints for mass storage. */
    int msc;
    uint8_t msc_interface;
    uint8_t msc_ep_in;
    uint8_t msc_ep_out;
    uint8_t msc_in_dci;
    uint8_t msc_out_dci;
    uint16_t msc_in_mps;
    uint16_t msc_out_mps;
    xhci_ring_t msc_in_ring;
    xhci_ring_t msc_out_ring;
    uint64_t msc_in_buf_phys;
    uint64_t msc_out_buf_phys;
    uint8_t* msc_in_buf;
    uint8_t* msc_out_buf;
    void* msc_ctx;

    /* Hub, if this device is one. */
    int hub;
    int hub_ready;
    uint8_t hub_interface;
    uint8_t hub_ports;
} xhci_device_t;

typedef struct {
    volatile uint32_t *mmio;
    uint32_t caplen;
    uint32_t db_off;
    uint32_t rt_off;
    uint8_t max_slots;
    uint8_t max_ports;
    uint8_t csz;
    uint8_t running;

    uint64_t dcbaa_phys;
    uint64_t *dcbaa;

    xhci_ring_t cmd_ring;
    uint64_t cmd_ring_phys;

    uint64_t evt_ring_phys;
    xhci_trb_t *evt_ring;
    uint8_t evt_dequeue;
    uint8_t evt_cycle;

    uint64_t erst_phys;
    xhci_erst_entry_t *erst;

    uint64_t ctx_phys;
    uint8_t *ctx;

    uint64_t scratchpad_array_phys;
    uint64_t *scratchpad_array;
    uint8_t scratchpad_count;
} xhci_state_t;

typedef struct {
    uint8_t dci;
    uint8_t type;
    uint8_t interval;
    uint16_t mps;
    uint64_t dequeue;
} xhci_ep_cfg_t;

static xhci_state_t xhci;
static xhci_device_t devices[XHCI_MAX_DEVICES];
static int controller_found;
static int device_count;
static int hid_keyboard_count;
static int hid_report_count;
static int hub_count;
static uint32_t pending_port_changes;
/* Last connection state per root port (index 1..max_ports). Used to ignore
 * stale port-status-change events left over from the initial scan. */
static uint8_t port_connected[XHCI_MAX_PORTS + 1];
static uint32_t hub_poll_ticks;

/* Guards xhci_poll() against re-entry if a timer IRQ preempts a poll and the
 * resumed task polls again. The driver is cooperative and single-threaded. */
static int poll_active;

/* Forward declarations for helpers that are mutually recursive through the
 * command/event path and hub enumeration. */
static int xhci_command(uint32_t param_lo, uint32_t param_hi, uint32_t type,
                        uint8_t slot, uint8_t expected_slot,
                        uint8_t* slot_out);
static int xhci_get_descriptor(xhci_device_t* dev, uint8_t type,
                               uint8_t index, uint16_t length);
static int xhci_hid_submit(xhci_device_t* dev);
static int xhci_enumerate_device(uint8_t root_port, uint8_t speed,
                                 uint32_t route, uint8_t parent_slot,
                                 uint8_t parent_port, uint8_t parent_speed,
                                 uint8_t tier, xhci_device_t** out);
static void xhci_device_release(xhci_device_t* dev);
static void xhci_hub_check_ports(xhci_device_t* hub);

/* ------------------------------------------------------------------ */
/* Register and DMA helpers                                            */
/* ------------------------------------------------------------------ */

static void xhci_barrier(void) {
    __asm__ __volatile__("mfence" ::: "memory");
}

static void xhci_pause(void) {
    __asm__ __volatile__("pause");
}

static void xhci_delay(uint32_t iterations) {
    for (uint32_t i = 0; i < iterations; i++) xhci_pause();
}

static uint32_t xhci_read32(uint32_t off) {
    return xhci.mmio[off / 4u];
}

static void xhci_write32(uint32_t off, uint32_t value) {
    xhci.mmio[off / 4u] = value;
    xhci_barrier();
}

static void xhci_write64(uint32_t off, uint64_t value) {
    xhci_write32(off, (uint32_t)value);
    xhci_write32(off + 4u, (uint32_t)(value >> 32));
}

static void xhci_doorbell(uint32_t target, uint32_t value) {
    xhci.mmio[(xhci.db_off + target * 4u) / 4u] = value;
    xhci_barrier();
}

/* Physical address of a buffer in the direct map (or an identity-mapped
 * low kernel buffer). */
static uint64_t xhci_dma_phys(const void* ptr) {
    uint64_t va = (uint64_t)(uintptr_t)ptr;
    if (va >= KERNEL_BASE) return va - KERNEL_BASE;
    return va;
}

static void* xhci_alloc_page(uint64_t* phys_out) {
    uint64_t phys = paging_alloc_frame();
    if (!phys) return NULL;
    void* virt = (void*)(uintptr_t)(phys + KERNEL_BASE);
    memset(virt, 0, XHCI_PAGE_SIZE);
    *phys_out = phys;
    return virt;
}

static int xhci_wait_clear(uint32_t off, uint32_t mask, uint32_t timeout) {
    for (uint32_t i = 0; i < timeout; i++) {
        if ((xhci_read32(off) & mask) == 0) return 0;
        xhci_pause();
    }
    return -1;
}

static int xhci_wait_set(uint32_t off, uint32_t mask, uint32_t timeout) {
    for (uint32_t i = 0; i < timeout; i++) {
        if ((xhci_read32(off) & mask) != 0) return 0;
        xhci_pause();
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* Command and event rings                                             */
/* ------------------------------------------------------------------ */

static void xhci_ring_init(xhci_ring_t* ring, xhci_trb_t* trbs, uint64_t phys,
                           uint8_t count) {
    ring->trbs = trbs;
    ring->phys = phys;
    ring->enqueue = 0;
    ring->cycle = 1;
    ring->count = count;
}

static int xhci_ring_alloc(xhci_ring_t* ring, uint8_t count) {
    uint64_t phys = 0;
    xhci_trb_t* trbs = (xhci_trb_t*)xhci_alloc_page(&phys);
    if (!trbs) return -1;
    xhci_ring_init(ring, trbs, phys, count);
    return 0;
}

static void xhci_ring_free(xhci_ring_t* ring) {
    if (ring->trbs) {
        (void)paging_free_frame(ring->phys);
        ring->trbs = NULL;
    }
}

static void xhci_ring_wrap(xhci_ring_t* ring) {
    xhci_trb_t* link = &ring->trbs[ring->count - 1u];
    link->parameter = ring->phys;
    link->status = 0;
    link->control = XHCI_TRB_SET_TYPE(XHCI_TRB_LINK) |
                    XHCI_TRB_TC | ring->cycle;
    xhci_barrier();
    ring->enqueue = 0;
    ring->cycle ^= 1u;
}

static void xhci_ring_push(xhci_ring_t* ring, uint32_t param_lo,
                           uint32_t param_hi, uint32_t status,
                           uint32_t control) {
    xhci_trb_t* trb = &ring->trbs[ring->enqueue];
    trb->parameter = ((uint64_t)param_hi << 32) | param_lo;
    trb->status = status;
    trb->control = control | ring->cycle;
    xhci_barrier();

    ring->enqueue++;
    if (ring->enqueue == (uint8_t)(ring->count - 1u)) {
        xhci_ring_wrap(ring);
    }
}

/* Make room for a multi-TRB transfer descriptor. When fewer than `need` TRBs
 * remain before the link TRB, fill the gap with No-Op TRBs and wrap, so a TD
 * never straddles the segment boundary. */
static void xhci_ring_reserve(xhci_ring_t* ring, uint8_t need) {
    uint8_t usable = (uint8_t)(ring->count - 1u);
    if ((uint8_t)(ring->enqueue + need) <= usable) return;

    while (ring->enqueue < usable) {
        xhci_trb_t* trb = &ring->trbs[ring->enqueue++];
        trb->parameter = 0;
        trb->status = 0;
        trb->control = XHCI_TRB_SET_TYPE(XHCI_TRB_NO_OP) | ring->cycle;
    }
    xhci_barrier();
    xhci_ring_wrap(ring);
}

static int xhci_pop_event(xhci_trb_t* out) {
    xhci_trb_t* trb = &xhci.evt_ring[xhci.evt_dequeue];
    if ((trb->control & 1u) != (uint32_t)xhci.evt_cycle) return 0;

    *out = *trb;
    xhci_barrier();

    xhci.evt_dequeue++;
    if (xhci.evt_dequeue == XHCI_EVT_TRBS) {
        xhci.evt_dequeue = 0;
        xhci.evt_cycle ^= 1u;
    }
    xhci_write64(xhci.rt_off + XHCI_INTR_REG(0, XHCI_INT_ERDP),
                 (xhci.evt_ring_phys +
                  (uint64_t)xhci.evt_dequeue * XHCI_TRB_SIZE) |
                 XHCI_ERDP_EHB);
    return 1;
}

static void xhci_note_port_change(uint8_t port) {
    if (port >= 1 && port <= 32) {
        pending_port_changes |= 1u << (port - 1u);
    }
}

/* ------------------------------------------------------------------ */
/* Device lookup and class teardown                                    */
/* ------------------------------------------------------------------ */

static xhci_device_t* xhci_find_by_slot(uint8_t slot) {
    for (int i = 0; i < XHCI_MAX_DEVICES; i++) {
        if (devices[i].in_use && devices[i].slot == slot) return &devices[i];
    }
    return NULL;
}

static xhci_device_t* xhci_find_child(uint8_t parent_slot,
                                      uint8_t parent_port) {
    for (int i = 0; i < XHCI_MAX_DEVICES; i++) {
        if (devices[i].in_use && devices[i].parent_slot == parent_slot &&
            devices[i].parent_port == parent_port) {
            return &devices[i];
        }
    }
    return NULL;
}

static void xhci_hid_free(xhci_device_t* dev) {
    xhci_ring_free(&dev->hid_ring);
    if (dev->hid_buf) {
        (void)paging_free_frame(dev->hid_buf_phys);
        dev->hid_buf = NULL;
    }
    if (dev->hid_counted) {
        hid_keyboard_count--;
        if (dev->hid_report_protocol) hid_report_count--;
        dev->hid_counted = 0;
    }
    dev->hid = 0;
    dev->hid_armed = 0;
    dev->hid_report_protocol = 0;
    dev->hid_layout.report_length = 0;
}

static void xhci_msc_free(xhci_device_t* dev) {
    if (dev->msc_ctx) {
        usbmsc_detach(dev->msc_ctx);
        dev->msc_ctx = NULL;
    }
    xhci_ring_free(&dev->msc_in_ring);
    xhci_ring_free(&dev->msc_out_ring);
    if (dev->msc_in_buf) {
        (void)paging_free_frame(dev->msc_in_buf_phys);
        dev->msc_in_buf = NULL;
    }
    if (dev->msc_out_buf) {
        (void)paging_free_frame(dev->msc_out_buf_phys);
        dev->msc_out_buf = NULL;
    }
    dev->msc = 0;
}

/* ------------------------------------------------------------------ */
/* Controller reset and ring setup                                     */
/* ------------------------------------------------------------------ */

static int xhci_controller_reset(void) {
    uint32_t op = xhci.caplen;

    xhci_write32(op + XHCI_OP_USBCMD, 0);
    if (xhci_wait_set(op + XHCI_OP_USBSTS, XHCI_STS_HCH,
                      XHCI_RESET_TIMEOUT) != 0) {
        serial_puts("[usb] controller did not halt\n");
        return -1;
    }

    xhci_write32(op + XHCI_OP_USBCMD, XHCI_CMD_HCRST);
    if (xhci_wait_clear(op + XHCI_OP_USBCMD, XHCI_CMD_HCRST,
                        XHCI_RESET_TIMEOUT) != 0) {
        serial_puts("[usb] host controller reset timed out\n");
        return -1;
    }
    if (xhci_wait_clear(op + XHCI_OP_USBSTS, XHCI_STS_CNR,
                        XHCI_RESET_TIMEOUT) != 0) {
        serial_puts("[usb] controller stayed not-ready after reset\n");
        return -1;
    }
    return 0;
}

static int xhci_setup_scratchpads(uint32_t hcs2) {
    uint32_t count = (((hcs2 >> 27) & 0x1Fu) << 5) | ((hcs2 >> 21) & 0x1Fu);
    if (count == 0) return 0;
    if (count > XHCI_MAX_SCRATCHPADS) {
        serial_printf("[usb] unsupported scratchpad count %u\n", count);
        return -1;
    }

    uint64_t array_phys = 0;
    uint64_t* array = (uint64_t*)xhci_alloc_page(&array_phys);
    if (!array) return -1;

    for (uint32_t i = 0; i < count; i++) {
        uint64_t buf_phys = 0;
        if (!xhci_alloc_page(&buf_phys)) return -1;
        array[i] = buf_phys;
    }

    xhci.scratchpad_array = array;
    xhci.scratchpad_array_phys = array_phys;
    xhci.scratchpad_count = (uint8_t)count;
    xhci.dcbaa[0] = array_phys;
    return 0;
}

static int xhci_start_controller(void) {
    uint32_t op = xhci.caplen;
    uint32_t hcs2 = xhci_read32(XHCI_CAP_HCSPARAMS2);

    uint64_t dcbaa_phys = 0;
    xhci.dcbaa = (uint64_t*)xhci_alloc_page(&dcbaa_phys);
    if (!xhci.dcbaa) return -1;
    xhci.dcbaa_phys = dcbaa_phys;

    if (xhci_setup_scratchpads(hcs2) != 0) {
        serial_puts("[usb] scratchpad setup failed\n");
        return -1;
    }

    uint64_t cmd_phys = 0;
    xhci_trb_t* cmd = (xhci_trb_t*)xhci_alloc_page(&cmd_phys);
    if (!cmd) return -1;
    xhci.cmd_ring_phys = cmd_phys;
    xhci_ring_init(&xhci.cmd_ring, cmd, cmd_phys, XHCI_CMD_TRBS);

    uint64_t evt_phys = 0;
    xhci.evt_ring = (xhci_trb_t*)xhci_alloc_page(&evt_phys);
    if (!xhci.evt_ring) return -1;
    xhci.evt_ring_phys = evt_phys;
    xhci.evt_dequeue = 0;
    xhci.evt_cycle = 1;

    uint64_t erst_phys = 0;
    xhci.erst = (xhci_erst_entry_t*)xhci_alloc_page(&erst_phys);
    if (!xhci.erst) return -1;
    xhci.erst_phys = erst_phys;
    xhci.erst[0].base = evt_phys;
    xhci.erst[0].size = XHCI_EVT_TRBS;
    xhci.erst[0].reserved = 0;

    xhci.ctx = (uint8_t*)xhci_alloc_page(&xhci.ctx_phys);
    if (!xhci.ctx) return -1;

    xhci_write32(op + XHCI_OP_CONFIG, xhci.max_slots);
    xhci_write64(op + XHCI_OP_DCBAAP, xhci.dcbaa_phys);
    xhci_write64(op + XHCI_OP_CRCR, xhci.cmd_ring_phys | XHCI_CRCR_RCS);

    uint32_t intr = xhci.rt_off + XHCI_INTR_REG(0, 0);
    xhci_write32(intr + XHCI_INT_ERSTSZ, 1);
    xhci_write64(intr + XHCI_INT_ERSTBA, xhci.erst_phys);
    xhci_write64(intr + XHCI_INT_ERDP, xhci.evt_ring_phys);
    xhci_write32(intr + XHCI_INT_IMAN, 0);

    xhci_write32(op + XHCI_OP_USBCMD, XHCI_CMD_RS);
    if (xhci_wait_clear(op + XHCI_OP_USBSTS, XHCI_STS_HCH,
                        XHCI_RESET_TIMEOUT) != 0) {
        serial_puts("[usb] controller did not start\n");
        return -1;
    }

    /* Clear stale status bits (EINT is write-one-to-clear). */
    xhci_write32(op + XHCI_OP_USBSTS, XHCI_STS_EINT);

    uint32_t status = xhci_read32(op + XHCI_OP_USBSTS);
    if (status & XHCI_STS_HCE) {
        serial_puts("[usb] controller reported a host controller error\n");
        return -1;
    }

    xhci.running = 1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Device enumeration                                                  */
/* ------------------------------------------------------------------ */

static uint32_t xhci_ctx_bytes(void) {
    return XHCI_CTX_SIZE(xhci.csz);
}

static xhci_input_context_t* xhci_input_control(void) {
    return (xhci_input_context_t*)xhci.ctx;
}

static xhci_slot_context_t* xhci_input_slot(void) {
    return (xhci_slot_context_t*)(xhci.ctx + xhci_ctx_bytes());
}

static xhci_endpoint_context_t* xhci_input_ep(uint32_t ep) {
    return (xhci_endpoint_context_t*)(xhci.ctx +
           xhci_ctx_bytes() * (1u + ep));
}

static uint16_t xhci_initial_mps(uint8_t speed) {
    if (speed == USB_SPEED_SUPER) return XHCI_EP0_MPS_SS;
    if (speed == USB_SPEED_HIGH) return XHCI_EP0_MPS_HS;
    return XHCI_EP0_MPS_FS_LS;
}

static uint16_t xhci_descriptor_mps(uint8_t speed, uint8_t field) {
    if (speed == USB_SPEED_SUPER && field == 9) return XHCI_EP0_MPS_SS;
    return field ? field : xhci_initial_mps(speed);
}

/* Fill the slot context shared by Address Device, Evaluate Context and
 * Configure Endpoint. `highest_dci` is the largest endpoint context index
 * present in the input context. */
static void xhci_fill_slot_context(xhci_device_t* dev, uint8_t highest_dci) {
    xhci_slot_context_t* slot = xhci_input_slot();
    uint32_t info = XHCI_SLOT_ROUTE(dev->route) |
                    XHCI_SLOT_SPEED(dev->speed) |
                    XHCI_SLOT_CTX_ENTRIES(highest_dci);
    if (dev->hub) info |= XHCI_SLOT_HUB;
    slot->dev_info = info;
    slot->dev_info2 = XHCI_SLOT_ROOT_PORT(dev->root_port) |
                      XHCI_SLOT_PORTS(dev->hub ? dev->hub_ports : 0);

    /* A full/low-speed device behind a high-speed hub is served by that
     * hub's transaction translator. A high-speed device needs no TT. */
    uint32_t tt = 0;
    if (dev->parent_slot != 0 && dev->parent_speed == USB_SPEED_HIGH &&
        dev->speed != USB_SPEED_HIGH) {
        tt = XHCI_SLOT_TT_SLOT(dev->parent_slot) |
             XHCI_SLOT_TT_PORT(dev->parent_port);
    }
    slot->tt_info = tt;
    slot->dev_state = 0;
}

static void xhci_build_input_context(xhci_device_t* dev, uint16_t mps,
                                     uint64_t dequeue) {
    memset(xhci.ctx, 0, XHCI_PAGE_SIZE);

    xhci_input_context_t* control = xhci_input_control();
    control->drop_flags = 0;
    control->add_flags = XHCI_CTX_SLOT | XHCI_CTX_EP(1);

    xhci_fill_slot_context(dev, 1);

    xhci_endpoint_context_t* ep0 = xhci_input_ep(1);
    ep0->ep_info = 0;
    ep0->ep_info2 = XHCI_EP2_CERR(3) |
                    XHCI_EP2_TYPE(XHCI_EP_TYPE_CONTROL) |
                    XHCI_EP2_MPS(mps);
    ep0->deq_low = (uint32_t)dequeue;
    ep0->deq_high = (uint32_t)(dequeue >> 32);
    ep0->tx_info = 8;
}

/* Device Context Index: EP0 is DCI 1, then 2*endpoint for OUT and 2*endpoint+1
 * for IN. */
static uint8_t xhci_ep_dci(uint8_t ep_addr) {
    return (uint8_t)(((ep_addr & USB_EP_NUM_MASK) << 1) |
                     ((ep_addr & USB_EP_DIR_IN) ? 1u : 0u));
}

/* xHCI encodes the endpoint interval as an exponent for periodic endpoints.
 * High-speed descriptors already carry the exponent; full/low-speed
 * descriptors carry a frame count, so convert it to 2^(Interval-1) frames. */
static uint8_t xhci_interval(uint8_t speed, uint8_t interval) {
    if (interval == 0) return 1;
    if (speed == USB_SPEED_HIGH || speed == USB_SPEED_SUPER) {
        return interval > 16 ? 16 : interval;
    }

    uint8_t exponent = 1;
    while (exponent < 16 && (1u << (exponent - 1u)) < interval) exponent++;
    return exponent;
}

static int xhci_configure_endpoints(xhci_device_t* dev,
                                    const xhci_ep_cfg_t* eps, uint8_t count) {
    memset(xhci.ctx, 0, XHCI_PAGE_SIZE);

    xhci_input_context_t* control = xhci_input_control();
    control->drop_flags = 0;
    control->add_flags = XHCI_CTX_SLOT;

    uint8_t highest = 1;
    for (uint8_t i = 0; i < count; i++) {
        control->add_flags |= XHCI_CTX_EP(eps[i].dci);
        if (eps[i].dci > highest) highest = eps[i].dci;
    }
    xhci_fill_slot_context(dev, highest);

    for (uint8_t i = 0; i < count; i++) {
        xhci_endpoint_context_t* ep = xhci_input_ep(eps[i].dci);
        ep->ep_info = XHCI_EP1_INTERVAL(eps[i].interval);
        ep->ep_info2 = XHCI_EP2_CERR(3) |
                       XHCI_EP2_TYPE(eps[i].type) |
                       XHCI_EP2_MPS(eps[i].mps);
        ep->deq_low = (uint32_t)eps[i].dequeue;
        ep->deq_high = (uint32_t)(eps[i].dequeue >> 32);
        ep->tx_info = 8;
    }

    if (xhci_command((uint32_t)xhci.ctx_phys,
                     (uint32_t)(xhci.ctx_phys >> 32),
                     XHCI_TRB_CONFIGURE_ENDPOINT, dev->slot, dev->slot,
                     NULL) != 0) {
        return -1;
    }
    return 0;
}

static int xhci_evaluate_slot(xhci_device_t* dev) {
    memset(xhci.ctx, 0, XHCI_PAGE_SIZE);
    xhci_input_control()->add_flags = XHCI_CTX_SLOT;
    xhci_fill_slot_context(dev, 1);
    return xhci_command((uint32_t)xhci.ctx_phys,
                        (uint32_t)(xhci.ctx_phys >> 32),
                        XHCI_TRB_EVALUATE_CONTEXT, dev->slot, dev->slot,
                        NULL);
}

static void xhci_handle_transfer_event(const xhci_trb_t* event) {
    uint8_t slot = (uint8_t)XHCI_TRB_SLOT_ID(event->control);
    uint8_t ep = (uint8_t)XHCI_TRB_EP_ID(event->control);
    uint8_t code = (uint8_t)XHCI_TRB_COMP_CODE(event->status);

    xhci_device_t* dev = xhci_find_by_slot(slot);
    if (!dev || !dev->hid || dev->hid_dci != ep) return;

    dev->hid_armed = 0;
    if (code == XHCI_CC_SUCCESS || code == XHCI_CC_SHORT_PACKET) {
        if (dev->hid_report_protocol) {
            usbhid_handle_report(&dev->hid_layout, dev->hid_buf,
                                 dev->hid_xfer_len);
        } else {
            usbhid_handle_boot_report(dev->hid_buf, dev->hid_xfer_len);
        }
    } else {
        /* A halted endpoint needs Reset Endpoint plus Set TR Dequeue; that
         * recovery arrives with the class-driver hardening phase. Stop
         * re-arming so one failure does not spin. */
        serial_printf("[usb] slot %u: HID transfer failed (code %u)\n",
                      slot, code);
        return;
    }
    (void)xhci_hid_submit(dev);
}

/* Consume an event that is not the one a waiter is looking for. Port status
 * changes are queued for the next poll round; completed HID transfers are
 * dispatched and re-armed. */
static void xhci_dispatch_event(const xhci_trb_t* event) {
    uint32_t type = XHCI_TRB_TYPE(event->control);
    if (type == XHCI_TRB_PORT_STATUS_CHANGE) {
        /* The port ID lives in the event parameter bits 31:24, not in the
         * control field (which carries the slot ID for command events). */
        xhci_note_port_change((uint8_t)((event->parameter >> 24) & 0xFFu));
    } else if (type == XHCI_TRB_TRANSFER_EVENT) {
        xhci_handle_transfer_event(event);
    }
}

/* Wait for a Command Completion Event. `expected_slot` of 0 accepts any slot
 * (used by Enable Slot, where the event reports the new slot). */
static int xhci_wait_command(uint8_t expected_slot, uint8_t* slot_out,
                             uint8_t* code_out) {
    for (uint32_t i = 0; i < XHCI_CMD_TIMEOUT; i++) {
        xhci_trb_t event;
        if (!xhci_pop_event(&event)) {
            xhci_pause();
            continue;
        }

        uint32_t type = XHCI_TRB_TYPE(event.control);
        if (type != XHCI_TRB_COMMAND_COMPLETION) {
            xhci_dispatch_event(&event);
            continue;
        }

        uint8_t slot = (uint8_t)XHCI_TRB_SLOT_ID(event.control);
        uint8_t code = (uint8_t)XHCI_TRB_COMP_CODE(event.status);
        if (expected_slot && slot != expected_slot) continue;

        if (slot_out) *slot_out = slot;
        if (code_out) *code_out = code;
        return code == XHCI_CC_SUCCESS ? 0 : -1;
    }
    return -2;
}

static int xhci_command(uint32_t param_lo, uint32_t param_hi, uint32_t type,
                        uint8_t slot, uint8_t expected_slot,
                        uint8_t* slot_out) {
    uint8_t code = 0;
    uint32_t control = XHCI_TRB_SET_TYPE(type) | ((uint32_t)slot << 24);
    xhci_ring_push(&xhci.cmd_ring, param_lo, param_hi, 0, control);
    xhci_doorbell(XHCI_DB_COMMAND, 0);

    int result = xhci_wait_command(expected_slot, slot_out, &code);
    if (result != 0) {
        serial_printf("[usb] command %u failed: %s (code %u)\n",
                      type, result == -2 ? "timeout" : "error", code);
    }
    return result;
}

static int xhci_control(xhci_device_t* dev, uint8_t request_type,
                        uint8_t request, uint16_t value, uint16_t index,
                        void* data, uint16_t length) {
    if (dev->slot == 0 || !dev->ep0_ring.trbs) return -1;

    int dir_in = (request_type & USB_REQ_DIR_IN) != 0;
    uint32_t trt = XHCI_TRT_NO_DATA;
    if (length != 0) trt = dir_in ? XHCI_TRT_IN : XHCI_TRT_OUT;

    xhci_ring_reserve(&dev->ep0_ring, length != 0 ? 3 : 2);

    uint32_t setup_lo = (uint32_t)request_type |
                        ((uint32_t)request << 8) |
                        ((uint32_t)value << 16);
    uint32_t setup_hi = (uint32_t)index | ((uint32_t)length << 16);
    xhci_ring_push(&dev->ep0_ring, setup_lo, setup_hi, 8,
                   XHCI_TRB_SET_TYPE(XHCI_TRB_SETUP_STAGE) |
                   XHCI_TRB_IDT | XHCI_TRB_CHAIN | trt);

    if (length != 0) {
        uint64_t phys = xhci_dma_phys(data);
        xhci_ring_push(&dev->ep0_ring, (uint32_t)phys,
                       (uint32_t)(phys >> 32), (uint32_t)length,
                       XHCI_TRB_SET_TYPE(XHCI_TRB_DATA_STAGE) |
                       XHCI_TRB_CHAIN |
                       (dir_in ? XHCI_TRB_DIR_IN : 0u));
    }

    uint32_t status_control = XHCI_TRB_SET_TYPE(XHCI_TRB_STATUS_STAGE) |
                              XHCI_TRB_IOC;
    if (!(length != 0 && dir_in)) status_control |= XHCI_TRB_DIR_IN;
    xhci_ring_push(&dev->ep0_ring, 0, 0, 0, status_control);

    xhci_doorbell(dev->slot, 1);

    for (uint32_t i = 0; i < XHCI_CMD_TIMEOUT; i++) {
        xhci_trb_t event;
        if (!xhci_pop_event(&event)) {
            xhci_pause();
            continue;
        }
        if (XHCI_TRB_TYPE(event.control) != XHCI_TRB_TRANSFER_EVENT) {
            xhci_dispatch_event(&event);
            continue;
        }

        uint8_t slot = (uint8_t)XHCI_TRB_SLOT_ID(event.control);
        uint8_t ep = (uint8_t)XHCI_TRB_EP_ID(event.control);
        if (slot != dev->slot || ep != 1) {
            xhci_dispatch_event(&event);
            continue;
        }

        uint8_t code = (uint8_t)XHCI_TRB_COMP_CODE(event.status);
        if (code == XHCI_CC_SUCCESS || code == XHCI_CC_SHORT_PACKET) {
            return 0;
        }
        serial_printf("[usb] slot %u: request %02x failed (code %u)\n",
                      dev->slot, request, code);
        return -1;
    }

    serial_printf("[usb] slot %u: request %02x timed out\n",
                  dev->slot, request);
    return -1;
}

/* ------------------------------------------------------------------ */
/* HID class                                                           */
/* ------------------------------------------------------------------ */

static int xhci_hid_submit(xhci_device_t* dev) {
    if (!dev->hid || !dev->hid_ring.trbs || dev->hid_armed) return 0;

    xhci_ring_reserve(&dev->hid_ring, 1);
    xhci_ring_push(&dev->hid_ring,
                   (uint32_t)dev->hid_buf_phys,
                   (uint32_t)(dev->hid_buf_phys >> 32),
                   dev->hid_xfer_len,
                   XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL) | XHCI_TRB_IOC);
    xhci_doorbell(dev->slot, dev->hid_dci);
    dev->hid_armed = 1;
    return 0;
}

/* Find a keyboard interface and its interrupt-IN endpoint in the
 * configuration descriptor already stored in dev->desc. */

static int xhci_get_descriptor_iface(xhci_device_t* dev, uint8_t type,
                                     uint8_t index, uint8_t interface,
                                     uint16_t length) {
    return xhci_control(dev,
                        (uint8_t)(USB_REQ_DIR_IN | USB_REQ_RECIP_INTERFACE),
                        USB_REQ_GET_DESCRIPTOR,
                        (uint16_t)(((uint16_t)type << 8) | index),
                        interface, dev->desc, length);
}

static int xhci_hid_setup(xhci_device_t* dev) {
    if (!dev->hid) return 0;

    dev->hid_dci = xhci_ep_dci(dev->hid_ep_addr);
    dev->hid_interval = xhci_interval(dev->speed, dev->hid_interval);
    dev->hid_xfer_len = XHCI_HID_REPORT_SIZE;

    if (xhci_ring_alloc(&dev->hid_ring, XHCI_HID_TRBS) != 0) {
        serial_printf("[usb] slot %u: HID transfer ring allocation failed\n",
                      dev->slot);
        dev->hid = 0;
        return -1;
    }

    uint64_t buf_phys = 0;
    dev->hid_buf = (uint8_t*)xhci_alloc_page(&buf_phys);
    if (!dev->hid_buf) {
        serial_printf("[usb] slot %u: HID report buffer allocation failed\n",
                      dev->slot);
        xhci_hid_free(dev);
        return -1;
    }
    dev->hid_buf_phys = buf_phys;

    /* Prefer the report protocol: fetch the report descriptor, parse the
     * keyboard layout and select protocol 1. If anything is missing, fall
     * back to the fixed boot report. */
    if (dev->hid_report_desc_len >= 8 &&
        dev->hid_report_desc_len <= XHCI_PAGE_SIZE &&
        xhci_get_descriptor_iface(dev, USB_DESC_HID_REPORT, 0,
                                  dev->hid_interface,
                                  dev->hid_report_desc_len) == 0) {
        usbhid_report_layout_t layout;
        if (usbhid_parse_report_descriptor(dev->desc,
                                           dev->hid_report_desc_len,
                                           &layout) == 0) {
            uint8_t request_type = (uint8_t)(USB_REQ_DIR_OUT |
                                             USB_REQ_TYPE_CLASS |
                                             USB_REQ_RECIP_INTERFACE);
            if (xhci_control(dev, request_type, USB_HID_REQ_SET_PROTOCOL,
                             USB_HID_REPORT_PROTOCOL, dev->hid_interface,
                             NULL, 0) == 0) {
                dev->hid_layout = layout;
                dev->hid_report_protocol = 1;
                dev->hid_xfer_len = layout.report_length;
                serial_printf("[usb] slot %u: HID report protocol id=%u "
                              "len=%u mod=%u keys=%u\n",
                              dev->slot, layout.report_id,
                              layout.report_length, layout.modifier_offset,
                              layout.key_count);
            }
        }
    }

    if (!dev->hid_report_protocol) {
        uint8_t request_type = (uint8_t)(USB_REQ_DIR_OUT |
                                         USB_REQ_TYPE_CLASS |
                                         USB_REQ_RECIP_INTERFACE);
        if (xhci_control(dev, request_type, USB_HID_REQ_SET_PROTOCOL,
                         USB_HID_BOOT_PROTOCOL, dev->hid_interface,
                         NULL, 0) != 0) {
            serial_printf("[usb] slot %u: HID SET_PROTOCOL failed\n",
                          dev->slot);
            xhci_hid_free(dev);
            return -1;
        }
    }

    uint8_t request_type = (uint8_t)(USB_REQ_DIR_OUT | USB_REQ_TYPE_CLASS |
                                     USB_REQ_RECIP_INTERFACE);
    if (xhci_control(dev, request_type, USB_HID_REQ_SET_IDLE,
                     0, dev->hid_interface, NULL, 0) != 0) {
        serial_printf("[usb] slot %u: HID SET_IDLE failed\n", dev->slot);
        xhci_hid_free(dev);
        return -1;
    }

    xhci_ep_cfg_t cfg = {
        .dci = dev->hid_dci,
        .type = XHCI_EP_TYPE_INTERRUPT_IN,
        .interval = dev->hid_interval,
        .mps = dev->hid_mps,
        .dequeue = dev->hid_ring.phys | 1u,
    };
    if (xhci_configure_endpoints(dev, &cfg, 1) != 0) {
        serial_printf("[usb] slot %u: HID configure endpoint failed\n",
                      dev->slot);
        xhci_hid_free(dev);
        return -1;
    }

    usbhid_reset();
    dev->hid_armed = 0;
    (void)xhci_hid_submit(dev);
    dev->hid_counted = 1;
    hid_keyboard_count++;
    if (dev->hid_report_protocol) hid_report_count++;
    serial_printf("[usb] slot %u: HID %s keyboard ready iface %u ep %02x "
                  "mps %u interval %u\n", dev->slot,
                  dev->hid_report_protocol ? "report" : "boot",
                  dev->hid_interface, dev->hid_ep_addr, dev->hid_mps,
                  dev->hid_interval);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Mass-storage class                                                  */
/* ------------------------------------------------------------------ */

static int xhci_transport_control(void* ctx, uint8_t request_type,
                                  uint8_t request, uint16_t value,
                                  uint16_t index, void* data,
                                  uint16_t length) {
    io_lock();
    int rc = xhci_control((xhci_device_t*)ctx, request_type, request, value,
                          index, data, length);
    io_unlock();
    return rc;
}

static int xhci_bulk_transfer(xhci_device_t* dev, uint8_t ep_addr, void* data,
                              uint32_t length) {
    int dir_in = (ep_addr & USB_EP_DIR_IN) != 0;
    xhci_ring_t* ring;
    uint8_t dci;
    uint64_t phys;
    uint8_t* buf;

    if (dir_in) {
        ring = &dev->msc_in_ring;
        dci = dev->msc_in_dci;
        phys = dev->msc_in_buf_phys;
        buf = dev->msc_in_buf;
    } else {
        ring = &dev->msc_out_ring;
        dci = dev->msc_out_dci;
        phys = dev->msc_out_buf_phys;
        buf = dev->msc_out_buf;
    }

    if (!ring->trbs || !buf || length == 0 || length > XHCI_PAGE_SIZE) {
        return -1;
    }
    if (!dir_in) memcpy(buf, data, length);

    xhci_ring_reserve(ring, 1);
    xhci_ring_push(ring, (uint32_t)phys, (uint32_t)(phys >> 32), length,
                   XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL) | XHCI_TRB_IOC);
    xhci_doorbell(dev->slot, dci);

    for (uint32_t i = 0; i < XHCI_CMD_TIMEOUT; i++) {
        xhci_trb_t event;
        if (!xhci_pop_event(&event)) {
            xhci_pause();
            continue;
        }

        if (XHCI_TRB_TYPE(event.control) != XHCI_TRB_TRANSFER_EVENT) {
            xhci_dispatch_event(&event);
            continue;
        }

        uint8_t slot = (uint8_t)XHCI_TRB_SLOT_ID(event.control);
        uint8_t ep = (uint8_t)XHCI_TRB_EP_ID(event.control);
        if (slot != dev->slot || ep != dci) {
            xhci_dispatch_event(&event);
            continue;
        }

        uint8_t code = (uint8_t)XHCI_TRB_COMP_CODE(event.status);
        if (code != XHCI_CC_SUCCESS && code != XHCI_CC_SHORT_PACKET) {
            serial_printf("[usb] slot %u: bulk ep %02x failed (code %u)\n",
                          dev->slot, ep_addr, code);
            return -1;
        }

        uint32_t residual = XHCI_TRB_XFER_LEN(event.status);
        uint32_t transferred = residual < length ? length - residual : 0;
        if (dir_in && transferred != 0) memcpy(data, buf, transferred);
        return (int)transferred;
    }

    serial_printf("[usb] slot %u: bulk ep %02x timed out\n",
                  dev->slot, ep_addr);
    return -1;
}

static int xhci_transport_bulk(void* ctx, uint8_t ep_addr, void* data,
                               uint32_t length) {
    io_lock();
    int rc = xhci_bulk_transfer((xhci_device_t*)ctx, ep_addr, data, length);
    io_unlock();
    return rc;
}

static int xhci_msc_setup(xhci_device_t* dev) {
    if (!dev->msc) return 0;

    if (dev->msc_ep_in == 0 || dev->msc_ep_out == 0) {
        serial_printf("[usb] slot %u: mass storage missing bulk endpoints\n",
                      dev->slot);
        dev->msc = 0;
        return -1;
    }

    dev->msc_in_dci = xhci_ep_dci(dev->msc_ep_in);
    dev->msc_out_dci = xhci_ep_dci(dev->msc_ep_out);

    if (xhci_ring_alloc(&dev->msc_in_ring, XHCI_BULK_TRBS) != 0 ||
        xhci_ring_alloc(&dev->msc_out_ring, XHCI_BULK_TRBS) != 0) {
        serial_printf("[usb] slot %u: mass storage ring allocation failed\n",
                      dev->slot);
        xhci_msc_free(dev);
        return -1;
    }

    dev->msc_in_buf = (uint8_t*)xhci_alloc_page(&dev->msc_in_buf_phys);
    dev->msc_out_buf = (uint8_t*)xhci_alloc_page(&dev->msc_out_buf_phys);
    if (!dev->msc_in_buf || !dev->msc_out_buf) {
        serial_printf("[usb] slot %u: mass storage buffer allocation failed\n",
                      dev->slot);
        xhci_msc_free(dev);
        return -1;
    }

    xhci_ep_cfg_t eps[2] = {
        {
            .dci = dev->msc_in_dci,
            .type = XHCI_EP_TYPE_BULK_IN,
            .interval = 0,
            .mps = dev->msc_in_mps,
            .dequeue = dev->msc_in_ring.phys | 1u,
        },
        {
            .dci = dev->msc_out_dci,
            .type = XHCI_EP_TYPE_BULK_OUT,
            .interval = 0,
            .mps = dev->msc_out_mps,
            .dequeue = dev->msc_out_ring.phys | 1u,
        },
    };
    if (xhci_configure_endpoints(dev, eps, 2) != 0) {
        serial_printf("[usb] slot %u: mass storage configure endpoints "
                      "failed\n", dev->slot);
        xhci_msc_free(dev);
        return -1;
    }

    usb_msc_transport_t transport = {
        .ctx = dev,
        .control = xhci_transport_control,
        .bulk = xhci_transport_bulk,
    };
    dev->msc_ctx = usbmsc_attach(&transport, dev->msc_interface,
                                 dev->msc_ep_in, dev->msc_ep_out);
    if (!dev->msc_ctx) {
        serial_printf("[usb] slot %u: mass storage attach failed\n", dev->slot);
        xhci_msc_free(dev);
        return -1;
    }

    serial_printf("[usb] slot %u: mass storage ready ep in %02x out %02x\n",
                  dev->slot, dev->msc_ep_in, dev->msc_ep_out);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Hub class                                                           */
/* ------------------------------------------------------------------ */

static uint8_t xhci_hub_status_speed(uint16_t status) {
    if (status & USB_HUB_PORT_HIGH_SPEED) return USB_SPEED_HIGH;
    if (status & USB_HUB_PORT_LOW_SPEED) return USB_SPEED_LOW;
    return USB_SPEED_FULL;
}

static int xhci_hub_port_status(xhci_device_t* hub, uint8_t port,
                                uint16_t* status, uint16_t* change) {
    uint8_t request_type = (uint8_t)(USB_REQ_DIR_IN | USB_REQ_TYPE_CLASS |
                                     USB_REQ_RECIP_OTHER);
    if (xhci_control(hub, request_type, USB_HUB_REQ_GET_STATUS, 0, port,
                     hub->desc, 4) != 0) {
        return -1;
    }
    if (status) *status = (uint16_t)(hub->desc[0] | ((uint16_t)hub->desc[1] << 8));
    if (change) *change = (uint16_t)(hub->desc[2] | ((uint16_t)hub->desc[3] << 8));
    return 0;
}

static void xhci_hub_clear_changes(xhci_device_t* hub, uint8_t port,
                                   uint16_t change) {
    uint8_t request_type = (uint8_t)(USB_REQ_DIR_OUT | USB_REQ_TYPE_CLASS |
                                     USB_REQ_RECIP_OTHER);
    for (uint8_t feature = USB_HUB_FEAT_C_PORT_CONNECTION;
         feature <= USB_HUB_FEAT_C_PORT_RESET; feature++) {
        uint16_t bit = (uint16_t)(1u << (feature - 16u));
        if (!(change & bit)) continue;
        (void)xhci_control(hub, request_type, USB_HUB_REQ_CLEAR_FEATURE,
                           feature, port, NULL, 0);
    }
}

static int xhci_hub_reset_port(xhci_device_t* hub, uint8_t port,
                               uint16_t* status_out) {
    uint8_t request_type = (uint8_t)(USB_REQ_DIR_OUT | USB_REQ_TYPE_CLASS |
                                     USB_REQ_RECIP_OTHER);
    if (xhci_control(hub, request_type, USB_HUB_REQ_SET_FEATURE,
                     USB_HUB_FEAT_PORT_RESET, port, NULL, 0) != 0) {
        return -1;
    }

    for (uint32_t i = 0; i < XHCI_PORT_TIMEOUT; i++) {
        uint16_t status = 0;
        uint16_t change = 0;
        if (xhci_hub_port_status(hub, port, &status, &change) == 0) {
            if (change & USB_HUB_PORT_C_RESET) {
                xhci_hub_clear_changes(hub, port, change);
                if (xhci_hub_port_status(hub, port, &status, &change) != 0) {
                    return -1;
                }
                if (status_out) *status_out = status;
                return (status & USB_HUB_PORT_ENABLE) ? 0 : -1;
            }
            if (status & USB_HUB_PORT_ENABLE) {
                if (status_out) *status_out = status;
                return 0;
            }
        }
        xhci_pause();
    }
    return -1;
}

static int xhci_hub_setup(xhci_device_t* dev) {
    if (!dev->hub) return 0;

    /* The hub descriptor is a class-specific GET_DESCRIPTOR request
     * (bmRequestType 0xA0), not the standard device request. */
    uint8_t request_type = (uint8_t)(USB_REQ_DIR_IN | USB_REQ_TYPE_CLASS |
                                     USB_REQ_RECIP_DEVICE);
    if (xhci_control(dev, request_type, USB_REQ_GET_DESCRIPTOR,
                     (uint16_t)(USB_DESC_HUB << 8), 0, dev->desc,
                     XHCI_HUB_DESC_SIZE) != 0) {
        serial_printf("[usb] slot %u: hub descriptor failed\n", dev->slot);
        dev->hub = 0;
        return -1;
    }

    const usb_hub_descriptor_t* desc = (const usb_hub_descriptor_t*)dev->desc;
    if (desc->bDescriptorType != USB_DESC_HUB || desc->bNbrPorts == 0) {
        serial_printf("[usb] slot %u: invalid hub descriptor\n", dev->slot);
        dev->hub = 0;
        return -1;
    }

    dev->hub_ports = desc->bNbrPorts > 32 ? 32 : desc->bNbrPorts;

    request_type = (uint8_t)(USB_REQ_DIR_OUT | USB_REQ_TYPE_CLASS |
                             USB_REQ_RECIP_OTHER);
    for (uint8_t port = 1; port <= dev->hub_ports; port++) {
        (void)xhci_control(dev, request_type, USB_HUB_REQ_SET_FEATURE,
                           USB_HUB_FEAT_PORT_POWER, port, NULL, 0);
    }
    /* bPwrOn2PwrGood is in 2 ms units; QEMU completes immediately, but give
     * real hubs a bounded window before the first port scan. */
    xhci_delay(20000);

    if (xhci_evaluate_slot(dev) != 0) {
        serial_printf("[usb] slot %u: hub context update failed\n", dev->slot);
    }

    serial_printf("[usb] slot %u: hub with %u ports ready\n", dev->slot,
                  dev->hub_ports);
    dev->hub_ready = 1;
    hub_count++;
    return 0;
}

/* Enumerate one downstream port of `hub` if a device is present and not yet
 * known. A child that is itself a hub is scanned recursively. */
static void xhci_hub_check_ports(xhci_device_t* hub) {
    if (!hub->in_use || !hub->hub || hub->tier >= XHCI_MAX_TIER) return;

    for (uint8_t port = 1; port <= hub->hub_ports; port++) {
        uint16_t status = 0;
        uint16_t change = 0;
        if (xhci_hub_port_status(hub, port, &status, &change) != 0) continue;

        xhci_device_t* child = xhci_find_child(hub->slot, port);

        if (change != 0) {
            xhci_hub_clear_changes(hub, port, change);
        }

        if (!(status & USB_HUB_PORT_CONNECTION)) {
            if (child) {
                serial_printf("[usb] hotplug: hub slot %u port %u "
                              "disconnected\n", hub->slot, port);
                xhci_device_release(child);
            }
            continue;
        }

        if (child) continue;
        if (hub->tier >= XHCI_MAX_TIER) continue;

        if (!(status & USB_HUB_PORT_ENABLE)) {
            if (xhci_hub_reset_port(hub, port, &status) != 0) {
                serial_printf("[usb] hub slot %u port %u: reset failed\n",
                              hub->slot, port);
                continue;
            }
        }

        if (!(status & USB_HUB_PORT_CONNECTION)) continue;

        uint8_t speed = xhci_hub_status_speed(status);
        uint32_t route = hub->route |
                         ((uint32_t)port << (4u * (hub->tier - 1u)));
        serial_printf("[usb] hub slot %u port %u: device attached "
                      "(speed %u)\n", hub->slot, port, speed);

        xhci_device_t* added = NULL;
        if (xhci_enumerate_device(hub->root_port, speed, route,
                                  hub->slot, port, hub->speed,
                                  (uint8_t)(hub->tier + 1u), &added) != 0) {
            serial_printf("[usb] hub slot %u port %u: enumeration failed\n",
                          hub->slot, port);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Interface parsing and device enumeration                            */
/* ------------------------------------------------------------------ */

static void xhci_parse_interfaces(xhci_device_t* dev,
                                  const usb_config_descriptor_t* config) {
    int in_hid = 0;
    int in_msc = 0;
    int in_hub = 0;

    for (uint16_t offset = 0; offset + 2 <= config->wTotalLength;) {
        uint8_t length = dev->desc[offset];
        uint8_t type = dev->desc[offset + 1];
        if (length < 2 || (uint16_t)(offset + length) > config->wTotalLength) {
            break;
        }

        if (type == USB_DESC_INTERFACE &&
            length >= sizeof(usb_interface_descriptor_t)) {
            const usb_interface_descriptor_t* itf =
                (const usb_interface_descriptor_t*)(dev->desc + offset);

            in_hid = itf->bInterfaceClass == USB_CLASS_HID &&
                     (itf->bInterfaceSubClass == USB_HID_SUBCLASS_BOOT ||
                      itf->bInterfaceSubClass == USB_HID_SUBCLASS_NONE) &&
                     itf->bInterfaceProtocol == USB_HID_PROTOCOL_KEYBOARD;
            in_msc = itf->bInterfaceClass == USB_CLASS_MASS_STORAGE &&
                     itf->bInterfaceSubClass == USB_MSC_SUBCLASS_SCSI &&
                     itf->bInterfaceProtocol == USB_MSC_PROTOCOL_BOT;
            in_hub = itf->bInterfaceClass == USB_CLASS_HUB;

            if (in_hid) {
                dev->hid = 1;
                dev->hid_interface = itf->bInterfaceNumber;
            }
            if (in_msc) {
                dev->msc = 1;
                dev->msc_interface = itf->bInterfaceNumber;
            }
            if (in_hub) {
                dev->hub = 1;
                dev->hub_interface = itf->bInterfaceNumber;
            }

            serial_printf("[usb] slot %u interface %u class %02x/%02x/%02x "
                          "endpoints %u\n", dev->slot,
                          itf->bInterfaceNumber, itf->bInterfaceClass,
                          itf->bInterfaceSubClass, itf->bInterfaceProtocol,
                          itf->bNumEndpoints);
        } else if (in_hid && type == USB_DESC_HID &&
                   length >= sizeof(usb_hid_descriptor_t)) {
            const usb_hid_descriptor_t* hid =
                (const usb_hid_descriptor_t*)(dev->desc + offset);
            dev->hid_report_desc_len = hid->wReportDescriptorLength;
        } else if (in_hid && type == USB_DESC_ENDPOINT &&
                   length >= sizeof(usb_endpoint_descriptor_t)) {
            const usb_endpoint_descriptor_t* ep =
                (const usb_endpoint_descriptor_t*)(dev->desc + offset);
            if ((ep->bEndpointAddress & USB_EP_DIR_MASK) == USB_EP_DIR_IN &&
                (ep->bmAttributes & USB_EP_TYPE_MASK) == USB_EP_TYPE_INTERRUPT &&
                dev->hid_ep_addr == 0) {
                dev->hid_ep_addr = ep->bEndpointAddress;
                dev->hid_mps = (uint16_t)(ep->wMaxPacketSize & 0x7FFu);
                dev->hid_interval = ep->bInterval;
            }
        } else if (in_msc && type == USB_DESC_ENDPOINT &&
                   length >= sizeof(usb_endpoint_descriptor_t)) {
            const usb_endpoint_descriptor_t* ep =
                (const usb_endpoint_descriptor_t*)(dev->desc + offset);
            if ((ep->bmAttributes & USB_EP_TYPE_MASK) != USB_EP_TYPE_BULK) {
                /* Ignore non-bulk endpoints on the BOT interface. */
            } else if ((ep->bEndpointAddress & USB_EP_DIR_MASK) == USB_EP_DIR_IN) {
                if (dev->msc_ep_in == 0) {
                    dev->msc_ep_in = ep->bEndpointAddress;
                    dev->msc_in_mps = (uint16_t)(ep->wMaxPacketSize & 0x7FFu);
                }
            } else if (dev->msc_ep_out == 0) {
                dev->msc_ep_out = ep->bEndpointAddress;
                dev->msc_out_mps = (uint16_t)(ep->wMaxPacketSize & 0x7FFu);
            }
        }

        offset = (uint16_t)(offset + length);
    }

    if (dev->hid && (dev->hid_ep_addr == 0 ||
                     dev->hid_mps < XHCI_HID_REPORT_SIZE)) {
        serial_printf("[usb] slot %u: HID keyboard has no usable interrupt-IN "
                      "endpoint\n", dev->slot);
        dev->hid = 0;
    }
    if (dev->msc && (dev->msc_ep_in == 0 || dev->msc_ep_out == 0)) {
        serial_printf("[usb] slot %u: mass storage has no bulk pair\n",
                      dev->slot);
        dev->msc = 0;
    }
    if (!dev->hub && dev->device_desc.bDeviceClass == USB_CLASS_HUB) {
        dev->hub = 1;
        dev->hub_interface = 0;
    }
}

static int xhci_get_descriptor(xhci_device_t* dev, uint8_t type,
                               uint8_t index, uint16_t length) {
    return xhci_control(dev, USB_REQ_DIR_IN, USB_REQ_GET_DESCRIPTOR,
                        (uint16_t)(((uint16_t)type << 8) | index),
                        0, dev->desc, length);
}

static int xhci_set_configuration(xhci_device_t* dev, uint8_t value) {
    return xhci_control(dev, USB_REQ_DIR_OUT, USB_REQ_SET_CONFIGURATION,
                        value, 0, NULL, 0);
}

static void xhci_disable_slot(uint8_t slot) {
    if (slot == 0) return;
    (void)xhci_command(0, 0, XHCI_TRB_DISABLE_SLOT, slot, slot, NULL);
}

static xhci_device_t* xhci_device_alloc(void) {
    for (int i = 0; i < XHCI_MAX_DEVICES; i++) {
        if (!devices[i].in_use) {
            memset(&devices[i], 0, sizeof(devices[i]));
            return &devices[i];
        }
    }
    return NULL;
}

static void xhci_device_release(xhci_device_t* dev) {
    if (!dev || !dev->in_use) return;

    /* Release descendants first: a hub's children must not outlive the hub's
     * slot or DMA rings. The parent_slot match is by the slot number saved
     * before the slot is disabled. */
    uint8_t slot = dev->slot;
    for (int i = 0; i < XHCI_MAX_DEVICES; i++) {
        if (devices[i].in_use && devices[i].parent_slot == slot) {
            xhci_device_release(&devices[i]);
        }
    }

    xhci_disable_slot(dev->slot);
    xhci_hid_free(dev);
    xhci_msc_free(dev);
    if (dev->hub_ready) {
        hub_count--;
        dev->hub_ready = 0;
    }

    xhci_ring_free(&dev->ep0_ring);
    if (dev->desc) {
        (void)paging_free_frame(dev->desc_phys);
        dev->desc = NULL;
    }

    device_count--;
    memset(dev, 0, sizeof(*dev));
}

/* Release every device attached to a root port, including devices behind
 * hubs. Descendants are released first so a hub's children do not outlive it. */
static void xhci_release_root_port(uint8_t port) {
    int released = 0;
    for (int i = 0; i < XHCI_MAX_DEVICES; i++) {
        xhci_device_t* dev = &devices[i];
        if (!dev->in_use || dev->root_port != port) continue;
        if (dev->parent_slot != 0) continue;
        xhci_device_release(dev);
        released = 1;
    }

    if (released) {
        serial_printf("[usb] hotplug: root port %u disconnected\n", port);
    }
}

static int xhci_enumerate_device(uint8_t root_port, uint8_t speed,
                                 uint32_t route, uint8_t parent_slot,
                                 uint8_t parent_port, uint8_t parent_speed,
                                 uint8_t tier, xhci_device_t** out) {
    xhci_device_t* dev = xhci_device_alloc();
    if (!dev) {
        serial_puts("[usb] device table full\n");
        return -1;
    }

    dev->root_port = root_port;
    dev->speed = speed;
    dev->route = route;
    dev->parent_slot = parent_slot;
    dev->parent_port = parent_port;
    dev->parent_speed = parent_speed;
    dev->tier = tier;
    dev->ep0_mps = xhci_initial_mps(speed);

    /* Mark the slot in use before the first command so every failure path can
     * go through xhci_device_release() and give the table entry back. */
    dev->in_use = 1;
    device_count++;

    uint8_t slot = 0;
    if (xhci_command(0, 0, XHCI_TRB_ENABLE_SLOT, 0, 0, &slot) != 0 ||
        slot == 0) {
        serial_printf("[usb] port %u: enable slot failed\n", root_port);
        xhci_device_release(dev);
        return -1;
    }
    dev->slot = slot;

    uint64_t ep0_phys = 0;
    xhci_trb_t* ep0 = (xhci_trb_t*)xhci_alloc_page(&ep0_phys);
    if (!ep0) {
        xhci_device_release(dev);
        return -1;
    }
    xhci_ring_init(&dev->ep0_ring, ep0, ep0_phys, XHCI_EP0_TRBS);

    uint64_t desc_phys = 0;
    dev->desc = (uint8_t*)xhci_alloc_page(&desc_phys);
    if (!dev->desc) {
        xhci_device_release(dev);
        return -1;
    }
    dev->desc_phys = desc_phys;

    xhci_build_input_context(dev, dev->ep0_mps, ep0_phys | 1u);
    if (xhci_command((uint32_t)xhci.ctx_phys,
                     (uint32_t)(xhci.ctx_phys >> 32),
                     XHCI_TRB_ADDRESS_DEVICE, slot, slot, NULL) != 0) {
        serial_printf("[usb] slot %u: address device failed\n", slot);
        xhci_device_release(dev);
        return -1;
    }

    if (xhci_get_descriptor(dev, USB_DESC_DEVICE, 0,
                            sizeof(usb_device_descriptor_t)) != 0 ||
        dev->desc[0] < sizeof(usb_device_descriptor_t) ||
        dev->desc[1] != USB_DESC_DEVICE) {
        serial_printf("[usb] slot %u: device descriptor failed\n", slot);
        xhci_device_release(dev);
        return -1;
    }
    memcpy(&dev->device_desc, dev->desc, sizeof(dev->device_desc));

    uint16_t descriptor_mps = xhci_descriptor_mps(
        speed, dev->device_desc.bMaxPacketSize0);
    if (descriptor_mps != dev->ep0_mps) {
        dev->ep0_mps = descriptor_mps;
        uint64_t dequeue = dev->ep0_ring.phys +
                           (uint64_t)dev->ep0_ring.enqueue * XHCI_TRB_SIZE;
        dequeue |= dev->ep0_ring.cycle ? 1u : 0u;
        xhci_build_input_context(dev, dev->ep0_mps, dequeue);
        if (xhci_command((uint32_t)xhci.ctx_phys,
                         (uint32_t)(xhci.ctx_phys >> 32),
                         XHCI_TRB_EVALUATE_CONTEXT, slot, slot, NULL) != 0) {
            serial_printf("[usb] slot %u: EP0 update failed\n", slot);
            xhci_device_release(dev);
            return -1;
        }
    }

    if (xhci_get_descriptor(dev, USB_DESC_CONFIGURATION, 0, 9) != 0) {
        serial_printf("[usb] slot %u: config header failed\n", slot);
        xhci_device_release(dev);
        return -1;
    }

    usb_config_descriptor_t config;
    memcpy(&config, dev->desc, sizeof(config));
    if (config.bLength < sizeof(config) ||
        config.bDescriptorType != USB_DESC_CONFIGURATION ||
        config.wTotalLength < sizeof(config) ||
        config.wTotalLength > XHCI_PAGE_SIZE) {
        serial_printf("[usb] slot %u: invalid config descriptor\n", slot);
        xhci_device_release(dev);
        return -1;
    }

    if (xhci_get_descriptor(dev, USB_DESC_CONFIGURATION, 0,
                            config.wTotalLength) != 0) {
        serial_printf("[usb] slot %u: config descriptor failed\n", slot);
        xhci_device_release(dev);
        return -1;
    }

    dev->num_interfaces = config.bNumInterfaces;
    xhci_parse_interfaces(dev, &config);

    if (config.bConfigurationValue != 0 && config.bNumInterfaces != 0) {
        if (xhci_set_configuration(dev, config.bConfigurationValue) != 0) {
            serial_printf("[usb] slot %u: set configuration failed\n", slot);
            xhci_device_release(dev);
            return -1;
        }
        dev->config_value = config.bConfigurationValue;

        /* A failed class setup leaves the device enumerated; the USB
         * self-test reports the missing keyboard or disk. */
        if (dev->hid) (void)xhci_hid_setup(dev);
        if (dev->msc) (void)xhci_msc_setup(dev);
        if (dev->hub) (void)xhci_hub_setup(dev);
    }

    dev->in_use = 1;
    serial_printf("[usb] enumerated slot %u port %u route %x speed %u "
                  "%04x:%04x class %02x/%02x/%02x interfaces %u\n",
                  dev->slot, dev->root_port, dev->route,
                  dev->speed, dev->device_desc.idVendor,
                  dev->device_desc.idProduct,
                  dev->device_desc.bDeviceClass,
                  dev->device_desc.bDeviceSubClass,
                  dev->device_desc.bDeviceProtocol,
                  dev->num_interfaces);

    if (out) *out = dev;
    if (dev->hub) xhci_hub_check_ports(dev);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Root-port reset and hotplug                                         */
/* ------------------------------------------------------------------ */

static int xhci_reset_port(uint8_t port) {
    uint32_t reg = XHCI_PORT_REG(xhci.caplen, port, XHCI_PORTSC);
    uint32_t portsc = xhci_read32(reg);
    if (!(portsc & XHCI_PORTSC_CCS)) return -1;

    if (!(portsc & XHCI_PORTSC_PP)) {
        xhci_write32(reg, (portsc & XHCI_PORTSC_PP) | XHCI_PORTSC_PP);
        for (uint32_t i = 0; i < XHCI_PORT_TIMEOUT; i++) {
            if (xhci_read32(reg) & XHCI_PORTSC_PP) break;
            xhci_pause();
        }
    }

    /* USB3 ports use a warm reset; USB2 ports use the standard port reset. */
    uint32_t reset_bit = (XHCI_PORTSC_SPEED(portsc) == USB_SPEED_SUPER)
                             ? XHCI_PORTSC_WPR
                             : XHCI_PORTSC_PR;
    xhci_write32(reg, XHCI_PORTSC_PP | reset_bit | XHCI_PORTSC_CHANGE_BITS);

    for (uint32_t i = 0; i < XHCI_PORT_TIMEOUT; i++) {
        portsc = xhci_read32(reg);
        if ((portsc & reset_bit) == 0) {
            if ((portsc & XHCI_PORTSC_PED) ||
                XHCI_PORTSC_PLS(portsc) == XHCI_PLS_U0) {
                xhci_write32(reg, XHCI_PORTSC_PP |
                             XHCI_PORTSC_CHANGE_BITS);
                return 0;
            }
            break;
        }
        xhci_pause();
    }
    return -1;
}

static void xhci_process_port_change(uint8_t port) {
    if (port < 1 || port > xhci.max_ports || port > XHCI_MAX_PORTS) return;

    uint32_t reg = XHCI_PORT_REG(xhci.caplen, port, XHCI_PORTSC);
    uint32_t portsc = xhci_read32(reg);

    if (!(portsc & XHCI_PORTSC_CCS)) {
        if (port_connected[port]) {
            port_connected[port] = 0;
            xhci_release_root_port(port);
        }
        xhci_write32(reg, XHCI_PORTSC_CHANGE_BITS);
        return;
    }

    /* Initial attach events stay queued until the shell first polls. If the
     * port is already known to be connected, this event is stale. */
    if (port_connected[port]) {
        xhci_write32(reg, XHCI_PORTSC_CHANGE_BITS);
        return;
    }
    port_connected[port] = 1;

    /* A connect can arrive while a stale root device is still recorded (for
     * example after a QEMU device_del/device_add pair). Release it first. */
    xhci_release_root_port(port);

    if (xhci_reset_port(port) != 0) {
        serial_printf("[usb] port %u: hotplug reset failed\n", port);
        return;
    }

    portsc = xhci_read32(reg);
    uint8_t speed = (uint8_t)XHCI_PORTSC_SPEED(portsc);
    if (!(portsc & XHCI_PORTSC_PED) || speed == 0) {
        serial_printf("[usb] port %u: not enabled after hotplug reset\n", port);
        return;
    }

    serial_printf("[usb] hotplug: root port %u connected (speed %u)\n",
                  port, speed);
    if (xhci_enumerate_device(port, speed, 0, 0, 0, 0, 1, NULL) != 0) {
        serial_printf("[usb] port %u: hotplug enumeration failed\n", port);
    }
}

static void xhci_scan_ports(void) {
    for (uint8_t port = 1; port <= xhci.max_ports; port++) {
        uint32_t reg = XHCI_PORT_REG(xhci.caplen, port, XHCI_PORTSC);
        uint32_t portsc = xhci_read32(reg);
        if (!(portsc & XHCI_PORTSC_CCS)) {
            port_connected[port] = 0;
            continue;
        }

        uint8_t speed = (uint8_t)XHCI_PORTSC_SPEED(portsc);
        serial_printf("[usb] port %u: device attached (speed %u)\n",
                      port, speed);

        if (xhci_reset_port(port) != 0) {
            serial_printf("[usb] port %u: reset failed\n", port);
            port_connected[port] = 0;
            continue;
        }

        portsc = xhci_read32(reg);
        speed = (uint8_t)XHCI_PORTSC_SPEED(portsc);
        if (!(portsc & XHCI_PORTSC_PED) || speed == 0) {
            serial_printf("[usb] port %u: not enabled after reset\n", port);
            port_connected[port] = 0;
            continue;
        }

        if (device_count >= XHCI_MAX_DEVICES) {
            serial_puts("[usb] device table full, stopping scan\n");
            break;
        }

        if (xhci_enumerate_device(port, speed, 0, 0, 0, 0, 1, NULL) != 0) {
            serial_printf("[usb] port %u: enumeration failed\n", port);
        } else {
            port_connected[port] = 1;
        }
    }

    /* A hub can enumerate before its downstream devices report connection;
     * give every hub one more scan before the class self-test runs. */
    for (int i = 0; i < XHCI_MAX_DEVICES; i++) {
        if (devices[i].in_use && devices[i].hub) {
            xhci_hub_check_ports(&devices[i]);
        }
    }

    serial_printf("[usb] %d device(s) enumerated\n", device_count);
}

/* ------------------------------------------------------------------ */
/* Public entry points                                                 */
/* ------------------------------------------------------------------ */

static int xhci_find_pci(uint8_t* bus_out, uint8_t* device_out,
                         uint8_t* func_out) {
    for (int bus = 0; bus < 256; bus++) {
        for (int device = 0; device < 32; device++) {
            uint8_t bus8 = (uint8_t)bus;
            uint8_t dev8 = (uint8_t)device;

            if (pci_read_word(bus8, dev8, 0, PCI_VENDOR_ID) == 0xFFFF) {
                continue;
            }

            uint8_t header = pci_read_byte(bus8, dev8, 0, PCI_HEADER_TYPE);
            int funcs = (header & PCI_HEADER_TYPE_MULTIFUNCTION) ? 8 : 1;

            for (int func = 0; func < funcs; func++) {
                uint8_t func8 = (uint8_t)func;
                if (pci_read_word(bus8, dev8, func8, PCI_VENDOR_ID) == 0xFFFF) {
                    continue;
                }
                if (pci_read_byte(bus8, dev8, func8, PCI_CLASS) != XHCI_PCI_CLASS ||
                    pci_read_byte(bus8, dev8, func8, PCI_SUBCLASS) != XHCI_PCI_SUBCLASS ||
                    pci_read_byte(bus8, dev8, func8, PCI_PROG_IF) != XHCI_PCI_PROG_IF) {
                    continue;
                }

                if (bus_out) *bus_out = bus8;
                if (device_out) *device_out = dev8;
                if (func_out) *func_out = func8;
                return 0;
            }
        }
    }
    return -1;
}

static int xhci_map_mmio(uint8_t bus, uint8_t device, uint8_t func) {
    uint32_t bar0 = pci_read_dword(bus, device, func, PCI_BAR0);
    if (bar0 & 0x1u) {
        serial_puts("[usb] BAR0 is an I/O BAR, not MMIO\n");
        return -1;
    }

    uint64_t mmio_phys = bar0 & 0xFFFFFFF0u;
    if (((bar0 >> 1) & 0x3u) == 0x2u) {
        uint32_t bar1 = pci_read_dword(bus, device, func, PCI_BAR1);
        mmio_phys |= ((uint64_t)bar1 & 0xFFFFFFF0u) << 32;
    }
    if (mmio_phys == 0) {
        serial_puts("[usb] BAR0 is unassigned\n");
        return -1;
    }

    pci_enable_bus_master(bus, device, func);

    page_table_t* pt = vmm_get_current_page_table();
    if (!pt) return -1;

    uint64_t map_base = mmio_phys & ~0xFFFULL;
    for (uint32_t page = 0; page < XHCI_MMIO_PAGES; page++) {
        uint64_t offset = (uint64_t)page * XHCI_PAGE_SIZE;
        if (vmm_map_page(pt, KERNEL_BASE + map_base + offset,
                         map_base + offset,
                         PTE_PRESENT | PTE_WRITE | PTE_NOCACHE | PAGE_NX) != 0) {
            serial_puts("[usb] failed to map MMIO\n");
            return -1;
        }
    }

    xhci.mmio = (volatile uint32_t*)(uintptr_t)(KERNEL_BASE + mmio_phys);
    return 0;
}

static int xhci_init_locked(void) {
    memset(&xhci, 0, sizeof(xhci));
    memset(devices, 0, sizeof(devices));
    controller_found = 0;
    device_count = 0;
    hid_keyboard_count = 0;
    hid_report_count = 0;
    hub_count = 0;
    pending_port_changes = 0;
    memset(port_connected, 0, sizeof(port_connected));
    hub_poll_ticks = 0;

    uint8_t bus = 0, device = 0, func = 0;
    if (xhci_find_pci(&bus, &device, &func) != 0) {
        serial_puts("[usb] no xHCI controller\n");
        return 0;
    }

    serial_printf("[usb] xHCI controller found at %02x:%02x.%d\n",
                  bus, device, func);
    controller_found = 1;

    if (xhci_map_mmio(bus, device, func) != 0) return 0;

    uint8_t cap_length = (uint8_t)xhci_read32(XHCI_CAP_CAPLENGTH);
    uint16_t version = (uint16_t)(xhci_read32(XHCI_CAP_CAPLENGTH) >> 16);
    uint32_t hcs1 = xhci_read32(XHCI_CAP_HCSPARAMS1);
    uint32_t hcc1 = xhci_read32(XHCI_CAP_HCCPARAMS1);

    xhci.caplen = cap_length;
    xhci.db_off = xhci_read32(XHCI_CAP_DBOFF) & ~0x3u;
    xhci.rt_off = xhci_read32(XHCI_CAP_RTSOFF) & ~0x1Fu;
    xhci.max_slots = (uint8_t)XHCI_HCS1_MAX_SLOTS(hcs1);
    xhci.max_ports = (uint8_t)XHCI_HCS1_MAX_PORTS(hcs1);
    if (xhci.max_ports > XHCI_MAX_PORTS) xhci.max_ports = XHCI_MAX_PORTS;
    xhci.csz = (hcc1 & XHCI_HCC1_CSZ) ? 1 : 0;

    if (xhci.caplen < 0x20 || xhci.max_slots == 0 || xhci.max_slots > XHCI_MAX_SLOTS ||
        xhci.max_ports == 0) {
        serial_puts("[usb] implausible capability registers\n");
        return 0;
    }

    serial_printf("[usb] xHCI %x.%02x slots=%u ports=%u caplen=%u\n",
                  version >> 8, version & 0xFF, xhci.max_slots,
                  xhci.max_ports, xhci.caplen);

    if (xhci_controller_reset() != 0) return 0;
    if (xhci_start_controller() != 0) {
        serial_puts("[usb] xHCI start failed\n");
        return 0;
    }

    serial_puts("[usb] xHCI running\n");
    xhci_scan_ports();

    /* Let the shell's keyboard poll drain HID events and notice hotplug.
     * Without a keyboard the hook is still useful for port changes, so it is
     * registered whenever the controller is running. */
    keyboard_set_poll_hook(xhci_poll);
    return 0;
}

int xhci_init(void) {
    io_lock();
    int rc = xhci_init_locked();
    io_unlock();
    return rc;
}

int xhci_ready(void) {
    return controller_found && xhci.running;
}

int xhci_device_count(void) {
    return device_count;
}

int xhci_hid_keyboard_count(void) {
    return hid_keyboard_count;
}

int xhci_hid_report_count(void) {
    return hid_report_count;
}

int xhci_hub_count(void) {
    return hub_count;
}

void xhci_poll(void) {
    io_lock();
    if (!xhci.running || poll_active) {
        io_unlock();
        return;
    }
    poll_active = 1;

    for (int round = 0; round < XHCI_POLL_ROUNDS; round++) {
        xhci_trb_t event;
        while (xhci_pop_event(&event)) {
            xhci_dispatch_event(&event);
        }

        if (pending_port_changes == 0) break;

        uint32_t changes = pending_port_changes;
        pending_port_changes = 0;
        for (uint8_t port = 1; port <= xhci.max_ports; port++) {
            if (changes & (1u << (port - 1u))) {
                xhci_process_port_change(port);
            }
        }
    }

    /* Poll hubs occasionally; a hub's status-change endpoint is not armed,
     * so a bounded port scan is the hotplug source for downstream devices. */
    hub_poll_ticks++;
    if ((hub_poll_ticks & XHCI_HUB_POLL_MASK) == 0) {
        for (int i = 0; i < XHCI_MAX_DEVICES; i++) {
            if (devices[i].in_use && devices[i].hub) {
                xhci_hub_check_ports(&devices[i]);
            }
        }
    }

    poll_active = 0;
    io_unlock();
}
