#ifndef _KDBG_H
#define _KDBG_H

#include <stdint.h>

/* GDB Remote Serial Protocol (RSP) debug stub
 * Provides kernel debugging over serial port using GDB protocol.
 * 
 * Usage:
 *   1. Launch QEMU with `-s -S` (GDB stub on port 1234, paused)
 *   2. Run `gdb build/kernel.elf`, connect to `target remote :1234`
 *   3. Use `continue`, `break *0x...`, `x/i $pc`, etc.
 *   4. kgdb_poll() must be called periodically from main loop or timer IRQ
 */

/* Initialize GDB debug stub over serial */
void kgdb_init(void);

/* Main poll function - call from timer IRQ or main loop
 * Handles incoming GDB packets and sends responses */
void kgdb_poll(void);

/* Handle a single GDB exception (breakpoint, watchpoint, etc.)
 * Called from exception handlers when CONFIG_KGDB is enabled */
void kgdb_handle_exception(uint32_t vector, uint64_t error_code, uint64_t fault_addr);

/* Send a GDB response packet
 * Returns 0 on success, -1 on error */
int kgdb_send_packet(const char* packet);

/* Receive a GDB command packet (blocking with timeout)
 * Returns packet length, 0 on timeout, -1 on error */
int kgdb_receive_packet(char* buf, int buf_size, int timeout_ms);

/* Set a software breakpoint at address
 * Returns 0 on success, -1 if already set or invalid */
int kgdb_set_breakpoint(uint64_t addr);

/* Remove a software breakpoint at address */
int kgdb_remove_breakpoint(uint64_t addr);

/* Query if GDB is connected */
int kgdb_is_connected(void);

/* Enable/disable GDB stub */
void kgdb_enable(void);
void kgdb_disable(void);

/* Read/write registers via GDB protocol
 * Called internally by kgdb_poll */
void kgdb_read_registers(char* buf);
void kgdb_write_registers(const char* buf);

/* Read/write memory via GDB protocol
 * Called internally by kgdb_poll */
void kgdb_read_memory(uint64_t addr, char* buf, int len);
void kgdb_write_memory(uint64_t addr, const char* buf, int len);

/* Handle continue/step commands */
void kgdb_continue(void);
void kgdb_step(void);

/* Handle kill command */
void kgdb_kill(void);

/* Send signal reason to GDB */
void kgdb_signal(int signal);

/* Hex encoding helpers */
int hex_to_val(char c);
char val_to_hex(int val);
int hex_strlen(const char* hex);
void hex_encode(char* dst, const uint8_t* src, int len);
void hex_decode(const char* src, uint8_t* dst, int len);

/* Checksum for GDB packets */
uint8_t gdb_checksum(const char* packet);

#endif
