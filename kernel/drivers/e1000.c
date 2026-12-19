/* G14: Intel 8254x (e1000) polled network driver.
 *
 * The supported VM profiles expose QEMU's `-device e1000` as an 82540EM
 * (8086:100e). Descriptor rings and packet buffers are physically contiguous
 * frames accessed through the higher-half direct map, matching the AHCI and
 * xHCI DMA paths.
 */

#include <drivers/e1000.h>
#include <drivers/pci.h>
#include <drivers/serial.h>
#include <mm/paging.h>
#include <mm/vmm.h>
#include <lib/string.h>
#include <task/io_lock.h>

#define E1000_VENDOR_INTEL 0x8086
#define E1000_DEV_82540EM  0x100E
#define E1000_DEV_82545EM  0x100F

/* Register offsets from BAR0. */
#define E1000_CTRL      0x0000
#define E1000_STATUS    0x0008
#define E1000_EERD      0x0014
#define E1000_ICR       0x00C0
#define E1000_ITR       0x00C4
#define E1000_IMS       0x00D0
#define E1000_IMC       0x00D8
#define E1000_RCTL      0x0100
#define E1000_TCTL      0x0400
#define E1000_TIPG      0x0410
#define E1000_RDBAL     0x2800
#define E1000_RDBAH     0x2804
#define E1000_RDLEN     0x2808
#define E1000_RDH       0x2810
#define E1000_RDT       0x2818
#define E1000_TDBAL     0x3800
#define E1000_TDBAH     0x3804
#define E1000_TDLEN     0x3808
#define E1000_TDH       0x3810
#define E1000_TDT       0x3818
#define E1000_MTA       0x5200
#define E1000_RAL0      0x5400
#define E1000_RAH0      0x5404

#define E1000_CTRL_RST  0x04000000u
#define E1000_CTRL_SLU  0x00000040u

#define E1000_STATUS_LU 0x00000002u

#define E1000_EERD_START 0x00000001u
#define E1000_EERD_DONE  0x00000010u

#define E1000_RCTL_EN    0x00000002u
#define E1000_RCTL_SBP   0x00000004u
#define E1000_RCTL_BAM   0x00008000u
#define E1000_RCTL_SECRC 0x04000000u

#define E1000_TCTL_EN    0x00000002u

#define E1000_RX_DESC_COUNT 16
#define E1000_TX_DESC_COUNT 16
#define E1000_BUFFER_SIZE   2048
#define E1000_DESC_SIZE     16
#define E1000_BAR_SIZE      0x20000

#define E1000_RX_STATUS_DD 0x01
#define E1000_RX_STATUS_EOP 0x02

#define E1000_TX_CMD_EOP  0x01
#define E1000_TX_CMD_IFCS 0x02
#define E1000_TX_CMD_RS   0x08
#define E1000_TX_STATUS_DD 0x01

typedef struct __attribute__((packed)) {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
} e1000_rx_desc_t;

typedef struct __attribute__((packed)) {
    uint64_t addr;
    uint16_t length;
    uint8_t cso;
    uint8_t cmd;
    uint8_t status;
    uint8_t css;
    uint16_t special;
} e1000_tx_desc_t;

static volatile uint32_t* e1000_mmio;
static int e1000_ready;
static int e1000_link;
static uint8_t e1000_station[6];

static e1000_rx_desc_t* rx_ring;
static e1000_tx_desc_t* tx_ring;
static uint64_t rx_ring_phys;
static uint64_t tx_ring_phys;
static uint8_t* rx_buffer[E1000_RX_DESC_COUNT];
static uint64_t rx_buffer_phys[E1000_RX_DESC_COUNT];
static uint8_t* tx_buffer;
static uint64_t tx_buffer_phys;
static uint32_t rx_cur;
static uint32_t tx_cur;
static uint64_t rx_frames;
static uint64_t tx_frames;
static uint64_t rx_errors;
static uint64_t tx_errors;

static uint32_t reg_read(uint32_t offset) {
    return e1000_mmio[offset / 4];
}

static void reg_write(uint32_t offset, uint32_t value) {
    e1000_mmio[offset / 4] = value;
}

static void e1000_delay(void) {
    for (uint32_t i = 0; i < 100000; i++) {
        __asm__ __volatile__("pause");
    }
}

