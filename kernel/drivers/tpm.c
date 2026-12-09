#include <drivers/tpm.h>
#include <drivers/acpi.h>
#include <drivers/serial.h>
#include <mm/paging.h>
#include <mm/vmm.h>
#include <stddef.h>
#include <stdint.h>

#ifndef TPM_TEST
#define TPM_TEST 0
#endif

#define TPM_TIS_BASE                 0xFED40000ULL
#define TPM_PAGE_SIZE                4096ULL
#define TPM_TIMEOUT_SPINS            20000000U
#define TPM_MAX_COMMAND_SIZE         4096U
#define TPM_MAX_RESPONSE_SIZE        4096U
#define TPM_HEADER_SIZE              10U
#define TPM2_ST_NO_SESSIONS          0x8001U
#define TPM2_ST_SESSIONS             0x8002U
#define TPM2_RC_SUCCESS              0U
#define TPM2_CC_PCR_READ             0x0000017EU
#define TPM2_CC_PCR_EXTEND           0x00000182U
#define TPM2_CC_GET_RANDOM           0x0000017BU
#define TPM2_RS_PW                   0x40000009U
#define TPM2_ALG_SHA256              0x000BU
#define TPM_TIS_ACCESS               0x00U
#define TPM_TIS_STS                  0x18U
#define TPM_TIS_FIFO                 0x24U
#define TPM_TIS_ACCESS_VALID         0x80U
#define TPM_TIS_ACCESS_ACTIVE        0x20U
#define TPM_TIS_ACCESS_REQUEST       0x02U
#define TPM_TIS_STS_VALID            0x80U
#define TPM_TIS_STS_EXPECT            0x08U
#define TPM_TIS_STS_DATA_AVAIL       0x10U
#define TPM_TIS_STS_GO               0x20U
#define TPM_TIS_STS_COMMAND_READY    0x40U
#define TPM_CRB_LOC_STATE            0x00U
#define TPM_CRB_LOC_CTRL             0x08U
#define TPM_CRB_CTRL_REQ             0x40U
#define TPM_CRB_CTRL_STS             0x44U
#define TPM_CRB_CTRL_START           0x4CU
#define TPM_CRB_CMD_SIZE             0x58U
#define TPM_CRB_CMD_ADDR             0x5CU
#define TPM_CRB_RSP_SIZE             0x64U
#define TPM_CRB_RSP_ADDR             0x68U
#define TPM_CRB_LOC_GRANTED          (1U << 1)
#define TPM_CRB_LOC_VALID            (1U << 7)
#define TPM_CRB_REQ_CMD_READY        (1U << 0)
#define TPM_CRB_REQ_GO_IDLE          (1U << 1)
#define TPM_CRB_STS_IDLE             (1U << 0)

typedef enum {
    TPM_INTERFACE_NONE = 0,
    TPM_INTERFACE_TIS,
    TPM_INTERFACE_CRB
} tpm_interface_t;

static tpm_interface_t tpm_interface;
static volatile uint8_t* tpm_registers;
static uint64_t tpm_registers_phys;
static int tpm_ready;
static int tpm_busy;

static uint16_t read_be16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t read_be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void write_be16(uint8_t* p, uint16_t value) {
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)value;
}

static void write_be32(uint8_t* p, uint32_t value) {
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)value;
}

static uint8_t mmio_read8(uint32_t offset) {
    return tpm_registers[offset];
}

static void mmio_write8(uint32_t offset, uint8_t value) {
    tpm_registers[offset] = value;
    __asm__ __volatile__("" ::: "memory");
}

static uint32_t mmio_read32(uint32_t offset) {
    uint32_t value = *(volatile uint32_t*)(tpm_registers + offset);
    __asm__ __volatile__("" ::: "memory");
    return value;
}

static void mmio_write32(uint32_t offset, uint32_t value) {
    *(volatile uint32_t*)(tpm_registers + offset) = value;
    __asm__ __volatile__("" ::: "memory");
}

