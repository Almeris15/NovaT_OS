#ifndef _XHCI_H
#define _XHCI_H

#include <stdint.h>

/*
 * xHCI host-controller definitions (K2b).
 *
 * Phase 1 brings the controller up, runs the command/event rings and
 * enumerates root-port devices. The public surface stays small: a bring-up
 * entry point, a readiness query and a device count. Ring, slot and endpoint
 * helpers are private to the driver, while the register and TRB vocabulary is
 * defined here so the controller code and USB class drivers share one source
 * of truth.
 */

/* PCI identification: serial bus, USB, xHCI programming interface. */
#define XHCI_PCI_CLASS     0x0C
#define XHCI_PCI_SUBCLASS  0x03
#define XHCI_PCI_PROG_IF   0x30

#define XHCI_PAGE_SIZE     4096u
#define XHCI_TRB_SIZE      16u
#define XHCI_MAX_PORTS     32
#define XHCI_MAX_SLOTS     64
#define XHCI_MAX_INTRS     1024

/* Capability registers, relative to BAR0. */
#define XHCI_CAP_CAPLENGTH   0x00
#define XHCI_CAP_HCIVERSION  0x02
#define XHCI_CAP_HCSPARAMS1  0x04
#define XHCI_CAP_HCSPARAMS2  0x08
#define XHCI_CAP_HCSPARAMS3  0x0C
#define XHCI_CAP_HCCPARAMS1  0x10
#define XHCI_CAP_DBOFF       0x14
#define XHCI_CAP_RTSOFF      0x18
#define XHCI_CAP_HCCPARAMS2  0x1C

/* HCSPARAMS1 fields. */
#define XHCI_HCS1_MAX_SLOTS(params)  ((params) & 0xFFu)
#define XHCI_HCS1_MAX_INTRS(params)  (((params) >> 8) & 0x7FFu)
#define XHCI_HCS1_MAX_PORTS(params)  (((params) >> 24) & 0xFFu)

/* HCCPARAMS1 fields. */
#define XHCI_HCC1_AC64  (1u << 0)
#define XHCI_HCC1_CSZ   (1u << 2)
#define XHCI_HCC1_PPC   (1u << 3)
#define XHCI_HCC1_LTC   (1u << 6)
#define XHCI_HCC1_NSS   (1u << 7)
#define XHCI_HCC1_PAE   (1u << 8)
#define XHCI_HCC1_SPC   (1u << 9)

/* Operational registers, relative to CAPLENGTH. */
#define XHCI_OP_USBCMD   0x00
#define XHCI_OP_USBSTS   0x04
#define XHCI_OP_PAGESIZE 0x08
#define XHCI_OP_DNCTRL   0x14
#define XHCI_OP_CRCR     0x18
#define XHCI_OP_DCBAAP   0x30
#define XHCI_OP_CONFIG   0x38

/* USBCMD bits. */
#define XHCI_CMD_RS     (1u << 0)
#define XHCI_CMD_HCRST  (1u << 1)
#define XHCI_CMD_INTE   (1u << 2)
#define XHCI_CMD_HSEE   (1u << 3)
#define XHCI_CMD_LHCRST (1u << 7)
#define XHCI_CMD_CSS    (1u << 8)
#define XHCI_CMD_CRS    (1u << 9)
#define XHCI_CMD_EWE    (1u << 10)

/* USBSTS bits. */
#define XHCI_STS_HCH  (1u << 0)
#define XHCI_STS_HSE  (1u << 2)
#define XHCI_STS_EINT (1u << 3)
#define XHCI_STS_PCD  (1u << 4)
#define XHCI_STS_CNR  (1u << 11)
#define XHCI_STS_HCE  (1u << 12)

/* CRCR bits and pointer mask. */
#define XHCI_CRCR_RCS (1u << 0)
#define XHCI_CRCR_CS  (1u << 1)
#define XHCI_CRCR_CA  (1u << 2)
#define XHCI_CRCR_CRR (1u << 3)
#define XHCI_CRCR_PTR_MASK (~0x3Full)

/* Root-hub port registers: operational base + 0x400 + (port - 1) * 0x10. */
#define XHCI_PORT_BASE    0x400u
#define XHCI_PORT_STRIDE  0x10u
#define XHCI_PORTSC       0x00
#define XHCI_PORTPMSC     0x04
#define XHCI_PORTLI       0x08
#define XHCI_PORTHLPMC    0x0C
#define XHCI_PORT_REG(opbase, port, reg) \
    ((opbase) + XHCI_PORT_BASE + ((uint32_t)(port) - 1u) * XHCI_PORT_STRIDE + \
     (uint32_t)(reg))

