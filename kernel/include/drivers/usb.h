#ifndef _USB_H
#define _USB_H

#include <stdint.h>

/*
 * Shared USB protocol definitions (K2b).
 *
 * These constants and descriptor layouts are transport-independent. The xHCI
 * host controller, HID keyboard and mass-storage drivers build on them; no
 * kernel state lives here.
 */

/* Device speeds as reported by the xHCI PORTSC speed field. */
#define USB_SPEED_FULL      1
#define USB_SPEED_LOW       2
#define USB_SPEED_HIGH      3
#define USB_SPEED_SUPER     4

/* Standard descriptor types (USB 2.0, table 9-5). */
#define USB_DESC_DEVICE             0x01
#define USB_DESC_CONFIGURATION      0x02
#define USB_DESC_STRING             0x03
#define USB_DESC_INTERFACE          0x04
#define USB_DESC_ENDPOINT           0x05
#define USB_DESC_DEVICE_QUALIFIER   0x06
#define USB_DESC_OTHER_SPEED_CONFIG 0x07
#define USB_DESC_INTERFACE_POWER    0x08
#define USB_DESC_BOS                0x0F
#define USB_DESC_DEVICE_CAPABILITY  0x10
#define USB_DESC_HID                0x21
#define USB_DESC_HID_REPORT         0x22
#define USB_DESC_HID_PHYSICAL       0x23
#define USB_DESC_HUB                0x29
#define USB_DESC_SS_EP_COMPANION    0x30

/* bmRequestType fields. */
#define USB_REQ_DIR_MASK        0x80
#define USB_REQ_DIR_OUT         0x00
#define USB_REQ_DIR_IN          0x80
#define USB_REQ_TYPE_MASK       0x60
#define USB_REQ_TYPE_STANDARD   0x00
#define USB_REQ_TYPE_CLASS      0x20
#define USB_REQ_TYPE_VENDOR     0x40
#define USB_REQ_RECIP_MASK      0x1F
#define USB_REQ_RECIP_DEVICE    0x00
#define USB_REQ_RECIP_INTERFACE 0x01
#define USB_REQ_RECIP_ENDPOINT  0x02
#define USB_REQ_RECIP_OTHER     0x03

/* Standard request codes (USB 2.0, table 9-4). */
#define USB_REQ_GET_STATUS          0x00
#define USB_REQ_CLEAR_FEATURE       0x01
#define USB_REQ_SET_FEATURE         0x03
#define USB_REQ_SET_ADDRESS         0x05
#define USB_REQ_GET_DESCRIPTOR      0x06
#define USB_REQ_SET_DESCRIPTOR      0x07
#define USB_REQ_GET_CONFIGURATION   0x08
#define USB_REQ_SET_CONFIGURATION   0x09
#define USB_REQ_GET_INTERFACE       0x0A
#define USB_REQ_SET_INTERFACE       0x0B
#define USB_REQ_SYNCH_FRAME         0x0C

/* Endpoint descriptor bmAttributes. */
#define USB_EP_DIR_MASK         0x80
#define USB_EP_DIR_OUT          0x00
#define USB_EP_DIR_IN           0x80
#define USB_EP_NUM_MASK         0x0F
#define USB_EP_TYPE_MASK        0x03
#define USB_EP_TYPE_CONTROL     0x00
#define USB_EP_TYPE_ISOCHRONOUS 0x01
#define USB_EP_TYPE_BULK        0x02
#define USB_EP_TYPE_INTERRUPT   0x03

/* Base class codes. */
#define USB_CLASS_PER_INTERFACE 0x00
#define USB_CLASS_AUDIO         0x01
#define USB_CLASS_CDC           0x02
#define USB_CLASS_HID           0x03
#define USB_CLASS_PHYSICAL      0x05
#define USB_CLASS_IMAGE         0x06
#define USB_CLASS_PRINTER       0x07
#define USB_CLASS_MASS_STORAGE  0x08
#define USB_CLASS_HUB           0x09
#define USB_CLASS_CDC_DATA      0x0A
#define USB_CLASS_SMART_CARD    0x0B
#define USB_CLASS_VIDEO         0x0E
#define USB_CLASS_WIRELESS      0xE0
#define USB_CLASS_MISC          0xEF
#define USB_CLASS_APP_SPECIFIC  0xFE
#define USB_CLASS_VENDOR_SPEC   0xFF

