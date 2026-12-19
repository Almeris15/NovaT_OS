#include <stddef.h>
#include <mm/vma.h>
#include <arch/x86_64/syscall.h>

#define VMA_MIN_ADDR 0x10000ULL

static int vma_find_free_slot(const vma_table_t* table) {
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        if (!table->regions[i].used) return i;
    }
    return -1;
}

static int vma_find_free_slots(const vma_table_t* table, int needed) {
    int available = 0;
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        if (!table->regions[i].used) available++;
    }
    return available >= needed;
}

static int vma_same_attrs(const vma_t* a, const vma_t* b) {
    if (a->prot != b->prot || a->flags != b->flags) return 0;
    /* Grow-down regions are kept separate so a fault below one region can
     * never accidentally expand a neighbor. */
    if (a->flags & MAP_GROWSDOWN) return 0;
    return 1;
}

void vma_table_init(vma_table_t* table) {
    if (!table) return;
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        table->regions[i].used = 0;
    }
}

void vma_table_copy(vma_table_t* dst, const vma_table_t* src) {
    if (!dst || !src) return;
    *dst = *src;
}

int vma_count(const vma_table_t* table) {
    if (!table) return 0;
    int count = 0;
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        if (table->regions[i].used) count++;
    }
    return count;
}

vma_t* vma_find(vma_table_t* table, uint64_t addr) {
    if (!table) return NULL;
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        vma_t* v = &table->regions[i];
        if (v->used && addr >= v->start && addr < v->end) return v;
    }
    return NULL;
}

int vma_range_overlaps(const vma_table_t* table, uint64_t start, uint64_t end) {
    if (!table || end <= start) return 0;
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        const vma_t* v = &table->regions[i];
        if (!v->used) continue;
        if (v->start < end && start < v->end) return 1;
    }
    return 0;
}

int vma_add(vma_table_t* table, uint64_t start, uint64_t end, int prot,
            int flags, uint64_t file_offset) {
    if (!table || start >= end || (start & 0xFFFULL) || (end & 0xFFFULL)) {
        return -1;
    }
    if (vma_range_overlaps(table, start, end)) return -1;

    const int anonymous = (flags & MAP_ANONYMOUS) != 0;
    uint64_t length = end - start;

    vma_t* prev = NULL;
    vma_t* next = NULL;
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        vma_t* v = &table->regions[i];
        if (!v->used) continue;
        if (v->end == start) prev = v;
        if (v->start == end) next = v;
    }

    int merge_prev = 0;
    if (prev && vma_same_attrs(prev, &(vma_t){.prot = prot, .flags = flags})) {
        if (anonymous) {
            merge_prev = 1;
        } else if (prev->file_offset + (prev->end - prev->start) == file_offset) {
            merge_prev = 1;
        }
    }
    int merge_next = 0;
    if (next && vma_same_attrs(next, &(vma_t){.prot = prot, .flags = flags})) {
        if (anonymous) {
            merge_next = 1;
        } else if (file_offset + length == next->file_offset) {
            merge_next = 1;
        }
    }

    if (merge_prev && merge_next) {
        prev->end = next->end;
        next->used = 0;
        return 0;
    }
    if (merge_prev) {
        prev->end = end;
        return 0;
    }
    if (merge_next) {
        next->start = start;
        next->file_offset = file_offset;
        return 0;
    }

    int slot = vma_find_free_slot(table);
    if (slot < 0) return -1;
    vma_t* v = &table->regions[slot];
    v->start = start;
    v->end = end;
    v->file_offset = file_offset;
    v->prot = prot;
    v->flags = flags;
    v->used = 1;
    return 0;
}

vma_t* vma_find_growdown(vma_table_t* table, uint64_t page_addr) {
    vma_t* best = NULL;
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        vma_t* v = &table->regions[i];
        if (!v->used || !(v->flags & MAP_GROWSDOWN)) continue;
        if (page_addr >= v->start || page_addr >= v->end) continue;
        if (!best || v->start < best->start) best = v;
    }
    return best;
}

