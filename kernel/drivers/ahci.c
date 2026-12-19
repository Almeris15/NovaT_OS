#include <drivers/ahci.h>
#include <drivers/block.h>
#include <drivers/pci.h>
#include <drivers/serial.h>
#include <mm/heap.h>
#include <mm/paging.h>
#include <mm/vmm.h>
#include <lib/string.h>
#include <task/io_lock.h>

#ifndef STORAGE_ABSENT
#define STORAGE_ABSENT 0
#endif

#define AHCI_MAX_PORTS 32
#define AHCI_TIMEOUT   10000000
#define AHCI_DETECT_TIMEOUT 20000
#define AHCI_LINK_TIMEOUT   200000
/* The command table is 4096 bytes; the register FIS and ACMD areas take the
 * first 0x80 bytes, leaving room for 248 16-byte PRDT entries. */
#define AHCI_MAX_PRDT  248

/* Generic host control registers */
#define AHCI_CAP       0x00
#define AHCI_GHC       0x04
#define AHCI_IS        0x08
#define AHCI_PI        0x0C
#define AHCI_VS        0x10

#define AHCI_GHC_HR    (1u << 0)
#define AHCI_GHC_IE    (1u << 1)
#define AHCI_GHC_AE    (1u << 31)

/* Port register offsets from the port base (0x100 + port * 0x80) */
#define AHCI_PX_CLB    0x00
#define AHCI_PX_CLBU   0x04
#define AHCI_PX_FB     0x08
#define AHCI_PX_FBU    0x0C
#define AHCI_PX_IS     0x10
#define AHCI_PX_IE     0x14
#define AHCI_PX_CMD    0x18
#define AHCI_PX_TFD    0x20
#define AHCI_PX_SIG    0x24
#define AHCI_PX_SSTS   0x28
#define AHCI_PX_SCTL   0x2C
#define AHCI_PX_SERR   0x30
#define AHCI_PX_SACT   0x34
#define AHCI_PX_CI     0x38

#define AHCI_PX_CMD_ST   (1u << 0)
#define AHCI_PX_CMD_SUD  (1u << 1)
#define AHCI_PX_CMD_POD  (1u << 2)
#define AHCI_PX_CMD_FRE  (1u << 4)
#define AHCI_PX_CMD_FR   (1u << 14)
#define AHCI_PX_CMD_CR   (1u << 15)

#define AHCI_PX_IS_TFES  (1u << 30)
#define AHCI_PX_TFD_ERR  (1u << 0)

#define AHCI_CMD_READ_DMA      0xC8
#define AHCI_CMD_WRITE_DMA     0xCA
#define AHCI_CMD_READ_DMA_EXT  0x25
#define AHCI_CMD_WRITE_DMA_EXT 0x35
#define AHCI_CMD_IDENTIFY      0xEC
#define AHCI_CMD_FLUSH_CACHE   0xE7
#define AHCI_CMD_FLUSH_CACHE_EXT 0xEA

typedef struct __attribute__((packed)) {
    uint64_t dba;
    uint32_t reserved;
    uint32_t dbc;
} ahci_prdt_t;

typedef struct {
    int index;
    int port;
    volatile uint32_t* mmio;
    uint64_t clb_phys;
    uint64_t fis_phys;
    uint64_t ct_phys;
    uint64_t sectors;
    uint8_t lba48;
    char name[8];
} ahci_port_t;

static ahci_port_t port_slots[AHCI_MAX_PORTS];
static ahci_port_t* ports[AHCI_MAX_PORTS];
static int port_count = 0;

static inline uint32_t ahci_read32(volatile uint32_t* mmio, uint32_t offset) {
    return mmio[offset / 4];
}

static inline void ahci_write32(volatile uint32_t* mmio, uint32_t offset, uint32_t value) {
    mmio[offset / 4] = value;
}

static uint32_t port_base(int port) {
    return 0x100u + (uint32_t)port * 0x80u;
}

static int ahci_wait_clear(volatile uint32_t* mmio, uint32_t offset, uint32_t mask) {
    for (int i = 0; i < AHCI_TIMEOUT; i++) {
        if (!(ahci_read32(mmio, offset) & mask)) return 0;
    }
    return -1;
}