/* PORTSC bits. */
#define XHCI_PORTSC_CCS  (1u << 0)
#define XHCI_PORTSC_PED  (1u << 1)
#define XHCI_PORTSC_OCA  (1u << 3)
#define XHCI_PORTSC_PR   (1u << 4)
#define XHCI_PORTSC_PLS_MASK  (0xFu << 5)
#define XHCI_PORTSC_PLS(portsc)  (((portsc) >> 5) & 0xFu)
#define XHCI_PORTSC_PP   (1u << 9)
#define XHCI_PORTSC_SPEED(portsc)  (((portsc) >> 10) & 0xFu)
#define XHCI_PORTSC_PIC_MASK  (0x3u << 14)
#define XHCI_PORTSC_LWS  (1u << 16)
#define XHCI_PORTSC_CSC  (1u << 17)
#define XHCI_PORTSC_PEC  (1u << 18)
#define XHCI_PORTSC_WRC  (1u << 19)
#define XHCI_PORTSC_OCC  (1u << 20)
#define XHCI_PORTSC_PRC  (1u << 21)
#define XHCI_PORTSC_PLC  (1u << 22)
#define XHCI_PORTSC_CEC  (1u << 23)
#define XHCI_PORTSC_WCE  (1u << 25)
#define XHCI_PORTSC_WDE  (1u << 26)
#define XHCI_PORTSC_WOE  (1u << 27)
#define XHCI_PORTSC_DR   (1u << 30)
#define XHCI_PORTSC_WPR  (1u << 31)

#define XHCI_PORTSC_CHANGE_BITS \
    (XHCI_PORTSC_CSC | XHCI_PORTSC_PEC | XHCI_PORTSC_WRC | XHCI_PORTSC_OCC | \
     XHCI_PORTSC_PRC | XHCI_PORTSC_PLC | XHCI_PORTSC_CEC)

/* PORTSC port link states. */
#define XHCI_PLS_U0        0
#define XHCI_PLS_U3        3
#define XHCI_PLS_DISABLED  4
#define XHCI_PLS_RX_DETECT 5
#define XHCI_PLS_INACTIVE  6
#define XHCI_PLS_POLLING   7
#define XHCI_PLS_RECOVERY  8
#define XHCI_PLS_HOT_RESET 9
#define XHCI_PLS_COMPLIANCE 10
#define XHCI_PLS_RESUME    15

/* Runtime registers. The runtime base comes from RTSOFF; interrupter 0 is
 * the only one this driver uses. */
#define XHCI_INTR_BASE    0x20u
#define XHCI_INTR_STRIDE  0x20u
#define XHCI_INT_IMAN     0x00
#define XHCI_INT_IMOD     0x04
#define XHCI_INT_ERSTSZ   0x08
#define XHCI_INT_ERSTBA   0x10
#define XHCI_INT_ERDP     0x18
#define XHCI_INTR_REG(n, reg) \
    (XHCI_INTR_BASE + (uint32_t)(n) * XHCI_INTR_STRIDE + (uint32_t)(reg))

/* IMAN bits. */
#define XHCI_IMAN_IP   (1u << 0)
#define XHCI_IMAN_IE   (1u << 1)
#define XHCI_IMAN_EHB  (1u << 2)

/* ERDP bits and pointer mask. */
#define XHCI_ERDP_EHB       (1u << 3)
#define XHCI_ERDP_PTR_MASK  (~0x7ull)

/* Doorbell targets. */
#define XHCI_DB_COMMAND     0
#define XHCI_DB_DEVICE(slot) (slot)

/* TRB types. */
#define XHCI_TRB_NORMAL              1
#define XHCI_TRB_SETUP_STAGE         2
#define XHCI_TRB_DATA_STAGE          3
#define XHCI_TRB_STATUS_STAGE        4
#define XHCI_TRB_LINK                6
#define XHCI_TRB_NO_OP               8
#define XHCI_TRB_ENABLE_SLOT         9
#define XHCI_TRB_DISABLE_SLOT        10
#define XHCI_TRB_ADDRESS_DEVICE      11
#define XHCI_TRB_CONFIGURE_ENDPOINT  12
#define XHCI_TRB_EVALUATE_CONTEXT    13
#define XHCI_TRB_RESET_ENDPOINT      14
#define XHCI_TRB_STOP_ENDPOINT       15
#define XHCI_TRB_SET_TR_DEQUEUE      16
#define XHCI_TRB_RESET_DEVICE        17
#define XHCI_TRB_FORCE_HEADER        18
#define XHCI_TRB_NO_OP_COMMAND       23
#define XHCI_TRB_TRANSFER_EVENT      32
#define XHCI_TRB_COMMAND_COMPLETION  33
#define XHCI_TRB_PORT_STATUS_CHANGE  34
#define XHCI_TRB_HOST_CONTROLLER     37
#define XHCI_TRB_DEVICE_NOTIFICATION 38
#define XHCI_TRB_MFINDEX_WRAP        39

