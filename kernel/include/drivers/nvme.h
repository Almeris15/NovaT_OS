#ifndef _NVME_H
#define _NVME_H

#include <stdint.h>

/* NVMe PCI Class:Subclass = 0x01:0x08 */
#define NVME_CLASS_CODE   0x01
#define NVME_SUBCLASS_CODE 0x08

/* NVMe Registers */
#define NVME_CAP        0x00
#define NVME_VS         0x08
#define NVME_INTMS      0x0C
#define NVME_INTMC      0x10
#define NVME_CC         0x14
#define NVME_CSTS       0x18
#define NVME_NSSR       0x1C
#define NVME_AQA        0x24
#define NVME_ASQ        0x28
#define NVME_ACQ        0x30

/* Controller Capabilities (CAP) */
#define NVME_CAP_MQES(mask)     (((mask) >> 1) & 0xFFFF)
#define NVME_CAP_CSS(mask)      (((mask) >> 8) & 0x3)
#define NVME_CAP_NSSRS          (1 << 16)
#define NVME_CAP_ONCS(mask)     (((mask) >> 28) & 0xF)
#define NVME_CAP_NPSS(mask)     (((mask) >> 32) & 0x7)
#define NVME_CAP_STS(mask)      (((mask) >> 37) & 0x7)
#define NVME_CAP_SSGAS(mask)    (((mask) >> 40) & 0xF)

/* Controller Status (CSTS) */
#define NVME_CSTS_RDY       (1 << 0)
#define NVME_CSTS_CFS       (1 << 1)
#define NVME_CSTS_HIPM      (1 << 2)
#define NVME_CSTS_NSSRS     (1 << 3)
#define NVME_CSTS_PPS       (1 << 4)
#define NVME_CSTS_NPS       (1 << 5)
#define NVME_CSTS_PP        (1 << 8)
#define NVME_CSTS_CRDRN     (1 << 12)
#define NVME_CSTS_DHRE      (1 << 16)

/* Controller Configuration (CC) */
#define NVME_CC_EN          (1 << 0)
#define NVME_CC_CSS_NVM     (1 << 4)
#define NVME_CC_MPS(mps)    (((mps) & 0xF) << 7)
#define NVME_CC_IOSQES(iosq) (((iosq) & 0xF) << 11)
#define NVME_CC_IOCQES(iocq) (((iocq) & 0xF) << 14)
#define NVME_CC_MPSMAX      (0xF << 20)

/* Admin Queue Entry */
typedef struct {
    uint64_t cdw0;
    uint64_t cdw1;
    uint64_t cdw2;
    uint64_t cdw3;
    uint64_t cdw4;
    uint64_t cdw5;
    uint64_t cdw6;
    uint64_t cdw7;
    uint64_t cdw8;
    uint64_t cdw9;
    uint64_t cdw10;
    uint64_t cdw11;
    uint64_t cdw12;
    uint64_t cdw13;
    uint64_t cdw14;
    uint64_t cdw15;
} nvme_admin_cmd_t;

/* I/O Queue Entry */
typedef struct {
    uint64_t cdw0;
    uint64_t cdw1;
    uint64_t cdw2;
    uint64_t cdw3;
    uint64_t cdw4;
    uint64_t cdw5;
    uint64_t cdw6;
    uint64_t cdw7;
    uint64_t cdw8;
    uint64_t cdw9;
    uint64_t cdw10;
    uint64_t cdw11;
    uint64_t cdw12;
    uint64_t cdw13;
    uint64_t cdw14;
    uint64_t cdw15;
} nvme_io_cmd_t;

/* Completion Queue Entry */
typedef struct {
    uint64_t result;
    uint32_t sq_id : 8;
    uint32_t status : 9;
    uint32_t lid : 8;
    uint32_t sq_head : 16;
    uint32_t rsvd : 20;
    uint32_t command_id : 8;
} nvme_cqe_t;

/* NVMe Controller */
typedef struct {
    uint8_t  bus;
    uint8_t  device;
    uint8_t  func;
    uint32_t bar0;    /* Memory-mapped base */
    uint32_t bar1;    /* I/O port base */
    uint8_t* mmio;    /* Mapped virtual address */
    int      num_queues;
    int      iosq_entries;
    int      iocq_entries;
} nvme_controller_t;

/* Block device ops */
typedef struct {
    int (*read)(uint32_t lba, uint16_t count, void* buffer);
    int (*write)(uint32_t lba, uint16_t count, const void* buffer);
    uint64_t (*get_size)(void);
    int (*sync)(void);
} nvme_block_ops_t;

/* Initialize ACPI subsystem */
int nvme_init(void);

/* Shutdown NVMe controller */
void nvme_shutdown(nvme_controller_t* ctrl);

/* Submit admin command */
int nvme_admin_cmd(nvme_controller_t* ctrl, nvme_admin_cmd_t* cmd, nvme_cqe_t* cqe, int timeout);

/* Submit I/O command */
int nvme_io_cmd(nvme_controller_t* ctrl, int qid, nvme_io_cmd_t* cmd, nvme_cqe_t* cqe, int timeout);

/* Identify controller */
int nvme_identify(nvme_controller_t* ctrl, void* buffer);

/* Read sectors */
int nvme_read(nvme_controller_t* ctrl, uint32_t lba, uint16_t count, void* buffer);

/* Write sectors */
int nvme_write(nvme_controller_t* ctrl, uint32_t lba, uint16_t count, const void* buffer);

/* Format NVM (TRIM) */
int nvme_trim(nvme_controller_t* ctrl, uint32_t lba, uint32_t count);

/* Register as block device */
int nvme_register_block_device(nvme_controller_t* ctrl, const char* name);

#endif /* _NVME_H */