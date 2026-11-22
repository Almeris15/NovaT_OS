#ifndef _AHCI_H
#define _AHCI_H

#include <stdint.h>

/* Initialize the first AHCI controller and register every attached port. */
int ahci_init(void);

/* Enumerated ports */
int ahci_get_port_count(void);
const char* ahci_get_port_name(int index);
uint64_t ahci_get_port_sectors(int index);

/* Sector I/O through the port command list. */
int ahci_read(int index, uint32_t lba, uint16_t count, void* buffer);
int ahci_write(int index, uint32_t lba, uint16_t count, const void* buffer);
int ahci_flush(int index);

/* Register every initialized port as a block device (ahci0, ahci1, ...). */
int ahci_register_block_devices(void);

#endif
