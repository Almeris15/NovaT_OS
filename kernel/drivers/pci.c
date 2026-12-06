#include <drivers/pci.h>
#include <drivers/serial.h>
#include <stddef.h>

/* Scan PCI bus for a device with given class/subclass */
int pci_find_device(uint8_t class_code, uint8_t subclass, uint8_t* bus_out, uint8_t* device_out, uint8_t* func_out) {
    for (int bus = 0; bus < 256; bus++) {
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

/*
 * Enumerate all PCI devices on all buses (256 buses x 32 devices x 8 functions).
 *
 * For each slot, function 0 is probed first. A slot is skipped entirely when
 * function 0 has vendor ID 0xFFFF (per PCI bridge rules). The header type of
 * function 0 is inspected for the multi-function bit (bit 7); when set, all
 * 8 functions of the device are scanned, otherwise only function 0 is.
 *
 * Every device with a valid vendor ID has its configuration registers read
 * and stored in the devices array. Returns the number of devices found,
 * never exceeding max_devices.
 */
int pci_enumerate_all(pci_device_t* devices, int max_devices) {
    int count = 0;

    if (devices == NULL || max_devices <= 0) {
        return 0;
    }

    for (int bus = 0; bus < 256; bus++) {
        for (int device = 0; device < 32; device++) {
            uint8_t bus8 = (uint8_t)bus;
            uint8_t dev8 = (uint8_t)device;

            /* Probe function 0 to determine whether the slot is present. */
            uint16_t vendor0 = pci_read_word(bus8, dev8, 0, PCI_VENDOR_ID);
            if (vendor0 == 0xFFFF) {
                continue;  /* No device at this slot */
            }

            /* Bit 7 of the header type byte indicates a multi-function device. */
            uint8_t header_type0 = pci_read_byte(bus8, dev8, 0, PCI_HEADER_TYPE);
            int func_limit = (header_type0 & PCI_HEADER_TYPE_MULTIFUNCTION) ? 8 : 1;

            for (int func = 0; func < func_limit; func++) {
                uint8_t func8 = (uint8_t)func;

                uint16_t vendor = pci_read_word(bus8, dev8, func8, PCI_VENDOR_ID);
                if (vendor == 0xFFFF) {
                    continue;  /* No device at this function */
                }

                if (count >= max_devices) {
                    return count;
                }

                pci_device_t* dev = &devices[count];
                dev->bus = bus8;
                dev->device = dev8;
                dev->function = func8;
                dev->vendor_id = vendor;
                dev->device_id = pci_read_word(bus8, dev8, func8, PCI_DEVICE_ID);
                dev->class_code = pci_read_byte(bus8, dev8, func8, PCI_CLASS);
                dev->subclass = pci_read_byte(bus8, dev8, func8, PCI_SUBCLASS);
                dev->prog_if = pci_read_byte(bus8, dev8, func8, PCI_PROG_IF);
                dev->revision_id = pci_read_byte(bus8, dev8, func8, PCI_REVISION_ID);
                dev->header_type = pci_read_byte(bus8, dev8, func8, PCI_HEADER_TYPE);

                for (int i = 0; i < 6; i++) {
                    dev->bars[i] = pci_read_dword(bus8, dev8, func8,
                        (uint8_t)(PCI_BAR0 + i * 4));
                }

                dev->irq_line = pci_read_byte(bus8, dev8, func8, PCI_INTERRUPT_LINE);
                dev->irq_pin = pci_read_byte(bus8, dev8, func8, PCI_INTERRUPT_PIN);

                count++;
            }
        }
    }

    return count;
}

/* Print a single PCI device's information to serial. */
void pci_print_device(const pci_device_t* dev) {
    if (dev == NULL) {
        return;
    }

    serial_printf("[PCI] %02x:%02x.%d vendor=0x%04x device=0x%04x "
                  "class=0x%02x subclass=0x%02x prog_if=0x%02x rev=0x%02x\n",
                  dev->bus, dev->device, dev->function,
                  dev->vendor_id, dev->device_id,
                  dev->class_code, dev->subclass, dev->prog_if, dev->revision_id);

    serial_puts("  BARs:");
    for (int i = 0; i < 6; i++) {
        serial_printf(" %08x", dev->bars[i]);
    }
    serial_puts("\n");

    serial_printf("  header_type=0x%02x irq_line=%d irq_pin=%d\n",
                  dev->header_type, dev->irq_line, dev->irq_pin);
}

/* Enumerate all PCI devices and report them to serial. */
void pci_enumerate_and_report(void) {
    static pci_device_t devices[PCI_MAX_DEVICES];
    int count = pci_enumerate_all(devices, PCI_MAX_DEVICES);

    serial_printf("[PCI] Found %d devices\n", count);

    for (int i = 0; i < count; i++) {
        pci_print_device(&devices[i]);
    }
}

int pci_host_bridge_is_q35(void) {
    uint16_t vendor = pci_read_word(0, 0, 0, PCI_VENDOR_ID);
    uint16_t device = pci_read_word(0, 0, 0, PCI_DEVICE_ID);
    return vendor == 0x8086 && device == 0x29C0;
}

int pci_host_bridge_is_pc(void) {
    return !pci_host_bridge_is_q35();
}