static int ahci_wait_set(volatile uint32_t* mmio, uint32_t offset, uint32_t mask) {
    for (int i = 0; i < AHCI_TIMEOUT; i++) {
        if (ahci_read32(mmio, offset) & mask) return 0;
    }
    return -1;
}

/* After an HBA reset the link may take a moment to report DET=3 (device
 * present and communication established). Poll instead of sampling once,
 * otherwise a real drive can be skipped on boot. Empty ports are detected
 * with a short first phase so they do not spin the full link timeout. */
static int ahci_wait_link(volatile uint32_t* mmio, int port) {
    uint32_t pb = port_base(port);
    uint32_t det = 0;

    for (int i = 0; i < AHCI_DETECT_TIMEOUT; i++) {
        det = ahci_read32(mmio, pb + AHCI_PX_SSTS) & 0x0F;
        if (det != 0) break;
    }
    if (det == 0) return -1;  /* DET=0: no device attached. */

    /* DET=1 (device detected, communication not established) settles to 3
     * once the PHY has finished training. */
    for (int i = 0; i < AHCI_LINK_TIMEOUT; i++) {
        det = ahci_read32(mmio, pb + AHCI_PX_SSTS) & 0x0F;
        if (det == 0x03) return 0;
    }
    return -1;
}

static int ahci_issue(ahci_port_t* p, uint8_t command, uint32_t lba,
                      uint16_t count, void* buffer, uint32_t bytes, int write) {
    page_table_t* pt = vmm_get_current_page_table();
    if (!pt) return -1;

    uint8_t* ct = (uint8_t*)(p->ct_phys + KERNEL_BASE);
    uint8_t* clb = (uint8_t*)(p->clb_phys + KERNEL_BASE);
    memset(ct, 0, 4096);
    memset(clb, 0, 1024);

    /* Host-to-device register FIS (first 20 of 64 bytes). */
    int lba28 = (command == AHCI_CMD_READ_DMA || command == AHCI_CMD_WRITE_DMA);
    ct[0] = 0x27;          /* FIS type: H2D */
    ct[1] = 0x80;          /* C=1 */
    ct[2] = command;
    ct[3] = 0;             /* features */
    ct[4] = (uint8_t)(lba & 0xFF);
    ct[5] = (uint8_t)((lba >> 8) & 0xFF);
    ct[6] = (uint8_t)((lba >> 16) & 0xFF);
    if (lba28) {
        /* LBA28 keeps bits 27..24 in the low nibble of the device register. */
        ct[7] = (uint8_t)(0x40 | ((lba >> 24) & 0x0F));
        ct[8] = 0;
    } else {
        ct[7] = 0x40;      /* LBA mode */
        ct[8] = (uint8_t)((lba >> 24) & 0xFF);
    }
    ct[9] = 0;
    ct[10] = 0;
    ct[11] = 0;
    ct[12] = (uint8_t)(count & 0xFF);
    ct[13] = (uint8_t)((count >> 8) & 0xFF);

    int entries = 0;
    if (bytes > 0) {
        ahci_prdt_t* prdt = (ahci_prdt_t*)(ct + 128);
        uint64_t vaddr = (uint64_t)buffer;
        uint32_t remaining = bytes;

        while (remaining > 0 && entries < AHCI_MAX_PRDT) {
            uint32_t page_offset = (uint32_t)(vaddr & 0xFFF);
            uint32_t chunk = 4096U - page_offset;
            if (chunk > remaining) chunk = remaining;

            uint64_t paddr = vmm_get_physical(pt, vaddr);
            if (paddr == 0) {
                serial_printf("[ahci] %s: PRDT translation failed\n", p->name);
                return -1;
            }

            prdt[entries].dba = paddr;
            prdt[entries].reserved = 0;
            prdt[entries].dbc = (chunk - 1);
            if (remaining == chunk) {
                prdt[entries].dbc |= (1u << 31); /* interrupt on completion */
            }

            vaddr += chunk;
            remaining -= chunk;
            entries++;
        }

        if (remaining != 0) {
            serial_printf("[ahci] %s: PRDT overflow\n", p->name);
            return -1;
        }
    }

    /* Command header slot 0. */
    uint32_t* hdr = (uint32_t*)clb;
    hdr[0] = (5u << 0) |                    /* CFL: 20-byte FIS */
             (write ? (1u << 6) : 0) |      /* W */
             (1u << 10) |                   /* C: clear busy on completion */
             ((uint32_t)entries << 16);     /* PRDTL */
    hdr[1] = 0;
    hdr[2] = (uint32_t)p->ct_phys;
    hdr[3] = (uint32_t)(p->ct_phys >> 32);

    __asm__ __volatile__("mfence" ::: "memory");

    uint32_t pb = port_base(p->port);
    ahci_write32(p->mmio, pb + AHCI_PX_IS, 0xFFFFFFFF);
    ahci_write32(p->mmio, pb + AHCI_PX_CI, 1);

    for (int i = 0; i < AHCI_TIMEOUT; i++) {
        uint32_t ci = ahci_read32(p->mmio, pb + AHCI_PX_CI);
        uint32_t is = ahci_read32(p->mmio, pb + AHCI_PX_IS);
        if (!(ci & 1) || (is & AHCI_PX_IS_TFES)) break;
    }

    uint32_t ci = ahci_read32(p->mmio, pb + AHCI_PX_CI);
    uint32_t is = ahci_read32(p->mmio, pb + AHCI_PX_IS);
    uint32_t tfd = ahci_read32(p->mmio, pb + AHCI_PX_TFD);
    ahci_write32(p->mmio, pb + AHCI_PX_IS, 0xFFFFFFFF);

    if (ci & 1) {
        serial_printf("[ahci] %s: command timeout\n", p->name);
        return -1;
    }
    if ((is & AHCI_PX_IS_TFES) || (tfd & AHCI_PX_TFD_ERR)) {
        serial_printf("[ahci] %s: task file error is=%x tfd=%x\n",
                      p->name, is, tfd);
        return -1;
    }

    return 0;
}

