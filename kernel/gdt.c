#include <stdint.h>
#include <string.h>

/* GDT Segment Descriptor */
typedef struct {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t base_mid;
    uint8_t flags;      /* P, DPL, S, Type */
    uint8_t limit_high; /* Limit high + Granularity flags */
    uint8_t base_high;
} __attribute__((packed)) gdt_entry_t;

/* GDT Descriptor (for LGDT instruction) */
typedef struct {
    uint16_t size;
    uint64_t offset;
} __attribute__((packed)) gdt_ptr_t;

#define GDT_ENTRIES 5

static gdt_entry_t gdt[GDT_ENTRIES];
static gdt_ptr_t gdt_ptr;

/* Helper: Create a GDT segment descriptor */
static void gdt_set_entry(int index, uint32_t base, uint32_t limit, uint8_t access, uint8_t granularity) {
    gdt[index].base_low    = base & 0xFFFF;
    gdt[index].base_mid    = (base >> 16) & 0xFF;
    gdt[index].base_high   = (base >> 24) & 0xFF;

    gdt[index].limit_low   = limit & 0xFFFF;
    gdt[index].limit_high  = (limit >> 16) & 0x0F;

    gdt[index].flags       = access;
    gdt[index].limit_high |= (granularity & 0xF0);
}

/* Initialize GDT with NULL, Code, and Data segments */
void gdt_init(void) {
    memset(gdt, 0, sizeof(gdt));

    /* Entry 0: NULL descriptor (required) */
    gdt_set_entry(0, 0, 0, 0, 0);

    /* Entry 1: Code segment (ring 0, 64-bit)
       - Access byte: P=1, DPL=0, S=1, Type=0xA (code, read, accessed)
       - Granularity: G=1 (4K), L=1 (64-bit), D=0
    */
    gdt_set_entry(1, 0, 0xFFFFF, 0x9A, 0xA0);

    /* Entry 2: Data segment (ring 0)
       - Access byte: P=1, DPL=0, S=1, Type=0x2 (data, write, accessed)
       - Granularity: G=1 (4K)
    */
    gdt_set_entry(2, 0, 0xFFFFF, 0x92, 0xA0);

    /* Entry 3: User code segment (ring 3, 64-bit)
       - Access byte: P=1, DPL=3, S=1, Type=0xA (code, read, accessed)
       - Granularity: G=1 (4K), L=1 (64-bit), D=0
    */
    gdt_set_entry(3, 0, 0xFFFFF, 0xFA, 0xA0);

    /* Entry 4: User data segment (ring 3)
       - Access byte: P=1, DPL=3, S=1, Type=0x2 (data, write, accessed)
       - Granularity: G=1 (4K)
    */
    gdt_set_entry(4, 0, 0xFFFFF, 0xF2, 0xA0);

    /* Set GDT pointer */
    gdt_ptr.offset = (uint64_t)&gdt;
    gdt_ptr.size   = sizeof(gdt) - 1;
}

/* Assembly function (declared in gdt.asm) */
extern void gdt_load(gdt_ptr_t* ptr);

/* Public function to set up and load the GDT */
void gdt_install(void) {
    gdt_init();
    gdt_load(&gdt_ptr);
}