static int e1000_wait_clear(uint32_t offset, uint32_t mask, uint32_t limit) {
    for (uint32_t i = 0; i < limit; i++) {
        if ((reg_read(offset) & mask) == 0) return 0;
        __asm__ __volatile__("pause");
    }
    return -1;
}

static int e1000_eeprom_read(uint8_t address, uint16_t* value) {
    reg_write(E1000_EERD, ((uint32_t)address << 2) | E1000_EERD_START);
    for (uint32_t i = 0; i < 100000; i++) {
        uint32_t data = reg_read(E1000_EERD);
        if (data & E1000_EERD_DONE) {
            *value = (uint16_t)(data >> 16);
            return 0;
        }
        __asm__ __volatile__("pause");
    }
    return -1;
}

static int e1000_read_mac(void) {
    uint32_t ral = reg_read(E1000_RAL0);
    uint32_t rah = reg_read(E1000_RAH0);

    e1000_station[0] = (uint8_t)(ral & 0xFF);
    e1000_station[1] = (uint8_t)((ral >> 8) & 0xFF);
    e1000_station[2] = (uint8_t)((ral >> 16) & 0xFF);
    e1000_station[3] = (uint8_t)((ral >> 24) & 0xFF);
    e1000_station[4] = (uint8_t)(rah & 0xFF);
    e1000_station[5] = (uint8_t)((rah >> 8) & 0xFF);

    int zero = 1;
    int ff = 1;
    for (int i = 0; i < 6; i++) {
        if (e1000_station[i] != 0x00) zero = 0;
        if (e1000_station[i] != 0xFF) ff = 0;
    }
    if (!zero && !ff && !(e1000_station[0] & 0x01)) return 0;

    uint16_t words[3];
    for (uint8_t i = 0; i < 3; i++) {
        if (e1000_eeprom_read(i, &words[i]) != 0) return -1;
    }
    e1000_station[0] = (uint8_t)(words[0] & 0xFF);
    e1000_station[1] = (uint8_t)(words[0] >> 8);
    e1000_station[2] = (uint8_t)(words[1] & 0xFF);
    e1000_station[3] = (uint8_t)(words[1] >> 8);
    e1000_station[4] = (uint8_t)(words[2] & 0xFF);
    e1000_station[5] = (uint8_t)(words[2] >> 8);

    zero = 1;
    ff = 1;
    for (int i = 0; i < 6; i++) {
        if (e1000_station[i] != 0x00) zero = 0;
        if (e1000_station[i] != 0xFF) ff = 0;
    }
    if (zero || ff || (e1000_station[0] & 0x01)) return -1;
    return 0;
}

static int e1000_alloc_rings(void) {
    rx_ring_phys = paging_alloc_frame();
    tx_ring_phys = paging_alloc_frame();
    tx_buffer_phys = paging_alloc_frame();
    if (!rx_ring_phys || !tx_ring_phys || !tx_buffer_phys) {
        serial_puts("[net] e1000: out of DMA frames\n");
        return -1;
    }

    rx_ring = (e1000_rx_desc_t*)(KERNEL_BASE + rx_ring_phys);
    tx_ring = (e1000_tx_desc_t*)(KERNEL_BASE + tx_ring_phys);
    tx_buffer = (uint8_t*)(KERNEL_BASE + tx_buffer_phys);
    memset(rx_ring, 0, 4096);
    memset(tx_ring, 0, 4096);
    memset(tx_buffer, 0, 4096);

    for (uint32_t i = 0; i < E1000_RX_DESC_COUNT; i++) {
        rx_buffer_phys[i] = paging_alloc_frame();
        if (!rx_buffer_phys[i]) {
            serial_puts("[net] e1000: out of receive buffers\n");
            return -1;
        }
        rx_buffer[i] = (uint8_t*)(KERNEL_BASE + rx_buffer_phys[i]);
        memset(rx_buffer[i], 0, 4096);
        rx_ring[i].addr = rx_buffer_phys[i];
        rx_ring[i].status = 0;
    }
    return 0;
}