static int ahci_identify(ahci_port_t* p) {
    uint64_t id_phys = paging_alloc_frame();
    if (!id_phys) return -1;

    uint8_t* identify = (uint8_t*)(id_phys + KERNEL_BASE);
    memset(identify, 0, 512);

    if (ahci_issue(p, AHCI_CMD_IDENTIFY, 0, 1, identify, 512, 0) != 0) {
        paging_free_frame(id_phys);
        return -1;
    }

    uint16_t* words = (uint16_t*)identify;
    p->lba48 = ((words[83] & 0x0400) && (words[86] & 0x0400)) ? 1 : 0;
    if (p->lba48) {
        p->sectors = ((uint64_t)words[103] << 48) |
                     ((uint64_t)words[102] << 32) |
                     ((uint64_t)words[101] << 16) |
                     (uint64_t)words[100];
    } else {
        p->sectors = ((uint32_t)words[61] << 16) | words[60];
    }

    paging_free_frame(id_phys);
    return p->sectors > 0 ? 0 : -1;
}

static void ahci_port_release(ahci_port_t* p) {
    uint32_t pb = port_base(p->port);
    ahci_write32(p->mmio, pb + AHCI_PX_CMD, 0);
    if (p->clb_phys) paging_free_frame(p->clb_phys);
    if (p->fis_phys) paging_free_frame(p->fis_phys);
    if (p->ct_phys) paging_free_frame(p->ct_phys);
    p->clb_phys = 0;
    p->fis_phys = 0;
    p->ct_phys = 0;
}