/* HID class (USB HID 1.11). */
#define USB_HID_SUBCLASS_NONE       0x00
#define USB_HID_SUBCLASS_BOOT       0x01
#define USB_HID_PROTOCOL_NONE       0x00
#define USB_HID_PROTOCOL_KEYBOARD   0x01
#define USB_HID_PROTOCOL_MOUSE      0x02

#define USB_HID_REQ_GET_REPORT   0x01
#define USB_HID_REQ_GET_IDLE     0x02
#define USB_HID_REQ_GET_PROTOCOL 0x03
#define USB_HID_REQ_SET_REPORT   0x09
#define USB_HID_REQ_SET_IDLE     0x0A
#define USB_HID_REQ_SET_PROTOCOL 0x0B

/* Values for USB_HID_REQ_SET_PROTOCOL. */
#define USB_HID_BOOT_PROTOCOL    0x00
#define USB_HID_REPORT_PROTOCOL  0x01

/* Mass-storage class (USB MSC 1.0). */
#define USB_MSC_SUBCLASS_RBC        0x01
#define USB_MSC_SUBCLASS_MMC5       0x02
#define USB_MSC_SUBCLASS_QIC157     0x03
#define USB_MSC_SUBCLASS_UFI        0x04
#define USB_MSC_SUBCLASS_SFF8070I   0x05
#define USB_MSC_SUBCLASS_SCSI       0x06

#define USB_MSC_PROTOCOL_CBI        0x00
#define USB_MSC_PROTOCOL_CBI_NO_INT 0x01
#define USB_MSC_PROTOCOL_BOT        0x50
#define USB_MSC_PROTOCOL_UAS        0x62

/* Bulk-only transport signatures and status values. */
#define USB_BOT_CBW_SIGNATURE 0x43425355u  /* "USBC" */
#define USB_BOT_CSW_SIGNATURE 0x53425355u  /* "USBS" */
#define USB_BOT_CSW_PASSED    0x00
#define USB_BOT_CSW_FAILED    0x01
#define USB_BOT_CSW_PHASE     0x02

/* SCSI command opcodes used by the BOT driver. */
#define USB_SCSI_TEST_UNIT_READY     0x00
#define USB_SCSI_REQUEST_SENSE       0x03
#define USB_SCSI_INQUIRY             0x12
#define USB_SCSI_READ_CAPACITY_10    0x25
#define USB_SCSI_READ_10             0x28
#define USB_SCSI_WRITE_10            0x2A
#define USB_SCSI_SYNCHRONIZE_CACHE_10 0x35

#define USB_BOT_CBW_SIZE 31
#define USB_BOT_CSW_SIZE 13

/* Bulk-only transport class request: reset the mass-storage device. */
#define USB_MSC_REQ_RESET        0xFF
#define USB_MSC_RESET_TIMEOUT_MS 5000

/* Standard endpoint feature selector used for CLEAR_FEATURE. */
#define USB_FEATURE_ENDPOINT_HALT 0x00

/* Hub class requests (USB 2.0, 11.24). */
#define USB_HUB_REQ_GET_STATUS        0x00
#define USB_HUB_REQ_CLEAR_FEATURE     0x01
#define USB_HUB_REQ_SET_FEATURE       0x03

/* Hub class feature selectors (USB 2.0, 11.24.2). */
#define USB_HUB_FEAT_C_HUB_LOCAL_POWER  0
#define USB_HUB_FEAT_C_HUB_OVER_CURRENT 1
#define USB_HUB_FEAT_PORT_CONNECTION    0
#define USB_HUB_FEAT_PORT_ENABLE        1
#define USB_HUB_FEAT_PORT_SUSPEND       2
#define USB_HUB_FEAT_PORT_OVER_CURRENT  3
#define USB_HUB_FEAT_PORT_RESET         4
#define USB_HUB_FEAT_PORT_POWER         8
#define USB_HUB_FEAT_PORT_LOW_SPEED     9
#define USB_HUB_FEAT_C_PORT_CONNECTION  16
#define USB_HUB_FEAT_C_PORT_ENABLE      17
#define USB_HUB_FEAT_C_PORT_SUSPEND     18
#define USB_HUB_FEAT_C_PORT_OVER_CURRENT 19
#define USB_HUB_FEAT_C_PORT_RESET       20

