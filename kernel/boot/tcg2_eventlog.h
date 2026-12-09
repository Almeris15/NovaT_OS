#ifndef TCG2_EVENTLOG_H
#define TCG2_EVENTLOG_H

#include <stdint.h>

#define TCG2_EVENT_LOG_MAX_SIZE (1024U * 1024U)
#define TCG2_EVENT_LOG_MAX_ALGORITHMS 16U
#define TCG2_ALG_SHA256 0x000BU
#define TCG2_SHA256_DIGEST_SIZE 32U
#define TCG2_EV_NO_ACTION 0x00000003U
#define TCG2_EV_EFI_ACTION 0x80000007U
#define TCG2_PCR_LOADER 4U
#define TCG2_PCR_KERNEL 8U
#define TCG2_LOADER_EVENT "NovaT UEFI loader: kernel image"
#define TCG2_KERNEL_EVENT "NovaT kernel: kernel handoff"

typedef struct {
    uint16_t algorithm;
    uint16_t digest_size;
} tcg2_event_algorithm_t;

typedef struct {
    uint32_t pcr_index;
    uint32_t event_type;
    const uint8_t* sha256_digest;
    const uint8_t* event_data;
    uint32_t event_size;
    uint32_t record_size;
} tcg2_event_view_t;

static inline uint16_t tcg2_read_le16(const uint8_t* bytes) {
    return (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8));
}

static inline uint32_t tcg2_read_le32(const uint8_t* bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static inline void tcg2_write_le16(uint8_t* bytes, uint16_t value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
}

static inline void tcg2_write_le32(uint8_t* bytes, uint32_t value) {
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
    bytes[3] = (uint8_t)(value >> 24);
}

static inline int tcg2_parse_spec_id(
    const uint8_t* log, uint32_t available,
    tcg2_event_algorithm_t algorithms[TCG2_EVENT_LOG_MAX_ALGORITHMS],
    uint32_t* algorithm_count, uint32_t* first_entry_size) {
    static const uint8_t signature[16] = "Spec ID Event03";
    if (!log || !algorithms || !algorithm_count || !first_entry_size ||
        available < 32U || tcg2_read_le32(log) != 0U ||
        tcg2_read_le32(log + 4) != TCG2_EV_NO_ACTION) {
        return 0;
    }

    uint32_t event_size = tcg2_read_le32(log + 28);
    if (event_size < 29U || event_size > available - 32U) return 0;
    const uint8_t* event = log + 32;
    for (uint32_t i = 0; i < sizeof(signature); ++i) {
        if (event[i] != signature[i]) return 0;
    }

    uint32_t count = tcg2_read_le32(event + 24);
    if (count == 0 || count > TCG2_EVENT_LOG_MAX_ALGORITHMS) return 0;
    uint32_t cursor = 28U;
    if (count > (event_size - cursor - 1U) / 4U) return 0;
    for (uint32_t i = 0; i < count; ++i) {
        algorithms[i].algorithm = tcg2_read_le16(event + cursor);
        algorithms[i].digest_size = tcg2_read_le16(event + cursor + 2U);
        if (algorithms[i].digest_size == 0) return 0;
        cursor += 4U;
    }
    if (cursor >= event_size) return 0;
    uint8_t vendor_size = event[cursor++];
    if (vendor_size != event_size - cursor) return 0;

    *algorithm_count = count;
    *first_entry_size = 32U + event_size;
    return 1;
}

static inline int tcg2_parse_event2(
    const uint8_t* entry, uint32_t available,
    const tcg2_event_algorithm_t* algorithms, uint32_t algorithm_count,
    tcg2_event_view_t* view) {
    if (!entry || !algorithms || !view || available < 16U) return 0;

    uint32_t digest_count = tcg2_read_le32(entry + 8);
    if (digest_count > algorithm_count ||
        digest_count > TCG2_EVENT_LOG_MAX_ALGORITHMS) {
        return 0;
    }
    if (digest_count == 0 &&
        tcg2_read_le32(entry + 4) != TCG2_EV_NO_ACTION) return 0;

    uint32_t cursor = 12U;
    const uint8_t* sha256_digest = 0;
    for (uint32_t i = 0; i < digest_count; ++i) {
        if (cursor > available - 2U) return 0;
        uint16_t algorithm = tcg2_read_le16(entry + cursor);
        cursor += 2U;

        uint32_t digest_size = 0;
        for (uint32_t j = 0; j < algorithm_count; ++j) {
            if (algorithms[j].algorithm == algorithm) {
                digest_size = algorithms[j].digest_size;
                break;
            }
        }
        if (digest_size == 0 || digest_size > available - cursor) return 0;
        if (algorithm == TCG2_ALG_SHA256 &&
            digest_size == TCG2_SHA256_DIGEST_SIZE) {
            sha256_digest = entry + cursor;
        }
        cursor += digest_size;
    }

    if (cursor > available - 4U) return 0;
    uint32_t event_size = tcg2_read_le32(entry + cursor);
    cursor += 4U;
    if (event_size > available - cursor) return 0;

    view->pcr_index = tcg2_read_le32(entry);
    view->event_type = tcg2_read_le32(entry + 4);
    view->sha256_digest = sha256_digest;
    view->event_data = entry + cursor;
    view->event_size = event_size;
    view->record_size = cursor + event_size;
    return 1;
}

static inline int tcg2_event_data_equals(
    const tcg2_event_view_t* view, const char* text, uint32_t text_size) {
    if (!view || !text || view->event_size != text_size) return 0;
    for (uint32_t i = 0; i < text_size; ++i) {
        if (view->event_data[i] != (uint8_t)text[i]) return 0;
    }
    return 1;
}

#endif
