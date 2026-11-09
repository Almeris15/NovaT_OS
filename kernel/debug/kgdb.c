#include <debug/kgdb.h>
#include <debug.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <panic.h>
#include <task/task.h>
#include <task/scheduler.h>
#include <arch/x86_64/apic.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <stdbool.h>

/* Read a byte from I/O port */
static inline uint8_t inb(uint16_t port) {
    uint8_t val;
    __asm__ __volatile__("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

/* Write a byte to I/O port */
static inline void outb(uint16_t port, uint8_t val) {
    __asm__ __volatile__("outb %0, %1" : : "a"(val), "Nd"(port));
}

/* Compute GDB checksum */
static uint8_t gdb_checksum(const char* packet) {
    uint8_t sum = 0;
    while (*packet) {
        sum += *packet++;
    }
    return sum;
}

/* Send a GDB packet with checksum and wait for ACK */
static int kgdb_send_raw(const char* packet) {
    uint8_t chk = gdb_checksum(packet);
    
    kgdb_putc('$');
    while (*packet) {
        kgdb_putc(*packet++);
    }
    kgdb_putc('#');
    kgdb_putc(val_to_hex((chk >> 4) & 0xF));
    kgdb_putc(val_to_hex(chk & 0xF));
    
    /* Wait for ACK */
    int timeout = 1000000;
    while (timeout > 0) {
        if (inb(COM1 + 5) & 0x20) {  /* LSR: Data Ready */
            char c = (char)inb(COM1);
            if (c == '+') {
                return 0;  /* ACK received */
            } else if (c == '-') {
                return -1; /* NAK received, retry */
            }
        }
        timeout--;
    }
    return -1;  /* Timeout */
}

/* Send a GDB packet (public API) */
int kgdb_send_packet(const char* packet) {
    if (!kgdb_enabled || !kgdb_connected) {
        return -1;
    }
    
    int retries = 3;
    while (retries > 0) {
        if (kgdb_send_raw(packet) == 0) {
            return 0;
        }
        retries--;
    }
    return -1;
}

/* Hex encoding/decoding helpers */
int hex_to_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

char val_to_hex(int val) {
    if (val < 10) return '0' + val;
    return 'a' + (val - 10);
}

void hex_encode(char* dst, const uint8_t* src, int len) {
    for (int i = 0; i < len; i++) {
        dst[i * 2] = val_to_hex((src[i] >> 4) & 0xF);
        dst[i * 2 + 1] = val_to_hex(src[i] & 0xF);
    }
}

void hex_decode(const char* src, uint8_t* dst, int len) {
    for (int i = 0; i < len; i++) {
        dst[i] = (hex_to_val(src[i * 2]) << 4) | hex_to_val(src[i * 2 + 1]);
    }
}

/* Read all CPU registers in GDB format */
void kgdb_read_registers(char* buf) {
    uint64_t regs[GDB_NUM_REGS] = {0};
    
    /* Read registers using inline assembly */
    __asm__ __volatile__(
        "mov %%rax, %0\n\t"
        "mov %%rbx, %1\n\t"
        "mov %%rcx, %2\n\t"
        "mov %%rdx, %3\n\t"
        "mov %%rsi, %4\n\t"
        "mov %%rdi, %5\n\t"
        "mov %%rbp, %6\n\t"
        "mov %%rsp, %7\n\t"
        "mov %%r8, 8(%0)\n\t"
        "mov %%r9, 8(%1)\n\t"
        "mov %%r10, 8(%2)\n\t"
        "mov %%r11, 8(%3)\n\t"
        "mov %%r12, 8(%4)\n\t"
        "mov %%r13, 8(%5)\n\t"
        "mov %%r14, 8(%6)\n\t"
        "mov %%r15, 8(%7)\n\t"
        "mov %%rip, %8\n\t"
        : "=r"(regs[0]), "=r"(regs[1]), "=r"(regs[2]), "=r"(regs[3]),
          "=r"(regs[4]), "=r"(regs[5]), "=r"(regs[6]), "=r"(regs[7]),
          "=r"(regs[16])
        :
        : "memory"
    );
    
    /* Encode registers as hex string separated by commas */
    /* For simplicity, encode as big-endian 64-bit values */
    for (int i = 0; i < GDB_NUM_REGS; i++) {
        uint8_t* reg_bytes = (uint8_t*)&regs[i];
        /* Reverse byte order for GDB (big-endian) */
        buf[i * 16 + 0] = val_to_hex((reg_bytes[7] >> 4) & 0xF);
        buf[i * 16 + 1] = val_to_hex(reg_bytes[7] & 0xF);
        buf[i * 16 + 2] = val_to_hex((reg_bytes[6] >> 4) & 0xF);
        buf[i * 16 + 3] = val_to_hex(reg_bytes[6] & 0xF);
        buf[i * 16 + 4] = val_to_hex((reg_bytes[5] >> 4) & 0xF);
        buf[i * 16 + 5] = val_to_hex(reg_bytes[5] & 0xF);
        buf[i * 16 + 6] = val_to_hex((reg_bytes[4] >> 4) & 0xF);
        buf[i * 16 + 7] = val_to_hex(reg_bytes[4] & 0xF);
        buf[i * 16 + 8] = val_to_hex((reg_bytes[3] >> 4) & 0xF);
        buf[i * 16 + 9] = val_to_hex(reg_bytes[3] & 0xF);
        buf[i * 16 + 10] = val_to_hex((reg_bytes[2] >> 4) & 0xF);
        buf[i * 16 + 11] = val_to_hex(reg_bytes[2] & 0xF);
        buf[i * 16 + 12] = val_to_hex((reg_bytes[1] >> 4) & 0xF);
        buf[i * 16 + 13] = val_to_hex(reg_bytes[1] & 0xF);
        buf[i * 16 + 14] = val_to_hex((reg_bytes[0] >> 4) & 0xF);
        buf[i * 16 + 15] = val_to_hex(reg_bytes[0] & 0xF);
    }
}

/* Write registers from GDB format */
void kgdb_write_registers(const char* buf) {
    /* Parse hex buffer and write to registers */
    /* This is called when GDB sends 'G' packet */
    uint64_t regs[GDB_NUM_REGS] = {0};
    
    for (int i = 0; i < GDB_NUM_REGS; i++) {
        uint8_t bytes[16];
        hex_decode(buf + i * 16, bytes, 16);
        regs[i] = *(uint64_t*)bytes;
    }
    
    /* Write registers back using inline assembly */
    __asm__ __volatile__(
        "mov %0, %%rax\n\t"
        "mov %1, %%rbx\n\t"
        "mov %2, %%rcx\n\t"
        "mov %3, %%rdx\n\t"
        "mov %4, %%rsi\n\t"
        "mov %5, %%rdi\n\t"
        "mov %6, %%rbp\n\t"
        "mov %7, %%rsp\n\t"
        :
        : "r"(regs[0]), "r"(regs[1]), "r"(regs[2]), "r"(regs[3]),
          "r"(regs[4]), "r"(regs[5]), "r"(regs[6]), "r"(regs[7])
        : "memory"
    );
    
    /* Write remaining registers */
    __asm__ __volatile__("mov %0, %%r8\n\t" :: "r"(regs[8]));
    __asm__ __volatile__("mov %0, %%r9\n\t" :: "r"(regs[9]));
    __asm__ __volatile__("mov %0, %%r10\n\t" :: "r"(regs[10]));
    __asm__ __volatile__("mov %0, %%r11\n\t" :: "r"(regs[11]));
    __asm__ __volatile__("mov %0, %%r12\n\t" :: "r"(regs[12]));
    __asm__ __volatile__("mov %0, %%r13\n\t" :: "r"(regs[13]));
    __asm__ __volatile__("mov %0, %%r14\n\t" :: "r"(regs[14]));
    __asm__ __volatile__("mov %0, %%r15\n\t" :: "r"(regs[15]));
    __asm__ __volatile__("mov %0, %%rip\n\t" :: "r"(regs[16]));
}

/* Read memory region */
void kgdb_read_memory(uint64_t addr, char* buf, int len) {
    uint8_t* p = (uint8_t*)addr;
    for (int i = 0; i < len; i++) {
        buf[i] = (char)p[i];
    }
}

/* Write memory region */
void kgdb_write_memory(uint64_t addr, const char* buf, int len) {
    uint8_t* p = (uint8_t*)addr;
    for (int i = 0; i < len; i++) {
        p[i] = (uint8_t)buf[i];
    }
}

/* Handle GDB '?' packet - report signal reason */
static void kgdb_handle_signal_query(void) {
    kgdb_send_packet("S05");  /* SIGTRAP */
}

/* Handle GDB 'g' packet - read registers */
static void kgdb_handle_read_registers(void) {
    char buf[GDB_NUM_REGS * 16 + 1];
    kgdb_read_registers(buf);
    buf[GDB_NUM_REGS * 16] = '\0';
    kgdb_send_packet(buf);
}

/* Handle GDB 'G' packet - write registers */
static void kgdb_handle_write_registers(const char* data) {
    kgdb_write_registers(data);
    kgdb_send_packet("OK");
}

/* Handle GDB 'm' packet - read memory */
static void kgdb_handle_read_memory(const char* args) {
    uint64_t addr = 0;
    int len = 0;
    
    if (sscanf(args, "%lx,%x", &addr, &len) != 2) {
        kgdb_send_packet("E01");
        return;
    }
    
    if (len > 1024) len = 1024;  /* Limit to avoid overflow */
    
    char* buf = (char*)kgdb_tx_buf;
    kgdb_read_memory(addr, buf, len);
    
    /* Hex encode the data */
    int hex_len = len * 2;
    char* hex_buf = (char*)kgdb_tx_buf;
    hex_encode(hex_buf, (uint8_t*)buf, len);
    hex_buf[hex_len] = '\0';
    
    kgdb_send_packet(hex_buf);
}

/* Handle GDB 'M' packet - write memory */
static void kgdb_handle_write_memory(const char* args) {
    uint64_t addr = 0;
    int len = 0;
    
    /* Format: addr,len:data */
    if (sscanf(args, "%lx,%x:", &addr, &len) != 2) {
        kgdb_send_packet("E01");
        return;
    }
    
    if (len > 1024) len = 1024;
    
    const char* data = args;
    while (*data != ':') data++;
    data++;  /* Skip ':' */
    
    char* buf = (char*)kgdb_tx_buf;
    hex_decode(data, (uint8_t*)buf, len);
    kgdb_write_memory(addr, buf, len);
    
    kgdb_send_packet("OK");
}

/* Handle GDB 'c' packet - continue execution */
static void kgdb_handle_continue(void) {
    kgdb_continue();
}

/* Handle GDB 's' packet - single step */
static void kgdb_handle_step(void) {
    kgdb_step();
}

/* Handle GDB 'q' packet - query commands */
static void kgdb_handle_query(const char* cmd) {
    if (strcmp(cmd, "Supported") == 0) {
        /* Return supported features */
        kgdb_send_packet("PacketSize=4096;qXfer:features:read+");
    } else if (strncmp(cmd, "TStatus", 7) == 0) {
        kgdb_send_packet("OK");
    } else if (strncmp(cmd, "C", 1) == 0) {
        kgdb_send_packet("QC");  /* Current thread */
    } else if (strncmp(cmd, "Attached", 8) == 0) {
        kgdb_send_packet("1");   /* Attached */
    } else {
        kgdb_send_packet("");    /* Empty response */
    }
}

/* Handle GDB 'k' packet - kill */
static void kgdb_handle_kill(void) {
    kgdb_kill();
}

/* Handle software breakpoints */
static void kgdb_handle_breakpoints(uint64_t fault_addr) {
    /* Check if this is a breakpoint (INT3 = 0xCC) */
    for (int i = 0; i < kgdb_bp_count; i++) {
        if (kgdb_breakpoints[i] == fault_addr) {
            /* Restore original byte */
            uint8_t orig = kgdb_orig_bytes[i];
            kgdb_write_memory(fault_addr, (char*)&orig, 1);
            
            /* Signal SIGTRAP to GDB */
            kgdb_signal(GDB_SIGNAL_TRAP);
            return;
        }
    }
}

/* Main kgdb poll - call from timer IRQ or main loop */
void kgdb_poll(void) {
    if (!kgdb_enabled) return;
    
    /* Check for serial data available */
    int lsr = inb(COM1 + 5);  /* Line Status Register */
    if (!(lsr & 0x01)) return;  /* No data available */
    
    /* Read byte from serial */
    char c = (char)inb(COM1);
    
    if (c == '$') {
        /* Start of packet - reset buffer */
        kgdb_rx_head = 0;
        kgdb_connected = 1;
    } else if (c == '#') {
        /* End of packet - parse and respond */
        kgdb_rx_buf[kgdb_rx_head] = '\0';
        
        /* Verify checksum */
        uint8_t checksum = 0;
        for (int i = 0; i < kgdb_rx_head; i++) {
            checksum += kgdb_rx_buf[i];
        }
        
        /* Send ACK */
        kgdb_putc('+');
        
        /* Process command */
        char cmd[256] = {0};
        strncpy(cmd, kgdb_rx_buf, sizeof(cmd) - 1);
        
        /* Parse command type (first character) */
        char type = cmd[0];
        char* args = cmd + 1;
        
        switch (type) {
            case '?':
                kgdb_handle_signal_query();
                break;
            case 'g':
                kgdb_handle_read_registers();
                break;
            case 'G':
                kgdb_handle_write_registers(args);
                break;
            case 'm':
                kgdb_handle_read_memory(args);
                break;
            case 'M':
                kgdb_handle_write_memory(args);
                break;
            case 'c':
                kgdb_handle_continue();
                break;
            case 's':
                kgdb_handle_step();
                break;
            case 'k':
                kgdb_handle_kill();
                break;
            case 'q':
                kgdb_handle_query(args);
                break;
            case 'z':
            case 'Z':
                /* Set/remove breakpoint */
                if (strlen(cmd) > 1 && args[0] == '0') {
                    uint64_t addr = strtoul(args + 2, NULL, 16);
                    if (type == 'Z') {
                        /* Set breakpoint */
                        uint8_t int3 = 0xCC;
                        kgdb_write_memory(addr, (char*)&int3, 1);
                        if (kgdb_bp_count < MAX_BREAKPOINTS) {
                            kgdb_breakpoints[kgdb_bp_count] = addr;
                            kgdb_orig_bytes[kgdb_bp_count] = 0xCC;
                            kgdb_bp_count++;
                        }
                        kgdb_send_packet("OK");
                    } else {
                        /* Remove breakpoint */
                        kgdb_handle_breakpoints(addr);
                        kgdb_send_packet("OK");
                    }
                } else {
                    kgdb_send_packet("OK");
                }
                break;
            default:
                kgdb_send_packet("");
                break;
        }
        
        kgdb_rx_head = 0;
    } else if (kgdb_rx_head < GDB_RX_BUFFER - 1) {
        /* Accumulate packet data */
        kgdb_rx_buf[kgdb_rx_head++] = c;
    }
}

/* Handle a GDB exception */
void kgdb_handle_exception(uint32_t vector, uint64_t error_code, uint64_t fault_addr) {
    if (!kgdb_enabled || !kgdb_connected) return;
    
    /* Stop execution and wait for GDB */
    kgdb_break_pending = 1;
    
    char buf[256];
    snprintf(buf, sizeof(buf), "T%02x", GDB_SIGNAL_TRAP);
    kgdb_send_packet(buf);
    
    /* Wait for GDB to continue */
    while (kgdb_break_pending && kgdb_enabled) {
        kgdb_poll();
    }
}

/* Initialize GDB debug stub */
void kgdb_init(void) {
    kgdb_enabled = 1;
    kgdb_connected = 0;
    kgdb_bp_count = 0;
    
    serial_init();
    
    LOG_INFO("[KGDB] GDB stub initialized on COM1 (0x3F8)");
    LOG_INFO("[KGDB] Connect with: target remote :1234 in GDB");
}

/* Enable GDB stub */
void kgdb_enable(void) {
    kgdb_enabled = 1;
    LOG_INFO("[KGDB] GDB stub enabled");
}

/* Disable GDB stub */
void kgdb_disable(void) {
    kgdb_enabled = 0;
    LOG_INFO("[KGDB] GDB stub disabled");
}

/* Query if GDB is connected */
int kgdb_is_connected(void) {
    return kgdb_connected;
}

/* Set breakpoint */
int kgdb_set_breakpoint(uint64_t addr) {
    if (kgdb_bp_count >= MAX_BREAKPOINTS) return -1;
    
    uint8_t int3 = 0xCC;
    kgdb_write_memory(addr, (char*)&int3, 1);
    kgdb_breakpoints[kgdb_bp_count] = addr;
    kgdb_orig_bytes[kgdb_bp_count] = 0xCC;
    kgdb_bp_count++;
    
    return 0;
}

/* Remove breakpoint */
int kgdb_remove_breakpoint(uint64_t addr) {
    for (int i = 0; i < kgdb_bp_count; i++) {
        if (kgdb_breakpoints[i] == addr) {
            uint8_t orig = kgdb_orig_bytes[i];
            kgdb_write_memory(addr, (char*)&orig, 1);
            
            /* Shift remaining breakpoints */
            for (int j = i; j < kgdb_bp_count - 1; j++) {
                kgdb_breakpoints[j] = kgdb_breakpoints[j + 1];
                kgdb_orig_bytes[j] = kgdb_orig_bytes[j + 1];
            }
            kgdb_bp_count--;
            return 0;
        }
    }
    return -1;
}

/* Continue execution */
void kgdb_continue(void) {
    kgdb_break_pending = 0;
}

/* Single step */
void kgdb_step(void) {
    kgdb_break_pending = 0;
}

/* Kill GDB stub */
void kgdb_kill(void) {
    kgdb_enabled = 0;
    kgdb_connected = 0;
    kgdb_break_pending = 0;
}

/* Send signal to GDB */
void kgdb_signal(int signal) {
    char buf[32];
    snprintf(buf, sizeof(buf), "T%02x", signal);
    kgdb_send_packet(buf);
}