/* TRB control-field helpers. */
#define XHCI_TRB_TYPE(ctrl)       (((ctrl) >> 10) & 0x3Fu)
#define XHCI_TRB_SET_TYPE(type)   ((uint32_t)(type) << 10)
#define XHCI_TRB_CYCLE            (1u << 0)
#define XHCI_TRB_TC               (1u << 1)   /* Link TRB: toggle cycle */
#define XHCI_TRB_IOC              (1u << 5)   /* Normal TRB: interrupt on completion */
#define XHCI_TRB_IDT              (1u << 6)   /* Setup/Data TRB: immediate data */
#define XHCI_TRB_DIR_IN           (1u << 16)  /* Data/Status stage direction */
#define XHCI_TRB_CHAIN            (1u << 4)   /* Set CH on chained data TRBs */

/* Setup Stage TRB Transfer Type (TRT), control-dword bits 17:16. */
#define XHCI_TRT_NO_DATA          (0u << 16)
#define XHCI_TRT_OUT              (2u << 16)
#define XHCI_TRT_IN               (3u << 16)

/* Endpoint context ep_info2 fields. */
#define XHCI_EP2_CERR(n)          (((uint32_t)(n) & 0x3u) << 1)
#define XHCI_EP2_TYPE(t)          (((uint32_t)(t) & 0x7u) << 3)
#define XHCI_EP2_MAX_BURST(n)     (((uint32_t)(n) & 0xFFu) << 8)
#define XHCI_EP2_MPS(m)           (((uint32_t)(m) & 0xFFFFu) << 16)

/* Endpoint context ep_info fields. */
#define XHCI_EP1_INTERVAL(i)      (((uint32_t)(i) & 0xFFu) << 16)
#define XHCI_EP1_MAX_ESIT_LO(n)   ((uint32_t)(n) & 0xFFFFu)
#define XHCI_EP1_MAX_ESIT_HI(n)   (((uint32_t)(n) & 0xFFFFu) << 16)

/* Slot context fields. */
#define XHCI_SLOT_SPEED(s)        (((uint32_t)(s) & 0xFu) << 20)
#define XHCI_SLOT_HUB             (1u << 25)
#define XHCI_SLOT_CTX_ENTRIES(n)  (((uint32_t)(n) & 0x1Fu) << 27)
#define XHCI_SLOT_ROUTE(r)        ((uint32_t)(r) & 0xFFFFFu)
#define XHCI_SLOT_ROOT_PORT(p)    (((uint32_t)(p) & 0xFFu) << 16)
#define XHCI_SLOT_PORTS(n)        (((uint32_t)(n) & 0xFFu) << 24)
#define XHCI_SLOT_TT_SLOT(s)      ((uint32_t)(s) & 0xFFu)
#define XHCI_SLOT_TT_PORT(p)      (((uint32_t)(p) & 0xFFu) << 8)
#define XHCI_SLOT_STATE(s)        ((uint32_t)(s) & 0x7u)
#define XHCI_SLOT_ADDRESS(a)      (((uint32_t)(a) & 0xFFu) << 8)

/* EP0 max packet size for the initial Address Device command. */
#define XHCI_EP0_MPS_FS_LS  8u
#define XHCI_EP0_MPS_HS     64u
#define XHCI_EP0_MPS_SS     512u

/* Event TRB status/control decoding. */
#define XHCI_TRB_COMP_CODE(status)  (((status) >> 24) & 0xFFu)
#define XHCI_TRB_XFER_LEN(status)   ((status) & 0x00FFFFFFu)
#define XHCI_TRB_EP_ID(ctrl)        (((ctrl) >> 16) & 0x1Fu)
#define XHCI_TRB_SLOT_ID(ctrl)      (((ctrl) >> 24) & 0xFFu)
#define XHCI_TRB_PORT_ID(ctrl)      (((ctrl) >> 24) & 0xFFu)

