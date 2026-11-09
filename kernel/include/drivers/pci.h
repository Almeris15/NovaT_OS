#ifndef _PCI_H
#define _PCI_H

#include <stdint.h>

/* PCI Configuration Space Access */
#define PCI_CONFIG_ADDRESS  0xCF8
#define PCI_CONFIG_DATA     0xCFC

/* PCI Device Classes */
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

/* Read PCI config dword */
static inline uint32_t pci_read_dword(uint8_t bus, uint8_t device, uint8_t func, uint8_t offset) {
    uint32_t address = (1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)device << 11) | ((uint32_t)func << 8) | (offset & 0xFC);
    uint16_t port = PCI_CONFIG_ADDRESS;
    __asm__ __volatile__("outl %0, %1" : : "a"(address), "d"(port));
    uint32_t data;
    __asm__ __volatile__("inl %1, %0" : "=a"(data) : "d"(port));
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

#endif