static int e1000_probe(void) {
    /* Scan a bounded bus range: the supported QEMU profiles place the e1000 on
     * bus 0. Avoid the full 256-bus walk that pci_find_device() performs. */
    for (uint8_t bus = 0; bus < 16; bus++) {
        for (uint8_t device = 0; device < 32; device++) {
            uint16_t vendor = pci_read_word(bus, device, 0, PCI_VENDOR_ID);
            if (vendor == 0xFFFF) continue;
            uint8_t class_code = pci_read_byte(bus, device, 0, PCI_CLASS);
            uint8_t subclass = pci_read_byte(bus, device, 0, PCI_SUBCLASS);
            if (class_code != PCI_CLASS_NETWORK || subclass != 0x00) continue;

            uint16_t device_id = pci_read_word(bus, device, 0, PCI_DEVICE_ID);
            if (vendor != E1000_VENDOR_INTEL ||
                (device_id != E1000_DEV_82540EM && device_id != E1000_DEV_82545EM)) {
                serial_printf("[net] unsupported NIC %04x:%04x at %02x:%02x.0\n",
                              vendor, device_id, bus, device);
                continue;
            }

            uint32_t bar0 = pci_read_dword(bus, device, 0, PCI_BAR0);
            if (bar0 & 0x1) {
                serial_puts("[net] e1000: BAR0 is not a memory BAR\n");
                return -1;
            }
            uint64_t bar = (uint64_t)(bar0 & ~0xFULL);

            uint32_t command = pci_read_dword(bus, device, 0, PCI_COMMAND);
            pci_write_dword(bus, device, 0, PCI_COMMAND,
                            command | PCI_CMD_MEM_SPACE | PCI_CMD_BUS_MASTER);

            page_table_t* pt = vmm_get_current_page_table();
            if (!pt) return -1;
            for (uint64_t off = 0; off < E1000_BAR_SIZE; off += 4096) {
                if (vmm_map_page(pt, KERNEL_BASE + bar + off, bar + off,
                                 PTE_PRESENT | PTE_WRITE | PTE_NOCACHE | PAGE_NX) != 0) {
                    serial_puts("[net] e1000: failed to map BAR0\n");
                    return -1;
                }
            }
            e1000_mmio = (volatile uint32_t*)(uintptr_t)(KERNEL_BASE + bar);

            serial_printf("[net] e1000 %04x:%04x at %02x:%02x.0 bar=%lx\n",
                          vendor, device_id, bus, device, (unsigned long)bar);
            return 0;
        }
    }
    return -1;
}

static int e1000_init_locked(void) {
    if (e1000_ready) return 0;

    if (e1000_probe() != 0) {
        serial_puts("[net] no supported NIC (network disabled)\n");
        return -1;
    }

    reg_write(E1000_IMC, 0xFFFFFFFFu);
    reg_write(E1000_CTRL, reg_read(E1000_CTRL) | E1000_CTRL_RST);
    if (e1000_wait_clear(E1000_CTRL, E1000_CTRL_RST, 1000000) != 0) {
        serial_puts("[net] e1000: reset timed out\n");
        return -1;
    }
    e1000_delay();

    if (e1000_read_mac() != 0) {
        serial_puts("[net] e1000: no valid station address\n");
        return -1;
    }

    if (e1000_alloc_rings() != 0) return -1;

    for (uint32_t i = 0; i < 128; i++) reg_write(E1000_MTA + i * 4, 0);

    reg_write(E1000_RDBAL, (uint32_t)(rx_ring_phys & 0xFFFFFFFFu));
    reg_write(E1000_RDBAH, (uint32_t)(rx_ring_phys >> 32));
    reg_write(E1000_RDLEN, E1000_RX_DESC_COUNT * E1000_DESC_SIZE);
    reg_write(E1000_RDH, 0);
    reg_write(E1000_RDT, E1000_RX_DESC_COUNT - 1);

    reg_write(E1000_TDBAL, (uint32_t)(tx_ring_phys & 0xFFFFFFFFu));
    reg_write(E1000_TDBAH, (uint32_t)(tx_ring_phys >> 32));
    reg_write(E1000_TDLEN, E1000_TX_DESC_COUNT * E1000_DESC_SIZE);
    reg_write(E1000_TDH, 0);
    reg_write(E1000_TDT, 0);

    reg_write(E1000_CTRL, reg_read(E1000_CTRL) | E1000_CTRL_SLU);
    reg_write(E1000_RCTL, E1000_RCTL_EN | E1000_RCTL_SBP |
                          E1000_RCTL_BAM | E1000_RCTL_SECRC);
    reg_write(E1000_TCTL, E1000_TCTL_EN | (0x10u << 4) | (0x40u << 12));
    reg_write(E1000_TIPG, 10u | (8u << 10) | (6u << 20));

    reg_write(E1000_ICR, 0xFFFFFFFFu);
    e1000_link = 0;
    for (uint32_t i = 0; i < 1000000; i++) {
        if (reg_read(E1000_STATUS) & E1000_STATUS_LU) {
            e1000_link = 1;
            break;
        }
        __asm__ __volatile__("pause");
    }

    rx_cur = 0;
    tx_cur = 0;
    e1000_ready = 1;

    serial_printf("[net] e1000 mac=%02x:%02x:%02x:%02x:%02x:%02x link=%s\n",
                  e1000_station[0], e1000_station[1], e1000_station[2],
                  e1000_station[3], e1000_station[4], e1000_station[5],
                  e1000_link ? "up" : "down");
    return 0;
}

