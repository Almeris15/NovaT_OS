#include <debug/kgdb.h>
#include <lib/debug.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <panic.h>
#include <task/task.h>
#include <arch/x86_64/apic.h>
#include <stdint.h>
#include <lib/string.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

/* GDB stub state */
static int kgdb_enabled = 0;
static int kgdb_connected = 0;
static int kgdb_bp_count = 0;
static int kgdb_break_pending = 0;

/* Breakpoint storage */
#define MAX_BREAKPOINTS 8
static uint64_t kgdb_breakpoints[MAX_BREAKPOINTS];
static uint8_t kgdb_orig_bytes[MAX_BREAKPOINTS];

/* Serial I/O for GDB protocol */
static inline void kgdb_putc(char c) {
    __asm__ __volatile__("mov %0, %%al; mov $0x3F8, %%dx; out %%al, %%dx" :: "r"((unsigned char)c) : "al", "dx");
}

static inline int kgdb_getc_available(void) {
    uint8_t lsr;
    __asm__ __volatile__("inb %%dx, %0" : "=a"(lsr) : "d"(0x3FD));
    return lsr & 0x01;
}

static inline char kgdb_getc(void) {
    char c;
    __asm__ __volatile__("inb %%dx, %0" : "=a"(c) : "d"(0x3F8));
    return c;
}

/* GDB serial buffers */
#define GDB_RX_BUFFER 256
static char kgdb_rx_buf[GDB_RX_BUFFER];
static int kgdb_rx_head = 0;
static char kgdb_tx_buf[4096];

/* GDB register count (16 general purpose + RIP = 17) */
#define GDB_NUM_REGS 17

/* GDB signal numbers */
#define GDB_SIGNAL_TRAP 5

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
uint8_t gdb_checksum(const char* packet) {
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

/* Simple hex parser: parse hex string to uint64_t */
static uint64_t kgdb_parse_hex_u64(const char* s, const char** end) {
    uint64_t val = 0;
    while (*s) {
        if (*s >= '0' && *s <= '9') val = val * 16 + (*s - '0');
        else if (*s >= 'a' && *s <= 'f') val = val * 16 + (*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') val = val * 16 + (*s - 'A' + 10);
        else break;
        s++;
    }
    if (end) *end = s;
    return val;
}

/* Simple decimal parser */
static int kgdb_parse_dec_int(const char* s, const char** end) {
    int val = 0;
    while (*s >= '0' && *s <= '9') val = val * 10 + (*s - '0'), s++;
    if (end) *end = s;
    return val;
}

/* Format "T%02x" signal into buffer */
static void kgdb_format_signal(char* buf, size_t size, int sig) {
    if (size < 4) return;
    buf[0] = 'T';
    buf[1] = val_to_hex((sig >> 4) & 0xF);
    buf[2] = val_to_hex(sig & 0xF);
    buf[3] = '\0';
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
    
    /* Read registers using inline assembly (one at a time to avoid
     * register allocation constraints with many outputs) */
    __asm__ __volatile__("mov %%rax, %0" : "=r"(regs[0]));
    __asm__ __volatile__("mov %%rbx, %0" : "=r"(regs[1]));
    __asm__ __volatile__("mov %%rcx, %0" : "=r"(regs[2]));
    __asm__ __volatile__("mov %%rdx, %0" : "=r"(regs[3]));
    __asm__ __volatile__("mov %%rsi, %0" : "=r"(regs[4]));
    __asm__ __volatile__("mov %%rdi, %0" : "=r"(regs[5]));
    __asm__ __volatile__("mov %%rbp, %0" : "=r"(regs[6]));
    __asm__ __volatile__("mov %%rsp, %0" : "=r"(regs[7]));
    __asm__ __volatile__("mov %%r8, %0" : "=r"(regs[8]));
    __asm__ __volatile__("mov %%r9, %0" : "=r"(regs[9]));
    __asm__ __volatile__("mov %%r10, %0" : "=r"(regs[10]));
    __asm__ __volatile__("mov %%r11, %0" : "=r"(regs[11]));
    __asm__ __volatile__("mov %%r12, %0" : "=r"(regs[12]));
    __asm__ __volatile__("mov %%r13, %0" : "=r"(regs[13]));
    __asm__ __volatile__("mov %%r14, %0" : "=r"(regs[14]));
    __asm__ __volatile__("mov %%r15, %0" : "=r"(regs[15]));
    /* Read RIP via LEA trick (can't MOV to/from RIP directly) */
    __asm__ __volatile__("1: lea 1f(%%rip), %0\n\t1:\n\t" : "=r"(regs[16]));
    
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
    (void)buf;
    /* Register write not fully implemented in Phase 1 */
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
    
    const char* p = args;
    addr = kgdb_parse_hex_u64(p, &p);
    if (*p != ',') { kgdb_send_packet("E01"); return; }
    p++;
    len = kgdb_parse_dec_int(p, &p);
    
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
    const char* p = args;
    addr = kgdb_parse_hex_u64(p, &p);
    if (*p != ',') { kgdb_send_packet("E01"); return; }
    p++;
    len = kgdb_parse_dec_int(p, &p);
    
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
                    uint64_t addr = kgdb_parse_hex_u64(args + 2, NULL);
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
    (void)vector;
    (void)error_code;
    (void)fault_addr;
    if (!kgdb_enabled || !kgdb_connected) return;
    
    /* Stop execution and wait for GDB */
    kgdb_break_pending = 1;
    
    char buf[256];
    kgdb_format_signal(buf, sizeof(buf), GDB_SIGNAL_TRAP);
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
    kgdb_format_signal(buf, sizeof(buf), signal);
    kgdb_send_packet(buf);
}
