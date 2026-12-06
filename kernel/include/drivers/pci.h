#ifndef _PCI_H
#define _PCI_H

#include <stdint.h>

/* PCI Configuration Space Access */
#define PCI_CONFIG_ADDRESS  0xCF8
#define PCI_CONFIG_DATA     0xCFC

/* PCI Device Classes (base class codes) */
#define PCI_CLASS_UNCLASSIFIED     0x00
#define PCI_CLASS_STORAGE          0x01
#define PCI_CLASS_NETWORK          0x02
#define PCI_CLASS_DISPLAY          0x03
#define PCI_CLASS_MULTIMEDIA       0x04
#define PCI_CLASS_MEMORY           0x05
#define PCI_CLASS_BRIDGE           0x06
#define PCI_CLASS_COMMUNICATION    0x07
#define PCI_CLASS_SYSTEM           0x08
#define PCI_CLASS_INPUT            0x09
#define PCI_CLASS_DOCKING          0x0A
#define PCI_CLASS_PROCESSOR        0x0B
#define PCI_CLASS_SERIAL_BUS       0x0C
#define PCI_CLASS_WIRELESS         0x0D
#define PCI_CLASS_INTELLIGENT_IO   0x0E
#define PCI_CLASS_SATELLITE        0x0F
#define PCI_CLASS_ENCRYPTION       0x10
#define PCI_CLASS_DATA_ACQUISITION 0x11
#define PCI_CLASS_DEVICE           0xFF  /* Device does not fit any defined class */

/* PCI Device Classes (class/subclass combinations) */
#define PCI_CLASS_STORAGE_IDE  0x0101  /* IDE controller */

/* PCI Header Type 0 offsets */
#define PCI_VENDOR_ID      0x00
#define PCI_DEVICE_ID      0x02
#define PCI_COMMAND        0x04
#define PCI_STATUS         0x06
#define PCI_REVISION_ID    0x08
#define PCI_PROG_IF        0x09
#define PCI_SUBCLASS       0x0A
#define PCI_CLASS          0x0B
#define PCI_CACHE_LINE     0x0C
#define PCI_LATENCY        0x0D
#define PCI_HEADER_TYPE    0x0E
#define PCI_BIST           0x0F
#define PCI_BAR0           0x10
#define PCI_BAR1           0x14
#define PCI_BAR2           0x18
#define PCI_BAR3           0x1C
#define PCI_BAR4           0x20
#define PCI_BAR5           0x24
#define PCI_INTERRUPT_LINE 0x3C
#define PCI_INTERRUPT_PIN  0x3D

/* PCI Header Type flags */
#define PCI_HEADER_TYPE_MULTIFUNCTION 0x80  /* Bit 7: multi-function device */

/* Bus Master IDE BAR (usually BAR4 for IDE controllers) */
#define PCI_BAR_BMIDE      PCI_BAR4

/* PCI Command register bits */
#define PCI_CMD_IO_SPACE    0x01
#define PCI_CMD_MEM_SPACE   0x02
#define PCI_CMD_BUS_MASTER  0x04
#define PCI_CMD_SPECIAL     0x08
#define PCI_CMD_MEM_WRITE   0x10
#define PCI_CMD_VGA_SNOOP   0x20
#define PCI_CMD_PARITY      0x40
#define PCI_CMD_SERR        0x80
#define PCI_CMD_FAST_B2B    0x100

/* Maximum number of PCI devices the enumeration buffer can hold */
#define PCI_MAX_DEVICES 256

/*
 * PCI device information gathered during enumeration.
 */
typedef struct {
    uint8_t bus;
    uint8_t device;
    uint8_t function;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t prog_if;
    uint8_t revision_id;
    uint8_t header_type;
    uint32_t bars[6];
    uint8_t irq_line;
    uint8_t irq_pin;
} pci_device_t;

/* Read PCI config dword */
static inline uint32_t pci_read_dword(uint8_t bus, uint8_t device, uint8_t func, uint8_t offset) {
    uint32_t address = (1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)device << 11) | ((uint32_t)func << 8) | (offset & 0xFC);
    __asm__ __volatile__("outl %0, %1" : : "a"(address), "Nd"((uint16_t)PCI_CONFIG_ADDRESS));
    uint32_t data;
    __asm__ __volatile__("inl %1, %0" : "=a"(data) : "Nd"((uint16_t)PCI_CONFIG_DATA));
    return data;
}

/* Read PCI config word */
static inline uint16_t pci_read_word(uint8_t bus, uint8_t device, uint8_t func, uint8_t offset) {
    uint32_t dword = pci_read_dword(bus, device, func, offset & 0xFC);
    return (offset & 2) ? (dword >> 16) : (dword & 0xFFFF);
}

/* Read PCI config byte */
static inline uint8_t pci_read_byte(uint8_t bus, uint8_t device, uint8_t func, uint8_t offset) {
    uint32_t dword = pci_read_dword(bus, device, func, offset & 0xFC);
    return (dword >> ((offset & 3) * 8)) & 0xFF;
}

/* Write PCI config dword */
static inline void pci_write_dword(uint8_t bus, uint8_t device, uint8_t func, uint8_t offset, uint32_t value) {
    uint32_t address = (1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)device << 11) | ((uint32_t)func << 8) | (offset & 0xFC);
    uint16_t port = PCI_CONFIG_ADDRESS;
    uint16_t data_port = PCI_CONFIG_DATA;
    __asm__ __volatile__("outl %0, %1" : : "a"(address), "d"(port));
    __asm__ __volatile__("outl %0, %1" : : "a"(value), "d"(data_port));
}

/* Scan PCI bus for a device with given class/subclass */
int pci_find_device(uint8_t class_code, uint8_t subclass, uint8_t* bus_out, uint8_t* device_out, uint8_t* func_out);

/* Get Bus Master IDE base address from PCI config */
uint16_t pci_get_bmide_base(uint8_t bus, uint8_t device, uint8_t func);

/* Enable bus mastering on PCI device */
void pci_enable_bus_master(uint8_t bus, uint8_t device, uint8_t func);

/*
 * Enumerate all PCI devices on all buses.
 *
 * Scans every bus/device/function and fills the devices array with the
 * configuration of every device whose vendor ID is not 0xFFFF.
 * Returns the number of devices found (never more than max_devices).
 * If devices is NULL or max_devices is <= 0, returns 0.
 */
int pci_enumerate_all(pci_device_t* devices, int max_devices);

/* Print a single PCI device's information to serial. */
void pci_print_device(const pci_device_t* dev);

/* Enumerate all PCI devices and report them to serial. */
void pci_enumerate_and_report(void);

/* QEMU machine profile detection: the q35 host bridge is Intel 8086:29c0,
 * while i440FX (pc) is 8086:1237. Used to select the LAPIC timer profile. */
int pci_host_bridge_is_q35(void);
int pci_host_bridge_is_pc(void);

#endif