static int map_mmio_range(uint64_t physical, uint32_t length) {
    if (length == 0 || physical >= PHYS_MEMORY_END ||
        (uint64_t)length > PHYS_MEMORY_END - physical) {
        return -1;
    }

    uint64_t first = physical & ~(TPM_PAGE_SIZE - 1);
    uint64_t end = (physical + length + TPM_PAGE_SIZE - 1) &
                   ~(TPM_PAGE_SIZE - 1);
    page_table_t* current = vmm_get_current_page_table();
    if (!current) {
        return -1;
    }
    for (uint64_t address = first; address < end; address += TPM_PAGE_SIZE) {
        if (vmm_map_page(current, address, address,
                         PTE_PRESENT | PTE_WRITE | PTE_NOCACHE | PAGE_NX) != 0) {
            return -1;
        }
    }
    return 0;
}

static int wait_tis_status(uint32_t mask, uint32_t expected) {
    for (uint32_t i = 0; i < TPM_TIMEOUT_SPINS; i++) {
        uint8_t status = mmio_read8(TPM_TIS_STS);
        if ((status & mask) == expected) {
            return 0;
        }
    }
    return -1;
}

static int tis_acquire_locality(void) {
    uint8_t access = mmio_read8(TPM_TIS_ACCESS);
    if (access == 0xFF || !(access & TPM_TIS_ACCESS_VALID)) {
        return -1;
    }
    if (access & TPM_TIS_ACCESS_ACTIVE) {
        return 0;
    }
    mmio_write8(TPM_TIS_ACCESS, TPM_TIS_ACCESS_REQUEST);
    for (uint32_t i = 0; i < TPM_TIMEOUT_SPINS; i++) {
        access = mmio_read8(TPM_TIS_ACCESS);
        if (access == 0xFF || !(access & TPM_TIS_ACCESS_VALID)) {
            return -1;
        }
        if (access & TPM_TIS_ACCESS_ACTIVE) {
            return 0;
        }
    }
    return -1;
}

static int tis_wait_burst(uint32_t* burst) {
    for (uint32_t i = 0; i < TPM_TIMEOUT_SPINS; i++) {
        uint32_t count = (uint32_t)mmio_read8(TPM_TIS_STS + 1U) |
                         ((uint32_t)mmio_read8(TPM_TIS_STS + 2U) << 8);
        if (count != 0) {
            *burst = count;
            return 0;
        }
    }
    return -1;
}

static int tis_read_fifo(uint8_t* output, uint32_t length) {
    uint32_t offset = 0;
    while (offset < length) {
        uint32_t burst;
        if (tis_wait_burst(&burst) != 0) {
            return -1;
        }
        uint32_t count = length - offset;
        if (count > burst) {
            count = burst;
        }
        while (count-- != 0) {
            output[offset++] = mmio_read8(TPM_TIS_FIFO);
        }
    }
    return 0;
}

static int tis_write_fifo(const uint8_t* input, uint32_t length) {
    uint32_t offset = 0;
    while (offset < length) {
        uint32_t burst;
        if (tis_wait_burst(&burst) != 0) {
            return -1;
        }
        uint32_t count = length - offset;
        if (count > burst) {
            count = burst;
        }
        while (count-- != 0) {
            mmio_write8(TPM_TIS_FIFO, input[offset++]);
        }
    }
    return 0;
}

