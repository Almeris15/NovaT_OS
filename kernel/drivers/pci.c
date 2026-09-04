#include <drivers/pci.h>
#include <drivers/serial.h>

/* Scan PCI bus for a device with given class/subclass */
int pci_find_device(uint8_t class_code, uint8_t subclass, uint8_t* bus_out, uint8_t* device_out, uint8_t* func_out) {
    for (uint8_t bus = 0; bus < 256; bus++) {
        for (uint8_t device = 0; device < 32; device++) {
            for (uint8_t func = 0; func < 8; func++) {
                uint16_t vendor = pci_read_word(bus, device, func, PCI_VENDOR_ID);
                if (vendor == 0xFFFF) continue;  /* No device */
                
                uint8_t class = pci_read_byte(bus, device, func, PCI_CLASS);
                uint8_t sub = pci_read_byte(bus, device, func, PCI_SUBCLASS);
                
                if (class == class_code && sub == subclass) {
                    if (bus_out) *bus_out = bus;
                    if (device_out) *device_out = device;
                    if (func_out) *func_out = func;
                    return 0;
                }
            }
        }
    }
    return -1;
}

/* Get Bus Master IDE base address from PCI config (BAR4) */
uint16_t pci_get_bmide_base(uint8_t bus, uint8_t device, uint8_t func) {
    uint32_t bar = pci_read_dword(bus, device, func, PCI_BAR_BMIDE);
    if (bar & 0x1) {
        /* I/O space BAR */
        return (uint16_t)(bar & 0xFFFC);  /* Mask lower 2 bits */
    }
    return 0;
}

/* Enable bus mastering on PCI device */
void pci_enable_bus_master(uint8_t bus, uint8_t device, uint8_t func) {
    uint16_t cmd = pci_read_word(bus, device, func, PCI_COMMAND);
    cmd |= PCI_CMD_BUS_MASTER | PCI_CMD_IO_SPACE | PCI_CMD_MEM_SPACE;
    pci_write_dword(bus, device, func, PCI_COMMAND, cmd);
    serial_printf("[pci] Enabled bus master on %02x:%02x.%d\n", bus, device, func);
}