int vma_expand_down(vma_table_t* table, vma_t* region, uint64_t page_addr) {
    if (!table || !region || !region->used ||
        !(region->flags & MAP_GROWSDOWN)) {
        return -1;
    }
    if (page_addr >= region->start || page_addr < VMA_MIN_ADDR ||
        (page_addr & 0xFFFULL) != 0 ||
        page_addr + 0x1000ULL != region->start) {
        return -1;
    }
    /* Reject growth that would cross another mapping. */
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        vma_t* v = &table->regions[i];
        if (!v->used || v == region) continue;
        if (v->start < region->start && v->end > page_addr) return -1;
    }
    region->start = page_addr;
    return 0;
}

/* Split a region at `addr`, producing a new right-hand region. Returns 0 when
 * addr is already a boundary or the split succeeded. */
static int vma_split_at(vma_table_t* table, uint64_t addr) {
    if (!table) return -1;
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        vma_t* v = &table->regions[i];
        if (!v->used || addr <= v->start || addr >= v->end) continue;
        int slot = vma_find_free_slot(table);
        if (slot < 0) return -1;
        vma_t right = *v;
        right.start = addr;
        right.file_offset = v->file_offset + (addr - v->start);
        v->end = addr;
        table->regions[slot] = right;
        return 0;
    }
    return 0;
}

int vma_remove_range(vma_table_t* table, uint64_t start, uint64_t end) {
    if (!table || end <= start) return 0;
    if (!vma_range_overlaps(table, start, end)) return 0;

    /* A range strictly inside one region requires one additional slot. */
    int needed = 0;
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        vma_t* v = &table->regions[i];
        if (!v->used) continue;
        if (start > v->start && end < v->end) needed++;
    }
    if (!vma_find_free_slots(table, needed)) return -1;

    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        vma_t* v = &table->regions[i];
        if (!v->used || v->end <= start || v->start >= end) continue;

        if (start <= v->start && end >= v->end) {
            v->used = 0;
        } else if (start > v->start && end < v->end) {
            int slot = vma_find_free_slot(table);
            if (slot < 0) return -1; /* prechecked; keep region intact */
            vma_t right = *v;
            right.start = end;
            right.file_offset = v->file_offset + (end - v->start);
            v->end = start;
            table->regions[slot] = right;
        } else if (start > v->start) {
            /* Trim the upper part of the region. */
            v->end = start;
        } else {
            /* Trim the lower part of the region; end < v->end here. */
            uint64_t delta = end - v->start;
            v->start = end;
            v->file_offset += delta;
        }
    }
    return 0;
}

int vma_protect_range(vma_table_t* table, uint64_t start, uint64_t end,
                      int prot) {
    if (!table || end <= start) return 0;
    if (!vma_range_overlaps(table, start, end)) return 0;

    int needed = 0;
    int boundaries[2] = {0, 0};
    int boundary_count = 0;
    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        vma_t* v = &table->regions[i];
        if (!v->used || v->end <= start || v->start >= end) continue;
        if (start > v->start && start < v->end) boundaries[boundary_count++] = 1;
        if (end > v->start && end < v->end) boundaries[boundary_count++] = 2;
    }
    for (int i = 0; i < boundary_count; i++) {
        /* Two regions may need splitting at the same boundary only in theory;
         * count each potential split conservatively. */
        (void)boundaries[i];
        needed++;
    }
    if (!vma_find_free_slots(table, needed)) return -1;

    /* Split any region crossing either boundary. Re-scan after each split. */
    if (vma_split_at(table, start) != 0) return -1;
    if (vma_split_at(table, end) != 0) return -1;

    for (int i = 0; i < VMA_MAX_REGIONS; i++) {
        vma_t* v = &table->regions[i];
        if (!v->used) continue;
        if (v->start >= start && v->end <= end) v->prot = prot;
    }
    return 0;
}