static int tis_submit(const uint8_t* command, uint32_t command_size,
                      uint8_t* response, uint32_t* response_size) {
    const char* failure = NULL;
    if (tis_acquire_locality() != 0) {
        serial_puts("[tpm] TIS locality acquisition failed\n");
        return -1;
    }

    int result = -1;
    mmio_write8(TPM_TIS_STS, TPM_TIS_STS_COMMAND_READY);
    if (wait_tis_status(TPM_TIS_STS_COMMAND_READY,
                        TPM_TIS_STS_COMMAND_READY) != 0) {
        failure = "command-ready timeout";
        goto done;
    }
    if (tis_write_fifo(command, command_size) != 0) {
        failure = "command FIFO write failed";
        goto done;
    }
    if (wait_tis_status(TPM_TIS_STS_EXPECT, 0) != 0) {
        failure = "command-expect timeout";
        goto done;
    }

    mmio_write8(TPM_TIS_STS, TPM_TIS_STS_GO);
    if (wait_tis_status(TPM_TIS_STS_DATA_AVAIL,
                        TPM_TIS_STS_DATA_AVAIL) != 0) {
        failure = "response-data timeout";
        goto done;
    }
    if (tis_read_fifo(response, TPM_HEADER_SIZE) != 0) {
        failure = "response-header FIFO read failed";
        goto done;
    }

    uint32_t size = read_be32(response + 2);
    if (size < TPM_HEADER_SIZE || size > TPM_MAX_RESPONSE_SIZE) {
        failure = "invalid response size";
        goto done;
    }
    if (tis_read_fifo(response + TPM_HEADER_SIZE,
                      size - TPM_HEADER_SIZE) != 0) {
        failure = "response-body FIFO read failed";
        goto done;
    }
    *response_size = size;
    result = 0;

done:
    if (failure) {
        serial_printf("[tpm] TIS %s (status=%x)\n", failure,
                      (unsigned)mmio_read8(TPM_TIS_STS));
    }
    mmio_write8(TPM_TIS_STS, TPM_TIS_STS_COMMAND_READY);
    mmio_write8(TPM_TIS_ACCESS, TPM_TIS_ACCESS_ACTIVE);
    return result;
}

static uint64_t crb_read_address(uint32_t offset) {
    uint64_t low = mmio_read32(offset);
    uint64_t high = mmio_read32(offset + 4);
    return low | (high << 32);
}

static int crb_acquire_locality(void) {
    uint32_t state = mmio_read32(TPM_CRB_LOC_STATE);
    if (!(state & TPM_CRB_LOC_VALID)) {
        return -1;
    }
    if (state & TPM_CRB_LOC_GRANTED) {
        return 0;
    }
    mmio_write32(TPM_CRB_LOC_CTRL, 1U);
    for (uint32_t i = 0; i < TPM_TIMEOUT_SPINS; i++) {
        state = mmio_read32(TPM_CRB_LOC_STATE);
        if (state & TPM_CRB_LOC_GRANTED) {
            return 0;
        }
    }
    return -1;
}

