#include <boot/measured_boot.h>
#include <boot/tcg2_eventlog.h>
#include <drivers/serial.h>
#include <drivers/tpm.h>
#include <fs/vfs.h>
#include <mm/heap.h>
#include <lib/string.h>
#include <stdint.h>

#define MEASURED_BOOT_REPORT_MAX 65536U
#define MEASURED_BOOT_PATH "/sys/kernel/measured-boot/log"

typedef struct {
    char* data;
    uint32_t length;
    uint32_t capacity;
    int truncated;
} report_buffer_t;

static void report_char(report_buffer_t* report, char value) {
    if (report->length + 1U >= report->capacity) {
        report->truncated = 1;
        return;
    }
    report->data[report->length++] = value;
    report->data[report->length] = '\0';
}

static void report_text(report_buffer_t* report, const char* text) {
    while (*text) report_char(report, *text++);
}

static void report_u32(report_buffer_t* report, uint32_t value, uint32_t base) {
    char digits[16];
    uint32_t count = 0;
    do {
        uint32_t digit = value % base;
        digits[count++] = (char)(digit < 10U ? '0' + digit : 'a' + digit - 10U);
        value /= base;
    } while (value && count < sizeof(digits));
    while (count) report_char(report, digits[--count]);
}

static void report_hex_bytes(report_buffer_t* report, const uint8_t* bytes,
                             uint32_t size) {
    static const char hex[] = "0123456789abcdef";
    for (uint32_t i = 0; i < size; ++i) {
        report_char(report, hex[bytes[i] >> 4]);
        report_char(report, hex[bytes[i] & 0x0fU]);
    }
}

static void report_event_data(report_buffer_t* report,
                              const tcg2_event_view_t* event) {
    uint32_t shown = event->event_size;
    if (shown > 96U) shown = 96U;
    int printable = 1;
    for (uint32_t i = 0; i < shown; ++i) {
        uint8_t c = event->event_data[i];
        if (c < 0x20U || c > 0x7eU) {
            printable = 0;
            break;
        }
    }
    if (printable) {
        for (uint32_t i = 0; i < shown; ++i) {
            report_char(report, (char)event->event_data[i]);
        }
    } else {
        report_text(report, "0x");
        report_hex_bytes(report, event->event_data, shown);
    }
    if (shown < event->event_size) report_text(report, "...");
}

static void report_digest_line(report_buffer_t* report, uint32_t pcr,
                               const uint8_t digest[TCG2_SHA256_DIGEST_SIZE]) {
    report_text(report, "PCR");
    report_char(report, ' ');
    report_u32(report, pcr, 10U);
    report_text(report, " sha256=");
    report_hex_bytes(report, digest, TCG2_SHA256_DIGEST_SIZE);
    report_char(report, '\n');
}

static int publish_report(report_buffer_t* report) {
    if (vfs_create_mem("/sys", 1, VFS_TYPE_DIR | 0555U) != 0 ||
        vfs_create_mem("/sys/kernel", 1, VFS_TYPE_DIR | 0555U) != 0 ||
        vfs_create_mem("/sys/kernel/measured-boot", 1,
                       VFS_TYPE_DIR | 0555U) != 0) {
        serial_puts("[measured-boot] failed to create sysfs directories\n");
        return -1;
    }
    if (report->truncated) {
        static const char marker[] = "\n[measured-boot] report truncated at 64 KiB\n";
        uint32_t marker_size = sizeof(marker) - 1U;
        if (report->capacity > marker_size) {
            report->length = report->capacity - marker_size - 1U;
            for (uint32_t i = 0; i < marker_size; ++i) {
                report->data[report->length + i] = marker[i];
            }
            report->length += marker_size;
            report->data[report->length] = '\0';
        }
    }
    if (vfs_create_mem_blob(MEASURED_BOOT_PATH, report->data, report->length,
                            VFS_TYPE_FILE | 0444U) != 0) {
        serial_puts("[measured-boot] failed to publish sysfs log\n");
        return -1;
    }
    return 0;
}

static void publish_disabled(report_buffer_t* report, const char* reason) {
    report_text(report, "Measured boot disabled: ");
    report_text(report, reason);
    report_char(report, '\n');
    serial_puts("[measured-boot] disabled: ");
    serial_puts(reason);
    serial_puts("\n");
    (void)publish_report(report);
}

static int log_bounds_valid(const boot_params_t* boot_params) {
    uint64_t address = boot_params->tcg2_event_log;
    uint32_t size = boot_params->tcg2_event_log_size;
    return address != 0 && size != 0 &&
           size <= TCG2_EVENT_LOG_MAX_SIZE &&
           address <= UINT32_MAX &&
           size <= 0x100000000ULL - address;
}

