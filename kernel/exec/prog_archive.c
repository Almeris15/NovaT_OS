/*
 * Embedded user-program archive.
 *
 * The build embeds a small read-only archive (see
 * scripts/python/mk-user-archive.py) into the kernel image. At boot this file
 * validates the archive and registers every entry under /bin in the memfs
 * layer, so the shell can launch packaged user programs deterministically:
 *
 *     exec /bin/hello
 *     exec /bin/u0test alpha beta
 *
 * The archive lives in the kernel image, which the BIOS/UEFI loaders place on
 * the boot medium, so the binaries are present in the test image without a
 * writable on-disk filesystem.
 */

#include <exec/user_archive.h>
#include <fs/vfs.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <stdint.h>
#include <stddef.h>

extern const uint8_t _user_archive_start[];
extern const uint8_t _user_archive_end[];

#define USER_ARCHIVE_MAGIC "NVA1"
#define USER_ARCHIVE_VERSION 1
#define USER_ARCHIVE_MAX_ENTRIES 64
#define USER_ARCHIVE_MAX_NAME 200

static int archive_initialized;


static uint16_t read_le16(const uint8_t* p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t read_le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t archive_crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

static int archive_name_is_safe(const uint8_t* name, uint32_t len) {
    if (len == 0 || len > USER_ARCHIVE_MAX_NAME) return 0;
    if (name[0] == '/') return 0;
    for (uint32_t i = 0; i < len; i++) {
        if (name[i] == '\0') return 0;
        if (name[i] == '.' && i + 1 < len && name[i + 1] == '.') return 0;
    }
    return 1;
}

void user_archive_init(void) {
    if (archive_initialized) return;
    archive_initialized = 1;

    const uint8_t* base = _user_archive_start;
    size_t size = (size_t)(_user_archive_end - _user_archive_start);

    if (size < 12 || memcmp(base, USER_ARCHIVE_MAGIC, 4) != 0) {
        serial_puts("[userbin] no valid embedded user archive\n");
        return;
    }
    uint16_t version = read_le16(base + 4);
    uint16_t count = read_le16(base + 6);
    uint32_t expected_crc = read_le32(base + 8);
    if (version != USER_ARCHIVE_VERSION) {
        serial_printf("[userbin] unsupported archive version %u\n", (unsigned)version);
        return;
    }
    if (count > USER_ARCHIVE_MAX_ENTRIES) {
        serial_printf("[userbin] archive entry count %u exceeds limit\n", (unsigned)count);
        return;
    }
    uint32_t actual_crc = archive_crc32(base + 12, size - 12);
    if (actual_crc != expected_crc) {
        serial_printf("[userbin] archive checksum mismatch: expected=%08x got=%08x payload=%lu\n",
                      expected_crc, actual_crc, (unsigned long)(size - 12));
        return;
    }

    size_t offset = 12;
    unsigned registered = 0;
    for (uint16_t i = 0; i < count; i++) {
        if (offset + 8 > size) {
            serial_printf("[userbin] truncated entry header at %lu\n", (unsigned long)offset);
            return;
        }
        uint16_t name_len = read_le16(base + offset);
        uint16_t flags = read_le16(base + offset + 2);
        uint32_t data_len = read_le32(base + offset + 4);
        offset += 8;

        if (flags != 0 || !archive_name_is_safe(base + offset, name_len)) {
            serial_printf("[userbin] invalid entry %u metadata\n", (unsigned)i);
            return;
        }
        if (offset + name_len > size) {
            serial_printf("[userbin] truncated entry name at %lu\n", (unsigned long)offset);
            return;
        }
        const uint8_t* name = base + offset;
        offset += name_len;
        if (offset + data_len > size) {
            serial_printf("[userbin] truncated entry data at %lu\n", (unsigned long)offset);
            return;
        }
        const uint8_t* data = base + offset;
        offset += data_len;
        offset = (offset + 7u) & ~(size_t)7u;
        if (offset > size) {
            serial_printf("[userbin] truncated entry padding at %lu\n", (unsigned long)offset);
            return;
        }

        char path[256];
        if ((size_t)name_len + 6 >= sizeof(path)) {
            serial_printf("[userbin] entry name too long (%u)\n", (unsigned)name_len);
            return;
        }
        memcpy(path, "/bin/", 5);
        memcpy(path + 5, name, name_len);
        path[5 + name_len] = '\0';

        if (vfs_create_mem_blob(path, data, data_len, VFS_TYPE_FILE | 0755) != 0) {
            serial_printf("[userbin] failed to register %s\n", path);
            return;
        }
        serial_printf("[userbin] registered %s (%lu bytes)\n", path,
                      (unsigned long)data_len);
        registered++;
    }

    serial_printf("[userbin] archive ready count=%u\n", registered);
}