static int ahci_port_init(ahci_port_t* p) {
    uint32_t pb = port_base(p->port);
    volatile uint32_t* mmio = p->mmio;

    uint32_t cmd = ahci_read32(mmio, pb + AHCI_PX_CMD);
    if (cmd & AHCI_PX_CMD_ST) {
        ahci_write32(mmio, pb + AHCI_PX_CMD, cmd & ~AHCI_PX_CMD_ST);
        if (ahci_wait_clear(mmio, pb + AHCI_PX_CMD, AHCI_PX_CMD_CR) != 0) {
            return -1;
        }
    }
    cmd = ahci_read32(mmio, pb + AHCI_PX_CMD);
    if (cmd & AHCI_PX_CMD_FRE) {
        ahci_write32(mmio, pb + AHCI_PX_CMD, cmd & ~AHCI_PX_CMD_FRE);
        if (ahci_wait_clear(mmio, pb + AHCI_PX_CMD, AHCI_PX_CMD_FR) != 0) {
            return -1;
        }
    }

    ahci_write32(mmio, pb + AHCI_PX_SERR, 0xFFFFFFFF);
    ahci_write32(mmio, pb + AHCI_PX_IS, 0xFFFFFFFF);
    ahci_write32(mmio, pb + AHCI_PX_IE, 0);

    p->clb_phys = paging_alloc_frame();
    p->fis_phys = paging_alloc_frame();
    p->ct_phys = paging_alloc_frame();
    if (!p->clb_phys || !p->fis_phys || !p->ct_phys) {
        ahci_port_release(p);
        return -1;
    }

    memset((void*)(p->clb_phys + KERNEL_BASE), 0, 4096);
    memset((void*)(p->fis_phys + KERNEL_BASE), 0, 4096);
    memset((void*)(p->ct_phys + KERNEL_BASE), 0, 4096);

    ahci_write32(mmio, pb + AHCI_PX_CLB, (uint32_t)p->clb_phys);
    ahci_write32(mmio, pb + AHCI_PX_CLBU, (uint32_t)(p->clb_phys >> 32));
    ahci_write32(mmio, pb + AHCI_PX_FB, (uint32_t)p->fis_phys);
    ahci_write32(mmio, pb + AHCI_PX_FBU, (uint32_t)(p->fis_phys >> 32));

    cmd = ahci_read32(mmio, pb + AHCI_PX_CMD);
    ahci_write32(mmio, pb + AHCI_PX_CMD,
                 cmd | AHCI_PX_CMD_FRE | AHCI_PX_CMD_SUD | AHCI_PX_CMD_POD);
    if (ahci_wait_set(mmio, pb + AHCI_PX_CMD, AHCI_PX_CMD_FR) != 0) {
        ahci_port_release(p);
        return -1;
    }

    cmd = ahci_read32(mmio, pb + AHCI_PX_CMD);
    ahci_write32(mmio, pb + AHCI_PX_CMD, cmd | AHCI_PX_CMD_ST);
    if (ahci_wait_set(mmio, pb + AHCI_PX_CMD, AHCI_PX_CMD_CR) != 0) {
        ahci_port_release(p);
        return -1;
    }

    /* PxSIG is only valid once the port is running. Reject anything that is
     * not a plain ATA disk (ATAPI reports 0xEB140101, SATA bridges differ). */
    uint32_t signature = ahci_read32(mmio, pb + AHCI_PX_SIG);
    if (signature != 0x00000101) {
        ahci_port_release(p);
        return 1;
    }

    if (ahci_identify(p) != 0) {
        ahci_port_release(p);
        return -1;
    }
    return 0;
}