void measured_boot_init(const boot_params_t* boot_params) {
    report_buffer_t report;
    report.data = malloc(MEASURED_BOOT_REPORT_MAX);
    if (!report.data) {
        serial_puts("[measured-boot] failed to allocate report buffer\n");
        return;
    }
    report.length = 0;
    report.capacity = MEASURED_BOOT_REPORT_MAX;
    report.truncated = 0;
    report.data[0] = '\0';

    if (!boot_params || !log_bounds_valid(boot_params) ||
        boot_params->tcg2_event_log_format !=
            BOOT_EVENTLOG_FORMAT_TCG2_SHA256) {
        publish_disabled(&report, "no valid TCG2 event log was handed off");
        free(report.data);
        return;
    }

    const uint8_t* log = (const uint8_t*)(uintptr_t)boot_params->tcg2_event_log;
    uint32_t log_size = boot_params->tcg2_event_log_size;
    tcg2_event_algorithm_t algorithms[TCG2_EVENT_LOG_MAX_ALGORITHMS];
    uint32_t algorithm_count = 0;
    uint32_t first_entry_size = 0;
    if (!tcg2_parse_spec_id(log, log_size, algorithms,
                            &algorithm_count, &first_entry_size) ||
        first_entry_size > log_size) {
        publish_disabled(&report, "TCG2 event log header is malformed");
        free(report.data);
        return;
    }

    report_text(&report, "TCG2 firmware event log (SHA-256; Spec ID validated)\n");
    const uint8_t* loader_digest = 0;
    uint32_t loader_event_count = 0;
    uint32_t offset = first_entry_size;
    while (offset < log_size) {
        tcg2_event_view_t event;
        if (!tcg2_parse_event2(log + offset, log_size - offset,
                               algorithms, algorithm_count, &event) ||
            event.record_size == 0) {
            publish_disabled(&report, "TCG2 event record is malformed");
            free(report.data);
            return;
        }

        report_text(&report, "PCR ");
        report_u32(&report, event.pcr_index, 10U);
        report_text(&report, " type=0x");
        report_u32(&report, event.event_type, 16U);
        if (event.sha256_digest) {
            report_text(&report, " sha256=");
            report_hex_bytes(&report, event.sha256_digest,
                             TCG2_SHA256_DIGEST_SIZE);
        }
        report_text(&report, " event=");
        report_event_data(&report, &event);
        report_char(&report, '\n');
        if (event.pcr_index == TCG2_PCR_LOADER &&
            event.event_type == TCG2_EV_EFI_ACTION &&
            tcg2_event_data_equals(&event, TCG2_LOADER_EVENT,
                                   sizeof(TCG2_LOADER_EVENT) - 1U)) {
            if (event.sha256_digest) loader_digest = event.sha256_digest;
            ++loader_event_count;
        }

        if (event.record_size > log_size - offset) {
            publish_disabled(&report, "TCG2 event record exceeds log bounds");
            free(report.data);
            return;
        }
        offset += event.record_size;
    }

    if (loader_event_count != 1U || !loader_digest) {
        publish_disabled(&report, "kernel image measurement is missing or ambiguous");
        free(report.data);
        return;
    }
    if (!tpm_is_ready()) {
        report_text(&report, "[measured-boot] loader measurement present; TPM unavailable, kernel PCR extension skipped\n");
        serial_puts("[measured-boot] TPM unavailable; kernel PCR extension skipped\n");
    } else {
        uint32_t kernel_event_size = sizeof(TCG2_KERNEL_EVENT) - 1U;
        uint32_t record_size = 12U + 2U + TCG2_SHA256_DIGEST_SIZE +
                               4U + kernel_event_size;
        if (record_size > TCG2_EVENT_LOG_MAX_SIZE - log_size) {
            publish_disabled(&report, "no room for kernel event record");
            free(report.data);
            return;
        }
        if (tpm_pcr_extend(TCG2_PCR_KERNEL, loader_digest) != 0) {
            publish_disabled(&report, "TPM PCR 8 extension failed");
            free(report.data);
            return;
        }

        uint8_t* entry = (uint8_t*)(uintptr_t)boot_params->tcg2_event_log +
                         log_size;
        tcg2_write_le32(entry, TCG2_PCR_KERNEL);
        tcg2_write_le32(entry + 4U, TCG2_EV_EFI_ACTION);
        tcg2_write_le32(entry + 8U, 1U);
        tcg2_write_le16(entry + 12U, TCG2_ALG_SHA256);
        for (uint32_t i = 0; i < TCG2_SHA256_DIGEST_SIZE; ++i) {
            entry[14U + i] = loader_digest[i];
        }
        uint32_t event_size_offset = 14U + TCG2_SHA256_DIGEST_SIZE;
        tcg2_write_le32(entry + event_size_offset, kernel_event_size);
        for (uint32_t i = 0; i < kernel_event_size; ++i) {
            entry[event_size_offset + 4U + i] = (uint8_t)TCG2_KERNEL_EVENT[i];
        }
        ((boot_params_t*)boot_params)->tcg2_event_log_size =
            log_size + record_size;

        report_text(&report, "PCR 8 kernel extension sha256=");
        report_hex_bytes(&report, loader_digest, TCG2_SHA256_DIGEST_SIZE);
        report_text(&report, " event=");
        report_text(&report, TCG2_KERNEL_EVENT);
        report_char(&report, '\n');
        uint8_t pcr8[TCG2_SHA256_DIGEST_SIZE];
        if (tpm_pcr_read(TCG2_PCR_KERNEL, pcr8) == 0) {
            report_digest_line(&report, TCG2_PCR_KERNEL, pcr8);
        } else {
            report_text(&report, "[measured-boot] PCR 8 readback failed\n");
            serial_puts("[measured-boot] PCR 8 readback failed\n");
        }
        serial_puts("[measured-boot] kernel image extended into PCR 8\n");
    }

    report_text(&report, "[measured-boot] event log ready\n");
    if (publish_report(&report) == 0) {
        serial_puts("[measured-boot] serial event log follows\n");
        serial_puts(report.data);
    }
    free(report.data);
}
