#ifndef NET_NETTEST_H
#define NET_NETTEST_H

/* G14 boot self-test. Runs as a kernel task after the scheduler starts so its
 * sleeps observe real timer interrupts. */
void vm_network_selftest_task(void);

#endif
