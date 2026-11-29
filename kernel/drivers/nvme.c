#include <drivers/nvme.h>
#include <drivers/acpi.h>
#include <drivers/pci.h>
#include <mm/heap.h>
#include <mm/paging.h>
#include <stddef.h>
#include <lib/debug.h>

static uint32_t nvme_read_dword(nvme_controller_t* ctrl, uint32_t offset) {
    return ((volatile uint32_t*)(ctrl->mmio + offset))[0];
}

static void nvme_write_dword(nvme_controller_t* ctrl, uint32_t offset, uint32_t value) {
    ((volatile uint32_t*)(ctrl->mmio + offset))[0] = value;
}

int nvme_init(void) {
    uint8_t bus, device, func;
    if (pci_find_device(NVME_CLASS_CODE, NVME_SUBCLASS_CODE, &bus, &device, &func) != 0) {
        debug_print("NVMe: No NVMe controller found\n");
        return -1;
    }
    debug_print("NVMe: Found NVMe controller at %02x:%02x.%d\n", bus, device, func);
    return 0;
}

void nvme_shutdown(nvme_controller_t* ctrl) {
    if (!ctrl || !ctrl->mmio) return;
    nvme_write_dword(ctrl, NVME_CC, nvme_read_dword(ctrl, NVME_CC) & ~NVME_CC_EN);
}

int nvme_admin_cmd(nvme_controller_t* ctrl, nvme_admin_cmd_t* cmd, nvme_cqe_t* cqe, int timeout) {
    (void)ctrl; (void)cmd; (void)cqe; (void)timeout;
    return -1;
}

int nvme_io_cmd(nvme_controller_t* ctrl, int qid, nvme_io_cmd_t* cmd, nvme_cqe_t* cqe, int timeout) {
    (void)ctrl; (void)qid; (void)cmd; (void)cqe; (void)timeout;
    return -1;
}

int nvme_identify(nvme_controller_t* ctrl, void* buffer) {
    (void)ctrl; (void)buffer;
    return -1;
}

int nvme_read(nvme_controller_t* ctrl, uint32_t lba, uint16_t count, void* buffer) {
    (void)ctrl; (void)lba; (void)count; (void)buffer;
    return -1;
}

int nvme_write(nvme_controller_t* ctrl, uint32_t lba, uint16_t count, const void* buffer) {
    (void)ctrl; (void)lba; (void)count; (void)buffer;
    return -1;
}

int nvme_trim(nvme_controller_t* ctrl, uint32_t lba, uint32_t count) {
    (void)ctrl; (void)lba; (void)count;
    return -1;
}

int nvme_register_block_device(nvme_controller_t* ctrl, const char* name) {
    (void)ctrl; (void)name;
    return -1;
}