int e1000_init(void) {
    net_lock();
    int rc = e1000_init_locked();
    net_unlock();
    return rc;
}

int e1000_present(void) {
    return e1000_ready;
}

int e1000_link_up(void) {
    net_lock();
    if (e1000_ready) {
        e1000_link = (reg_read(E1000_STATUS) & E1000_STATUS_LU) != 0;
    }
    int link = e1000_link;
    net_unlock();
    return link;
}

const uint8_t* e1000_mac(void) {
    return e1000_ready ? e1000_station : 0;
}

static int e1000_tx_complete(uint32_t index) {
    volatile e1000_tx_desc_t* desc = &tx_ring[index];
    for (uint32_t i = 0; i < 2000000; i++) {
        if (desc->status & E1000_TX_STATUS_DD) return 0;
        __asm__ __volatile__("pause");
    }
    return -1;
}

int e1000_send(const void* frame, uint16_t len) {
    if (!e1000_ready || !e1000_link || !frame || len < 14 ||
        len > E1000_BUFFER_SIZE) {
        return -1;
    }

    net_lock();
    uint32_t index = tx_cur;
    e1000_tx_desc_t* desc = &tx_ring[index];
    if (desc->status & E1000_TX_STATUS_DD) {
        /* Previous use already completed; release it for reuse. */
        desc->status = 0;
    }

    memcpy(tx_buffer, frame, len);
    __asm__ __volatile__("mfence" ::: "memory");

    desc->addr = tx_buffer_phys;
    desc->length = len;
    desc->cso = 0;
    desc->cmd = E1000_TX_CMD_EOP | E1000_TX_CMD_IFCS | E1000_TX_CMD_RS;
    desc->status = 0;
    desc->css = 0;
    desc->special = 0;
    __asm__ __volatile__("mfence" ::: "memory");

    reg_write(E1000_TDT, (index + 1) % E1000_TX_DESC_COUNT);

    if (e1000_tx_complete(index) != 0) {
        tx_errors++;
        net_unlock();
        return -1;
    }
    desc->status = 0;
    tx_cur = (index + 1) % E1000_TX_DESC_COUNT;
    tx_frames++;
    net_unlock();
    return 0;
}

int e1000_receive(void* frame, uint16_t cap, uint16_t* out_len) {
    if (!e1000_ready || !frame || !out_len) return 0;

    net_lock();
    uint32_t index = rx_cur;
    volatile e1000_rx_desc_t* desc = &rx_ring[index];
    if (!(desc->status & E1000_RX_STATUS_DD)) {
        net_unlock();
        return 0;
    }

    uint16_t length = desc->length;
    uint8_t errors = desc->errors;
    uint8_t status = desc->status;

    desc->status = 0;
    reg_write(E1000_RDT, index);
    rx_cur = (index + 1) % E1000_RX_DESC_COUNT;

    if (errors || !(status & E1000_RX_STATUS_EOP) || length == 0 ||
        length > cap) {
        rx_errors++;
        net_unlock();
        return -1;
    }

    memcpy(frame, rx_buffer[index], length);
    __asm__ __volatile__("mfence" ::: "memory");
    *out_len = length;
    rx_frames++;
    net_unlock();
    return 1;
}

uint64_t e1000_rx_frames(void) { net_lock(); uint64_t v = rx_frames; net_unlock(); return v; }
uint64_t e1000_tx_frames(void) { net_lock(); uint64_t v = tx_frames; net_unlock(); return v; }
uint64_t e1000_rx_errors(void) { net_lock(); uint64_t v = rx_errors; net_unlock(); return v; }
uint64_t e1000_tx_errors(void) { net_lock(); uint64_t v = tx_errors; net_unlock(); return v; }
