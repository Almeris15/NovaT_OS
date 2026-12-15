#ifndef _MM_MEMTEST_H
#define _MM_MEMTEST_H

/* Boot-time allocator self-test. The body is compiled only when
 * MEMORY_TEST=1; otherwise it is a no-op so normal images stay unchanged. */
void memory_selftest(void);
void memory_heap_failure_selftest(void);

#endif
