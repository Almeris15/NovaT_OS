#include <stdint.h>
#include <lib/string.h>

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

#define GDT_ENTRIES 7

static gdt_entry_t gdt[GDT_ENTRIES];
static gdt_ptr_t gdt_ptr;

/* TSS helper */
extern void tss_init(void);
extern void tss_set_rsp0(uint64_t rsp0);
extern void* tss_get_ptr(void);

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
       - Granularity: G=1 (4K), L=0 (not code segment), D=0
    */
    gdt_set_entry(4, 0, 0xFFFFF, 0xF2, 0x80);

     /* Entry 5..6: TSS descriptor (uses two GDT entries). We'll set this up
      * after the TSS is created. We write raw 64-bit descriptor values below
      * in gdt_install because the TSS base spans 64 bits. */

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

    /* Initialize TSS and create GDT TSS descriptor (two entries). */
    tss_init();
    {
        uint64_t base = (uint64_t)tss_get_ptr();
        /* TSS size is 104 bytes; limit is size-1 */
        uint64_t tss_limit = 104 - 1;
        /* Build 16-byte TSS descriptor at gdt[5] and gdt[6] */
        uint64_t low = 0;
        uint64_t high = 0;
        /* low: bits 0-15 = limit_low, bits 16-39 = base_low(24), bits40-47 = type(0x89), bits48-51 = limit_hi, bits56-63 = base_mid(8) */
        low = (tss_limit & 0xFFFFULL);
        low |= ((base & 0xFFFFFFULL) << 16);
        low |= ((uint64_t)0x89ULL << 40); /* present, type = 0x9 (available 64-bit TSS) with P=1 -> 0x89 */
        low |= (((tss_limit >> 16) & 0xFULL) << 48);
        low |= (((base >> 24) & 0xFFULL) << 56);
        high = (base >> 32) & 0xFFFFFFFFULL;

        /* Write into GDT entries */
        *((uint64_t*)&gdt[5]) = low;
        *((uint64_t*)&gdt[6]) = high;
    }

    /* Load TR with the TSS selector (index 5 * 8) */
    __asm__ __volatile__("ltr %0" : : "r"((uint16_t)(5 * 8))); 
}