static int crb_submit(const uint8_t* command, uint32_t command_size,
                      uint8_t* response, uint32_t* response_size) {
    if (crb_acquire_locality() != 0) {
        return -1;
    }

    int result = -1;
    uint32_t command_capacity = mmio_read32(TPM_CRB_CMD_SIZE);
    uint32_t response_capacity = mmio_read32(TPM_CRB_RSP_SIZE);
    uint64_t command_address = crb_read_address(TPM_CRB_CMD_ADDR);
    uint64_t response_address = crb_read_address(TPM_CRB_RSP_ADDR);
    if (command_capacity < command_size || command_capacity > TPM_MAX_COMMAND_SIZE ||
        response_capacity < TPM_HEADER_SIZE ||
        response_capacity > TPM_MAX_RESPONSE_SIZE ||
        command_address >= PHYS_MEMORY_END ||
        response_address >= PHYS_MEMORY_END ||
        (uint64_t)command_capacity > PHYS_MEMORY_END - command_address ||
        (uint64_t)response_capacity > PHYS_MEMORY_END - response_address ||
        map_mmio_range(command_address, command_capacity) != 0 ||
        map_mmio_range(response_address, response_capacity) != 0) {
        goto done;
    }

    volatile uint8_t* command_buffer =
        (volatile uint8_t*)(uintptr_t)command_address;
    volatile uint8_t* response_buffer =
        (volatile uint8_t*)(uintptr_t)response_address;
    for (uint32_t i = 0; i < command_size; i++) {
        command_buffer[i] = command[i];
    }
    __asm__ __volatile__("" ::: "memory");

    mmio_write32(TPM_CRB_CTRL_REQ, TPM_CRB_REQ_CMD_READY);
    for (uint32_t i = 0; i < TPM_TIMEOUT_SPINS; i++) {
        if (!(mmio_read32(TPM_CRB_CTRL_STS) & TPM_CRB_STS_IDLE)) {
            break;
        }
        if (i + 1 == TPM_TIMEOUT_SPINS) {
            goto done;
        }
    }
    mmio_write32(TPM_CRB_CTRL_START, 1U);
    for (uint32_t i = 0; i < TPM_TIMEOUT_SPINS; i++) {
        if (mmio_read32(TPM_CRB_CTRL_START) == 0) {
            break;
        }
        if (i + 1 == TPM_TIMEOUT_SPINS) {
            goto done;
        }
    }

    for (uint32_t i = 0; i < TPM_HEADER_SIZE; i++) {
        response[i] = response_buffer[i];
    }
    uint32_t size = read_be32(response + 2);
    if (size < TPM_HEADER_SIZE || size > response_capacity) {
        goto done;
    }
    for (uint32_t i = TPM_HEADER_SIZE; i < size; i++) {
        response[i] = response_buffer[i];
    }
    *response_size = size;
    result = 0;

done:
    mmio_write32(TPM_CRB_CTRL_REQ, TPM_CRB_REQ_GO_IDLE);
    mmio_write32(TPM_CRB_LOC_CTRL, 2U);
    return result;
}

static int tpm_submit(const uint8_t* command, uint32_t command_size,
                      uint8_t* response, uint32_t* response_size) {
    if (!tpm_ready || !command || !response || !response_size ||
        command_size < TPM_HEADER_SIZE ||
        command_size > TPM_MAX_COMMAND_SIZE || tpm_busy) {
        return -1;
    }

    tpm_busy = 1;
    int result = (tpm_interface == TPM_INTERFACE_TIS)
        ? tis_submit(command, command_size, response, response_size)
        : crb_submit(command, command_size, response, response_size);
    tpm_busy = 0;
    if (result != 0) {
        serial_puts("[tpm] command transport failed\n");
        return -1;
    }
    if (*response_size < TPM_HEADER_SIZE ||
        read_be32(response + 2) != *response_size) {
        serial_puts("[tpm] malformed command response\n");
        return -1;
    }
    uint32_t response_code = read_be32(response + 6);
    if (response_code != TPM2_RC_SUCCESS) {
        serial_printf("[tpm] command rejected rc=%x\n", response_code);
        return -1;
    }
    return 0;
}