/* Completion codes. */
#define XHCI_CC_INVALID          0
#define XHCI_CC_SUCCESS          1
#define XHCI_CC_DATA_BUFFER      2
#define XHCI_CC_BABBLE           3
#define XHCI_CC_USB_TRANSACTION  4
#define XHCI_CC_TRB              5
#define XHCI_CC_STALL            6
#define XHCI_CC_RESOURCE         7
#define XHCI_CC_BANDWIDTH        8
#define XHCI_CC_NO_SLOTS         9
#define XHCI_CC_SLOT_NOT_ENABLED 11
#define XHCI_CC_EP_NOT_ENABLED   12
#define XHCI_CC_SHORT_PACKET     13
#define XHCI_CC_RING_UNDERRUN    14
#define XHCI_CC_RING_OVERRUN     15
#define XHCI_CC_CONTEXT_STATE    19
#define XHCI_CC_NO_PING          20
#define XHCI_CC_EVENT_RING_FULL  21
#define XHCI_CC_COMMAND_ABORTED  25
#define XHCI_CC_STOPPED          26
#define XHCI_CC_RESET            28

/* Endpoint types in endpoint contexts. */
#define XHCI_EP_TYPE_ISOCH_OUT   1
#define XHCI_EP_TYPE_BULK_OUT    2
#define XHCI_EP_TYPE_INTERRUPT_OUT 3
#define XHCI_EP_TYPE_CONTROL     4
#define XHCI_EP_TYPE_ISOCH_IN    5
#define XHCI_EP_TYPE_BULK_IN     6
#define XHCI_EP_TYPE_INTERRUPT_IN 7

/* Slot states. */
#define XHCI_SLOT_DISABLED   0
#define XHCI_SLOT_ENABLED    1
#define XHCI_SLOT_DEFAULT    2
#define XHCI_SLOT_ADDRESSED  3
#define XHCI_SLOT_CONFIGURED 4

/* Input context add/drop flags: bit 0 is the slot, bit n is DCI n (EP0 is
 * DCI 1). */
#define XHCI_CTX_SLOT       (1u << 0)
#define XHCI_CTX_EP(dci)    (1u << (dci))

/* Context size in bytes: 32 by default, 64 when HCCPARAMS1.CSZ is set. */
#define XHCI_CTX_SIZE(csz)  ((csz) ? 64u : 32u)

/* One TRB (16 bytes) and one Event Ring Segment Table entry. */
typedef struct __attribute__((packed)) {
    uint64_t parameter;
    uint32_t status;
    uint32_t control;
} xhci_trb_t;

typedef struct __attribute__((packed)) {
    uint64_t base;
    uint32_t size;
    uint32_t reserved;
} xhci_erst_entry_t;

/* 32-byte slot context (the 64-byte CSZ variant has a reserved tail). */
typedef struct __attribute__((packed)) {
    uint32_t dev_info;   /* route string, speed, MTT, hub, context entries */
    uint32_t dev_info2;  /* max exit latency, root hub port, port count */
    uint32_t tt_info;    /* TTT and interrupter target */
    uint32_t dev_state;  /* slot state and device address */
    uint32_t reserved[4];
} xhci_slot_context_t;

/* 32-byte endpoint context. */
typedef struct __attribute__((packed)) {
    uint32_t ep_info;   /* state, mult, max streams, interval, ESIT high */
    uint32_t ep_info2;  /* CErr, EP type, burst, max packet size */
    uint32_t deq_low;   /* transfer-ring dequeue pointer, DCS in bit 0 */
    uint32_t deq_high;
    uint32_t tx_info;   /* average TRB length, ESIT low */
    uint32_t reserved[3];
} xhci_endpoint_context_t;

/* 32-byte input control context. */
typedef struct __attribute__((packed)) {
    uint32_t drop_flags;
    uint32_t add_flags;
    uint32_t reserved[6];
} xhci_input_context_t;

typedef struct __attribute__((packed)) {
    uint32_t dword[8];
} xhci_context32_t;

/* Public API. `xhci_init()` probes PCI, resets the controller, starts the
 * command/event rings and enumerates root-port devices; it is optional and a
 * machine without USB simply logs and continues. Boot-protocol HID keyboards
 * are switched to boot mode, assigned an interrupt-IN endpoint and armed.
 * `xhci_ready()` reports a running controller, `xhci_device_count()` the
 * number of addressed devices and `xhci_hid_keyboard_count()` the number of
 * armed boot keyboards. `xhci_poll()` drains the event ring, re-arms HID
 * transfers and injects translated keys; it is called from the keyboard poll
 * hook while the shell waits for input. Class drivers are added in later K2b
 * phases. */
int xhci_init(void);
int xhci_ready(void);
int xhci_device_count(void);
int xhci_hid_keyboard_count(void);
int xhci_hid_report_count(void);
int xhci_hub_count(void);
void xhci_poll(void);

#endif /* _XHCI_H */