/* Hub port status bits (USB 2.0, 11.24.2.7). */
#define USB_HUB_PORT_CONNECTION     (1u << 0)
#define USB_HUB_PORT_ENABLE         (1u << 1)
#define USB_HUB_PORT_SUSPEND        (1u << 2)
#define USB_HUB_PORT_OVER_CURRENT   (1u << 3)
#define USB_HUB_PORT_RESET          (1u << 4)
#define USB_HUB_PORT_POWER          (1u << 8)
#define USB_HUB_PORT_LOW_SPEED      (1u << 9)
#define USB_HUB_PORT_HIGH_SPEED     (1u << 10)
#define USB_HUB_PORT_TEST           (1u << 11)
#define USB_HUB_PORT_INDICATOR      (1u << 12)
#define USB_HUB_PORT_C_CONNECTION   (1u << 16)
#define USB_HUB_PORT_C_ENABLE       (1u << 17)
#define USB_HUB_PORT_C_SUSPEND      (1u << 18)
#define USB_HUB_PORT_C_OVER_CURRENT (1u << 19)
#define USB_HUB_PORT_C_RESET        (1u << 20)

/* Hub port change bits that must be acknowledged with CLEAR_FEATURE. */
#define USB_HUB_PORT_CHANGE_BITS \
    (USB_HUB_PORT_C_CONNECTION | USB_HUB_PORT_C_ENABLE | \
     USB_HUB_PORT_C_SUSPEND | USB_HUB_PORT_C_OVER_CURRENT | \
     USB_HUB_PORT_C_RESET)

/* Hub descriptor (USB 2.0, 11.23.2.1). DeviceRemovable and
 * PortPwrCtrlMask follow the fixed fields as bitmaps. */
typedef struct __attribute__((packed)) {
    uint8_t bDescLength;
    uint8_t bDescriptorType;
    uint8_t bNbrPorts;
    uint16_t wHubCharacteristics;
    uint8_t bPwrOn2PwrGood;
    uint8_t bHubContrCurrent;
    uint8_t bDeviceRemovable;
    uint8_t bPortPwrCtrlMask;
} usb_hub_descriptor_t;

/* USB 2.0 setup packet (8 bytes, little endian). */
typedef struct __attribute__((packed)) {
    uint8_t bmRequestType;
    uint8_t bRequest;
    uint16_t wValue;
    uint16_t wIndex;
    uint16_t wLength;
} usb_setup_packet_t;

typedef struct __attribute__((packed)) {
    uint8_t bLength;
    uint8_t bDescriptorType;
} usb_descriptor_header_t;

typedef struct __attribute__((packed)) {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t bcdUSB;
    uint8_t bDeviceClass;
    uint8_t bDeviceSubClass;
    uint8_t bDeviceProtocol;
    uint8_t bMaxPacketSize0;
    uint16_t idVendor;
    uint16_t idProduct;
    uint16_t bcdDevice;
    uint8_t iManufacturer;
    uint8_t iProduct;
    uint8_t iSerialNumber;
    uint8_t bNumConfigurations;
} usb_device_descriptor_t;

typedef struct __attribute__((packed)) {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t wTotalLength;
    uint8_t bNumInterfaces;
    uint8_t bConfigurationValue;
    uint8_t iConfiguration;
    uint8_t bmAttributes;
    uint8_t bMaxPower;
} usb_config_descriptor_t;

typedef struct __attribute__((packed)) {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bInterfaceNumber;
    uint8_t bAlternateSetting;
    uint8_t bNumEndpoints;
    uint8_t bInterfaceClass;
    uint8_t bInterfaceSubClass;
    uint8_t bInterfaceProtocol;
    uint8_t iInterface;
} usb_interface_descriptor_t;

typedef struct __attribute__((packed)) {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bEndpointAddress;
    uint8_t bmAttributes;
    uint16_t wMaxPacketSize;
    uint8_t bInterval;
} usb_endpoint_descriptor_t;

typedef struct __attribute__((packed)) {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t bcdHID;
    uint8_t bCountryCode;
    uint8_t bNumDescriptors;
    uint8_t bReportDescriptorType;
    uint16_t wReportDescriptorLength;
} usb_hid_descriptor_t;

/* Bulk-only transport command block wrapper. */
typedef struct __attribute__((packed)) {
    uint32_t signature;
    uint32_t tag;
    uint32_t data_length;
    uint8_t flags;
    uint8_t lun;
    uint8_t cdb_length;
    uint8_t cdb[16];
} usb_bot_cbw_t;

/* Bulk-only transport command status wrapper. */
typedef struct __attribute__((packed)) {
    uint32_t signature;
    uint32_t tag;
    uint32_t residue;
    uint8_t status;
} usb_bot_csw_t;

#endif /* _USB_H */