int tpm_init(void) {
    tpm_interface = TPM_INTERFACE_NONE;
    tpm_registers = NULL;
    tpm_registers_phys = 0;
    tpm_ready = 0;
    tpm_busy = 0;

    acpi_tpm2_info_t info;
    if (acpi_get_tpm2_info(&info) != ACPI_SUCCESS) {
        serial_puts("[tpm] disabled (no ACPI TPM2 device)\n");
        return -1;
    }

    if (info.start_method == 6U) {
        tpm_interface = TPM_INTERFACE_TIS;
        tpm_registers_phys = TPM_TIS_BASE;
    } else if (info.start_method == 7U &&
               info.control_area >= TPM_CRB_CTRL_REQ) {
        tpm_interface = TPM_INTERFACE_CRB;
        tpm_registers_phys = info.control_area - TPM_CRB_CTRL_REQ;
    } else {
        serial_printf("[tpm] disabled (unsupported start method=%u)\n",
                      (unsigned)info.start_method);
        tpm_interface = TPM_INTERFACE_NONE;
        return -1;
    }

    if (tpm_registers_phys >= PHYS_MEMORY_END ||
        map_mmio_range(tpm_registers_phys, TPM_PAGE_SIZE) != 0) {
        serial_puts("[tpm] disabled (cannot map interface registers)\n");
        tpm_interface = TPM_INTERFACE_NONE;
        return -1;
    }
    tpm_registers = (volatile uint8_t*)(uintptr_t)tpm_registers_phys;

    if (tpm_interface == TPM_INTERFACE_TIS) {
        uint8_t access = mmio_read8(TPM_TIS_ACCESS);
        if (access == 0xFF || !(access & TPM_TIS_ACCESS_VALID)) {
            serial_puts("[tpm] disabled (TIS interface unavailable)\n");
            tpm_interface = TPM_INTERFACE_NONE;
            tpm_registers = NULL;
            return -1;
        }
        serial_printf("[tpm] ready interface=TIS start_method=%u\n",
                      (unsigned)info.start_method);
    } else {
        uint32_t state = mmio_read32(TPM_CRB_LOC_STATE);
        if (!(state & TPM_CRB_LOC_VALID)) {
            serial_puts("[tpm] disabled (CRB interface unavailable)\n");
            tpm_interface = TPM_INTERFACE_NONE;
            tpm_registers = NULL;
            return -1;
        }
        serial_printf("[tpm] ready interface=CRB start_method=%u\n",
                      (unsigned)info.start_method);
    }
    tpm_ready = 1;
    return 0;
}

int tpm_is_ready(void) {
    return tpm_ready;
}

int tpm_pcr_read(uint32_t pcr, uint8_t digest[32]) {
    if (!digest || pcr >= 24) {
        return -1;
    }

    uint8_t command[20] = {0};
    uint8_t response[TPM_MAX_RESPONSE_SIZE];
    uint32_t response_size = 0;
    write_be16(command, TPM2_ST_NO_SESSIONS);
    write_be32(command + 2, sizeof(command));
    write_be32(command + 6, TPM2_CC_PCR_READ);
    write_be32(command + 10, 1U);
    write_be16(command + 14, TPM2_ALG_SHA256);
    command[16] = 3;
    command[17 + pcr / 8] = (uint8_t)(1U << (pcr % 8));

    if (tpm_submit(command, sizeof(command), response, &response_size) != 0 ||
        response_size < 30U) {
        return -1;
    }

    uint32_t cursor = 14;
    uint32_t selection_count = read_be32(response + cursor);
    cursor += 4;
    if (selection_count == 0 || selection_count > 8) {
        return -1;
    }
    int selected = 0;
    for (uint32_t i = 0; i < selection_count; i++) {
        if (cursor + 3U > response_size) {
            return -1;
        }
        uint16_t algorithm = read_be16(response + cursor);
        uint8_t select_size = response[cursor + 2];
        cursor += 3;
        if (select_size > 4 || cursor + select_size > response_size) {
            return -1;
        }
        if (algorithm == TPM2_ALG_SHA256 && select_size > pcr / 8 &&
            (response[cursor + pcr / 8] & (1U << (pcr % 8)))) {
            selected = 1;
        }
        cursor += select_size;
    }
    if (!selected || cursor + 4U > response_size) {
        return -1;
    }
    uint32_t digest_count = read_be32(response + cursor);
    cursor += 4;
    if (digest_count != 1 || cursor + 34U > response_size ||
        read_be16(response + cursor) != 32U) {
        return -1;
    }
    cursor += 2;
    for (uint32_t i = 0; i < 32; i++) {
        digest[i] = response[cursor + i];
    }
    return 0;
}