static int ahci_init_locked(void) {
    port_count = 0;
    memset(port_slots, 0, sizeof(port_slots));
    memset(ports, 0, sizeof(ports));

    if (STORAGE_ABSENT) {
        serial_puts("[ahci] storage absent (STORAGE_ABSENT=1), skipping probe\n");
        return 0;
    }

    uint8_t bus, device, func;
    if (pci_find_device(0x01, 0x06, &bus, &device, &func) != 0) {
        serial_puts("[ahci] No SATA controller found\n");
        return 0;
    }

    if (!(pci_read_byte(bus, device, func, PCI_PROG_IF) & 0x01)) {
        serial_puts("[ahci] SATA controller is not in AHCI mode\n");
        return 0;
    }

    uint32_t bar5 = pci_read_dword(bus, device, func, PCI_BAR5);
    if (bar5 & 0x1) {
        serial_puts("[ahci] BAR5 is not memory mapped\n");
        return 0;
    }

    uint64_t abar = (uint64_t)(bar5 & 0xFFFFFFF0u);
    if (((bar5 >> 1) & 0x3) == 0x2) {
        uint32_t bar6 = pci_read_dword(bus, device, func, PCI_BAR5 + 4);
        abar |= ((uint64_t)bar6 << 32);
    }
    if (abar == 0) {
        serial_puts("[ahci] BAR5 is unassigned\n");
        return 0;
    }

    pci_enable_bus_master(bus, device, func);

    uint64_t map_base = abar & ~0xFFFULL;
    page_table_t* pt = vmm_get_current_page_table();
    if (!pt) return 0;

    /* Place the ABAR at its direct-map alias in the kernel half. Mapping the
     * physical identity would install a supervisor device mapping in the
     * user half, which vmm_create_page_table() then copies into every user
     * address space. The direct map already covers 0..4 GiB, so this only
     * upgrades the alias to uncached. */
    for (uint64_t off = 0; off < 0x3000; off += 4096) {
        if (vmm_map_page(pt, KERNEL_BASE + map_base + off, map_base + off,
                         PTE_PRESENT | PTE_WRITE | PTE_NOCACHE | PAGE_NX) != 0) {
            serial_puts("[ahci] Failed to map ABAR\n");
            return 0;
        }
    }

    volatile uint32_t* mmio = (volatile uint32_t*)(uintptr_t)(KERNEL_BASE + abar);

    uint32_t ghc = ahci_read32(mmio, AHCI_GHC);
    ahci_write32(mmio, AHCI_GHC, ghc | AHCI_GHC_AE);
    ahci_write32(mmio, AHCI_GHC, ahci_read32(mmio, AHCI_GHC) | AHCI_GHC_HR);
    if (ahci_wait_clear(mmio, AHCI_GHC, AHCI_GHC_HR) != 0) {
        serial_puts("[ahci] HBA reset timed out\n");
        return 0;
    }
    ahci_write32(mmio, AHCI_GHC, ahci_read32(mmio, AHCI_GHC) | AHCI_GHC_AE);
    ahci_write32(mmio, AHCI_GHC, ahci_read32(mmio, AHCI_GHC) & ~AHCI_GHC_IE);

    uint32_t cap = ahci_read32(mmio, AHCI_CAP);
    uint32_t version = ahci_read32(mmio, AHCI_VS);
    uint32_t pi = ahci_read32(mmio, AHCI_PI);
    /* CAP.NP (bits 4:0) is the implemented-port count minus one. Bits 12:8
     * (NCS) are the command-slot count, not the port count, so masking the
     * wrong field truncates enumeration on controllers with fewer slots. */
    int max_ports = (int)((cap & 0x1F) + 1);
    if (max_ports > AHCI_MAX_PORTS) max_ports = AHCI_MAX_PORTS;

    serial_printf("[ahci] controller %02x:%02x.%d version=0x%08x ports=%d pi=%x\n",
                  bus, device, func, version, max_ports, pi);

    for (int port = 0; port < max_ports; port++) {
        if (!(pi & (1u << port))) continue;

        if (ahci_wait_link(mmio, port) != 0) continue;

        ahci_port_t* p = &port_slots[port_count];
        p->index = port_count;
        p->port = port;
        p->mmio = mmio;
        p->name[0] = 'a';
        p->name[1] = 'h';
        p->name[2] = 'c';
        p->name[3] = 'i';
        int name_len = 4;
        if (port_count >= 10) {
            p->name[name_len++] = (char)('0' + (port_count / 10) % 10);
        }
        p->name[name_len++] = (char)('0' + port_count % 10);
        p->name[name_len] = '\0';

        int init = ahci_port_init(p);
        if (init != 0) {
            if (init < 0) {
                serial_printf("[ahci] port %d initialization failed\n", port);
            }
            continue;
        }

        ports[port_count++] = p;
        serial_printf("[ahci] %s: port=%d %llu sectors (%s)\n",
                      p->name, port, (unsigned long long)p->sectors,
                      p->lba48 ? "LBA48" : "LBA28");
    }

    return port_count;
}

int ahci_init(void) {
    io_lock();
    int rc = ahci_init_locked();
    io_unlock();
    return rc;
}

int ahci_get_port_count(void) {
    return port_count;
}

const char* ahci_get_port_name(int index) {
    if (index < 0 || index >= port_count) return NULL;
    return ports[index]->name;
}

uint64_t ahci_get_port_sectors(int index) {
    if (index < 0 || index >= port_count) return 0;
    return ports[index]->sectors;
}

