#include <stdint.h>
#include <string.h>
#include <arch/x86_64/tss.h>

/* 64-bit TSS structure (minimal, with RSP0 and IST entries) */
typedef struct __attribute__((packed)) {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} tss_t;

static tss_t the_tss;

void tss_init(void) {
    memset(&the_tss, 0, sizeof(the_tss));
    the_tss.iomap_base = sizeof(the_tss);
}

void tss_set_rsp0(uint64_t rsp0) {
    the_tss.rsp0 = rsp0;
}

/* Expose pointer for GDT setup */
tss_t* tss_get_ptr(void) {
    return &the_tss;
}