int tpm_pcr_extend(uint32_t pcr, const uint8_t digest[32]) {
    if (!digest || pcr >= 24) {
        return -1;
    }

    uint8_t command[65] = {0};
    uint8_t response[TPM_MAX_RESPONSE_SIZE];
    uint32_t response_size = 0;
    write_be16(command, TPM2_ST_SESSIONS);
    write_be32(command + 2, sizeof(command));
    write_be32(command + 6, TPM2_CC_PCR_EXTEND);
    write_be32(command + 10, pcr);
    write_be32(command + 14, 9U);
    write_be32(command + 18, TPM2_RS_PW);
    command[24] = 0;
    write_be32(command + 27, 1U);
    write_be16(command + 31, TPM2_ALG_SHA256);
    for (uint32_t i = 0; i < 32; i++) {
        command[33 + i] = digest[i];
    }
    return tpm_submit(command, sizeof(command), response, &response_size);
}

int tpm_get_random(uint8_t* buffer, uint16_t requested, uint16_t* received) {
    if ((!buffer && requested != 0) || !received) {
        return -1;
    }
    *received = 0;
    if (requested == 0) {
        return 0;
    }

    while (*received < requested) {
        uint16_t chunk = (uint16_t)(requested - *received);
        if (chunk > 64U) {
            chunk = 64U;
        }
        uint8_t command[12] = {0};
        uint8_t response[128];
        uint32_t response_size = 0;
        write_be16(command, TPM2_ST_NO_SESSIONS);
        write_be32(command + 2, sizeof(command));
        write_be32(command + 6, TPM2_CC_GET_RANDOM);
        write_be16(command + 10, chunk);
        if (tpm_submit(command, sizeof(command), response, &response_size) != 0 ||
            response_size < 12U) {
            return -1;
        }
        uint16_t actual = read_be16(response + 10);
        if (actual == 0 || actual > chunk ||
            response_size != (uint32_t)actual + 12U) {
            return -1;
        }
        for (uint16_t i = 0; i < actual; i++) {
            buffer[*received + i] = response[12 + i];
        }
        *received = (uint16_t)(*received + actual);
    }
    return 0;
}

#if TPM_TEST
int tpm_selftest(void) {
    if (!tpm_is_ready()) {
        serial_puts("[tpm-test] SKIP: no TPM interface\n");
        return 0;
    }

    uint8_t before[32];
    uint8_t after[32];
    uint8_t extend_digest[32];
    uint8_t random_bytes[16];
    uint16_t received = 0;
    for (uint32_t i = 0; i < sizeof(extend_digest); i++) {
        extend_digest[i] = 0x5A;
    }

    if (tpm_pcr_read(16, before) != 0) {
        serial_puts("[tpm-test] FAIL: PCR_Read\n");
        return -1;
    }
    if (tpm_pcr_extend(16, extend_digest) != 0 ||
        tpm_pcr_read(16, after) != 0) {
        serial_puts("[tpm-test] FAIL: PCR_Extend\n");
        return -1;
    }
    int changed = 0;
    for (uint32_t i = 0; i < sizeof(before); i++) {
        changed |= before[i] != after[i];
    }
    if (!changed) {
        serial_puts("[tpm-test] FAIL: PCR did not change after extend\n");
        return -1;
    }
    serial_puts("[tpm-test] PCR_Read/PCR_Extend PASS\n");

    if (tpm_get_random(random_bytes, sizeof(random_bytes), &received) != 0 ||
        received != sizeof(random_bytes)) {
        serial_puts("[tpm-test] FAIL: GetRandom\n");
        return -1;
    }
    int nonzero = 0;
    for (uint32_t i = 0; i < sizeof(random_bytes); i++) {
        nonzero |= random_bytes[i] != 0;
    }
    if (!nonzero) {
        serial_puts("[tpm-test] FAIL: GetRandom returned all zeroes\n");
        return -1;
    }
    serial_puts("[tpm-test] GetRandom PASS\n");
    serial_puts("[tpm-test] PASS\n");
    return 0;
}
#endif