static int ahci_transfer_chunk(ahci_port_t* p, uint32_t lba, uint16_t count,
                               void* buffer, int write) {
    if (count == 0 || count > 256) return -1;
    if (!p->lba48 && ((uint64_t)lba + count) > (1ULL << 28)) return -1;

    uint8_t command;
    if (p->lba48) {
        command = write ? AHCI_CMD_WRITE_DMA_EXT : AHCI_CMD_READ_DMA_EXT;
    } else {
        command = write ? AHCI_CMD_WRITE_DMA : AHCI_CMD_READ_DMA;
    }

    /* PRDT addresses and lengths must be word aligned. Bounce odd buffers
     * through an aligned staging area so callers can pass any pointer. */
    void* dma_buffer = buffer;
    uint8_t* bounce = NULL;
    uint32_t bytes = (uint32_t)count * 512U;

    if ((uintptr_t)buffer & 0x1) {
        bounce = (uint8_t*)malloc(bytes);
        if (!bounce) return -1;
        if (write) memcpy(bounce, buffer, bytes);
        dma_buffer = bounce;
    }

    int rc = ahci_issue(p, command, lba, count, dma_buffer, bytes, write);

    if (bounce) {
        if (rc == 0 && !write) memcpy(buffer, bounce, bytes);
        free(bounce);
    }
    if (rc != 0) return -1;

    return (int)count;
}

static int ahci_transfer(ahci_port_t* p, uint32_t lba, uint16_t count,
                         void* buffer, int write) {
    if (!p || count == 0) return -1;
    if (!p->lba48 && ((uint64_t)lba + count) > (1ULL << 28)) return -1;
    /* The block layer uses 32-bit LBAs; reject transfers that would wrap. */
    if ((uint64_t)lba + count > 0xFFFFFFFFULL) return -1;
    if (p->sectors != 0 && (uint64_t)lba + count > p->sectors) return -1;

    uint8_t* ptr = (uint8_t*)buffer;
    uint16_t done = 0;
    while (done < count) {
        uint16_t chunk = (uint16_t)(count - done);
        if (chunk > 256) chunk = 256;
        int rc = ahci_transfer_chunk(p, lba + done, chunk, ptr, write);
        if (rc <= 0) return -1;
        done = (uint16_t)(done + chunk);
        ptr += (uint32_t)chunk * 512U;
    }

    if (write && ahci_flush(p->index) != 0) return -1;
    return (int)count;
}

int ahci_read(int index, uint32_t lba, uint16_t count, void* buffer) {
    if (index < 0 || index >= port_count) return -1;
    io_lock();
    int rc = ahci_transfer(ports[index], lba, count, buffer, 0);
    io_unlock();
    return rc;
}

int ahci_write(int index, uint32_t lba, uint16_t count, const void* buffer) {
    if (index < 0 || index >= port_count) return -1;
    io_lock();
    int rc = ahci_transfer(ports[index], lba, count, (void*)buffer, 1);
    io_unlock();
    return rc;
}

int ahci_flush(int index) {
    if (index < 0 || index >= port_count) return -1;
    io_lock();
    ahci_port_t* p = ports[index];
    uint8_t command = p->lba48 ? AHCI_CMD_FLUSH_CACHE_EXT : AHCI_CMD_FLUSH_CACHE;
    int rc = ahci_issue(p, command, 0, 0, NULL, 0, 0);
    io_unlock();
    return rc;
}

static int ahci_ops_read(void* ctx, uint32_t lba, uint16_t count, void* buffer) {
    ahci_port_t* p = (ahci_port_t*)ctx;
    return ahci_read(p->index, lba, count, buffer);
}

static int ahci_ops_write(void* ctx, uint32_t lba, uint16_t count, const void* buffer) {
    ahci_port_t* p = (ahci_port_t*)ctx;
    return ahci_write(p->index, lba, count, buffer);
}

static uint64_t ahci_ops_size(void* ctx) {
    ahci_port_t* p = (ahci_port_t*)ctx;
    return p->sectors;
}

static int ahci_ops_sync(void* ctx) {
    ahci_port_t* p = (ahci_port_t*)ctx;
    return ahci_flush(p->index);
}

int ahci_register_block_devices(void) {
    static block_ops_t ops = {
        .read = ahci_ops_read,
        .write = ahci_ops_write,
        .get_size = ahci_ops_size,
        .sync = ahci_ops_sync
    };

    int registered = 0;
    for (int i = 0; i < port_count; i++) {
        if (block_register(ports[i]->name, &ops, ports[i], 512) == 0) {
            registered++;
        }
    }
    return registered;
}
