/*
 * test_demand_paging.c - Test demand paging and stack growth
 * Tests: page fault handler allocates frames on demand for stack/heap access
 */

#include "libc/libc.h"

#define BIG_ARRAY_SIZE  (64 * 1024)  /* 64KB = 16 pages */

int main(int argc, char* argv[]) {
    write(1, "=== Demand Paging Test ===\n", 27);
    
    /* Test 1: Large stack array - accesses pages beyond initial mapping */
    write(1, "\n[Test 1] Large stack array access...\n", 38);
    
    volatile char big_array[BIG_ARRAY_SIZE];
    
    /* Write to every page of the array to trigger demand paging */
    for (int i = 0; i < BIG_ARRAY_SIZE; i += 4096) {
        big_array[i] = (char)(i / 4096);
    }
    
    /* Verify the data was written correctly */
    int errors = 0;
    for (int i = 0; i < BIG_ARRAY_SIZE; i += 4096) {
        if (big_array[i] != (char)(i / 4096)) {
            errors++;
        }
    }
    
    if (errors == 0) {
        write(1, "Stack array: all pages demand-paged OK\n", 40);
    } else {
        write(1, "Stack array: ERROR - data mismatch\n", 36);
        return 1;
    }
    
    /* Test 2: Stack growth - access below current stack pointer */
    write(1, "\n[Test 2] Deep stack growth...\n", 30);
    
    volatile char guard_page_area[4096];
    for (int i = 0; i < 4096; i += 4096) {
        guard_page_area[i] = 0x42;
    }
    
    if (guard_page_area[0] == 0x42) {
        write(1, "Stack growth: guard page area accessible OK\n", 45);
    } else {
        write(1, "Stack growth: ERROR\n", 20);
        return 1;
    }
    
    /* Test 3: Verify memory persistence after demand paging */
    write(1, "\n[Test 3] Memory persistence check...\n", 38);
    
    big_array[0] = 'A';
    big_array[4095] = 'Z';
    
    if (big_array[0] == 'A' && big_array[4095] == 'Z') {
        write(1, "Persistence: demand-paged pages retain data OK\n", 49);
    } else {
        write(1, "Persistence: ERROR - data lost\n", 31);
        return 1;
    }
    
    write(1, "\n=== Demand Paging Test Complete ===\n", 37);
    return 0;
}
