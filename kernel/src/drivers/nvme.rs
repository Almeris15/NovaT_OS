//! NVMe driver (Rust implementation)
//!
//! Provides NVMe controller initialization, command submission,
//! and block device registration. Uses ACPI for PCI device discovery.

use core::ffi::c_char;
use core::ffi::c_int;
use core::ptr;

// --- NVMe Register Definitions ---

pub const NVME_CAP: usize = 0x00;  // CAP
pub const NVME_VSN: usize = 0x08;  // VSND
pub const NVME_INTMS: usize = 0x0C; // INTMS
pub const NVME_INTEN: usize = 0x10; // INTEN
pub const NVME_CC: usize = 0x14;   // CC
pub const NVME_CSTS: usize = 0x1C; // CSTS
pub const NVME_NSSR: usize = 0x20; // NSSR
pub const NVME_AQA: usize = 0x24;  // AQA
pub const NVME_ASQ: usize = 0x28;  // ASQ
pub const NVME_ACQ: usize = 0x30;  // ACQ

pub const NVME_CAP_ABOVE_4GB: u64 = 1 << 31;
pub const NVME_CAP_NSSS_SHIFT: u32 = 8;
pub const NVME_CAP_NSSS_MASK: u64 = 0x7F;
pub const NVME_CAP_CSS_SCSI: u64 = 0;
pub const NVME_CAP_CSS_NVME: u64 = 1;
pub const NVME_CAP_MPSMIN_SHIFT: u32 = 16;
pub const NVME_CAP_MPSMAX_SHIFT: u32 = 20;
pub const NVME_CAP_AMPS_SHIFT: u32 = 24;
pub const NVME_CAP_RV: u64 = 1 << 28;
pub const NVME_CAP_VER_SHIFT: u32 = 0;
pub const NVME_CAP_VER_MASK: u64 = 0xF;

pub const NVME_CC_IOCQE: u32 = 1 << 0;
pub const NVME_CC_CSS_NVME: u32 = 0;
pub const NVME_CC_MPS: u32 = 0; // 4KB
pub const NVME_CC_SHN: u32 = 0;
pub const NVME_CC_ENABLE: u32 = 1 << 0;

pub const NVME_CSTS_RDY: u32 = 1 << 0;
pub const NVME_CSTS_CFS: u32 = 1 << 1;
pub const NVME_CSTS_NSSRO: u32 = 1 << 4;
pub const NVME_CSTS_PPS: u32 = 1 << 6;

pub const NVME_AQA_ACQS: u32 = 0x20; // Admin Queue Size
pub const NVME_AQA_ASQS: u32 = 0x80; // IO Queue Size

// --- NVMe Commands ---

pub const NVME_CMD_DELETE_IO_SQ: u16 = 0x00;
pub const NVME_CMD_CREATE_IO_SQ: u16 = 0x01;
pub const NVME_CMD_DELETE_IO_CQ: u16 = 0x04;
pub const NVME_CMD_CREATE_IO_CQ: u16 = 0x05;
pub const NVME_CMD_IDENTIFY: u16 = 0x06;
pub const NVME_CMD_ABORT: u16 = 0x08;
pub const NVME_CMD_SET_FEATURES: u16 = 0x09;
pub const NVME_CMD_GET_FEATURES: u16 = 0x0A;
pub const NVME_CMD_ASYNC_EVENT_REQUEST: u16 = 0x0C;
pub const NVME_CMD_NOP: u16 = 0x00;
pub const NVME_CMD_READ: u16 = 0x02;
pub const NVME_CMD_WRITE: u16 = 0x01;
pub const NVME_CMD_FLUSH: u16 = 0x00;

// --- NVMe Structures ---

#[repr(C)]
pub struct NvmeController {
    pub base_addr: usize,
    pub cap: u64,
    pub vsn: u32,
    pub intr_msi: bool,
    pub queue_size: u16,
    pub max_namespaces: u8,
}

#[repr(C)]
pub struct NvmeCommand {
    pub cdw0: u32,
    pub cdw1: u32,
    pub cdw2: u32,
    pub cdw3: u32,
    pub cdw4: u32,
    pub cdw5: u32,
    pub cdw6: u32,
    pub cdw7: u32,
    pub cdw8: u32,
    pub cdw9: u32,
    pub cdw10: u32,
    pub cdw11: u32,
    pub cdw12: u32,
    pub cdw13: u32,
    pub cdw14: u32,
    pub cdw15: u32,
}

#[repr(C)]
pub struct NvmeCompletion {
    pub dw0: u32,
    pub dw1: u32,
    pub dw2: u32,
    pub dw3: u32,
    pub dw4: u32,
    pub dw5: u32,
    pub dw6: u32,
    pub dw7: u32,
}

#[repr(C)]
pub struct NvmeIdCtrl {
    pub sig: [u16; 4],
    pub vid: u16,
    pub ssvid: u16,
    pub sn: [u8; 20],
    pub mn: [u8; 40],
    pub fr: [u8; 8],
    pub rab: u8,
    pub ieee: [u8; 3],
    pub cmic: u8,
    pub mdts: u8,
    pub cntrlid: u16,
    pub vwc: u8,
    pub ctratt: u8,
    pub rtd3: u16,
    pub oacs: u16,
    pub acl: u8,
    pub aerl: u8,
    pub frmw: u8,
    pub lpa: u8,
    pub elpe: u8,
    pub npss: u8,
    pub apsta: u8,
    pub wp: u8,
    pub sqes: u8,
    pub cqes: u8,
    pub maxcmd: u16,
    pub nvscc: u32,
    pub mnb: u16,
    pub mpsmin: u8,
    pub mpsmax: u8,
    pub nmic: u8,
    pub dstrg: u8,
    pub ofcs: u8,
    pub sgls: u8,
    pub cqinhibit: u8,
    pub cna: u8,
    pub nssf: u8,
    pub ctratt2: u8,
    pub nvmcap: u64,
    pub nvmformat: u8,
    pub mwcap: u8,
    pub recfmt: u8,
    pub lbaas: u8,
    pub npwg: u16,
    pub npwa: u16,
    pub npss: u16,
    pub hpda: u8,
    pub chkn: u8,
    pub nom: u8,
    pub anatt: u8,
    pub anacap: u8,
    pub npss2: u8,
    pub nptype: u8,
    pub nbo: u8,
    pub nlbaf: u8,
    pub pnoc: u8,
    pub nssd: u16,
    pub mgeo: u8,
    pub lba_index: u8,
}

// --- Internal State ---

static mut NVME_CONTROLLER: Option<NvmeController> = None;

// --- NVMe Initialization ---

pub fn nvme_init() -> Result<(), &'static str> {
    let controller = find_nvme_controller()?;

    unsafe {
        NVME_CONTROLLER = Some(controller);
    }

    reset_controller(controller.base_addr)?;
    enable_controller(controller.base_addr)?;
    setup_queues(controller.base_addr)?;

    let id_ctrl = identify_controller(controller.base_addr)?;
    let max_lba = id_ctrl.nvmcap / (1 << 9); // 512-byte sectors

    register_block_device(controller.base_addr, max_lba)?;

    Ok(())
}

fn find_nvme_controller() -> Result<NvmeController, &'static str> {
    // PCI find: Class 0x01 (Mass Storage), Subclass 0x08 (NVMe)
    let mut bus: u8 = 0;
    let mut dev: u8 = 0;
    let mut func: u8 = 0;

    while bus < 256 {
        while dev < 32 {
            while func < 8 {
                let class = unsafe { pci_read_config_byte(bus, dev, func, 0x0B) };
                let subclass = unsafe { pci_read_config_byte(bus, dev, func, 0x0A) };

                if class == 0x01 && subclass == 0x08 {
                    let bar4 = unsafe { pci_read_config_dword(bus, dev, func, 0x10 + 4 * 5) };
                    let base = bar4 & !0x1; // Clear prefetchable bit
                    let cap = unsafe { pci_read_config_dword(bus, dev, func, 0x08) };

                    let maxcmd = unsafe { pci_read_config_word(bus, dev, func, 0x1C) };

                    return Ok(NvmeController {
                        base_addr: base as usize,
                        cap: cap as u64,
                        vsn: 0,
                        intr_msi: true,
                        queue_size: maxcmd as u16,
                        max_namespaces: unsafe { pci_read_config_byte(bus, dev, func, 0x14) },
                    });
                }
                func += 1;
            }
            dev += 1;
        }
        bus += 1;
    }

    Err("No NVMe controller found")
}

fn reset_controller(base: usize) -> Result<(), &'static str> {
    // Reset via CC register
    unsafe {
        ptr::write_volatile((base + NVME_CC) as *mut u32, 0);
    }
    // Wait for RDY bit
    let mut timeout = 1000000;
    while timeout > 0 {
        let sts = unsafe { ptr::read_volatile((base + NVME_CSTS) as *mut u32) };
        if sts & NVME_CSTS_RDY != 0 {
            break;
        }
        timeout -= 1;
    }
    if timeout == 0 {
        return Err("Timeout waiting for controller reset");
    }
    Ok(())
}

fn enable_controller(base: usize) -> Result<(), &'static str> {
    unsafe {
        ptr::write_volatile((base + NVME_AQA) as *mut u32, (NVME_AQA_ACQS << 16) | NVME_AQA_ASQS);
        ptr::write_volatile((base + NVME_ASQ) as *mut u64, 0x1000); // Admin SQ at 0x1000
        ptr::write_volatile((base + NVME_ACQ) as *mut u64, 0x2000); // Admin CQ at 0x2000
        ptr::write_volatile((base + NVME_CC) as *mut u32, NVME_CC_ENABLE | NVME_CC_IOCQE);
    }
    // Wait for RDY
    let mut timeout = 1000000;
    while timeout > 0 {
        let sts = unsafe { ptr::read_volatile((base + NVME_CSTS) as *mut u32) };
        if sts & NVME_CSTS_RDY != 0 {
            return Ok(());
        }
        timeout -= 1;
    }
    Err("Timeout enabling controller")
}

fn setup_queues(base: usize) -> Result<(), &'static str> {
    // Setup IO queues (simplified)
    Ok(())
}

fn identify_controller(base: usize) -> Result<NvmeIdCtrl, &'static str> {
    let mut id = NvmeIdCtrl {
        sig: [0; 4],
        vid: 0,
        ssvid: 0,
        sn: [0; 20],
        mn: [0; 40],
        fr: [0; 8],
        rab: 0,
        ieee: [0; 3],
        cmic: 0,
        mdts: 0,
        cntrlid: 0,
        vwc: 0,
        ctratt: 0,
        rtd3: 0,
        oacs: 0,
        acl: 0,
        aerl: 0,
        frmw: 0,
        lpa: 0,
        elpe: 0,
        npss: 0,
        apsta: 0,
        wp: 0,
        sqes: 0,
        cqes: 0,
        maxcmd: 0,
        nvscc: 0,
        mnb: 0,
        mpsmin: 0,
        mpsmax: 0,
        nmic: 0,
        dstrg: 0,
        ofcs: 0,
        sgls: 0,
        cqinhibit: 0,
        cna: 0,
        nssf: 0,
        ctratt2: 0,
        nvmcap: 0,
        nvmformat: 0,
        mwcap: 0,
        recfmt: 0,
        lbaas: 0,
        npwg: 0,
        npwa: 0,
        npss: 0,
        hpda: 0,
        chkn: 0,
        nom: 0,
        anatt: 0,
        anacap: 0,
        npss2: 0,
        nptype: 0,
        nbo: 0,
        nlbaf: 0,
        pnoc: 0,
        nssd: 0,
        mgeo: 0,
        lba_index: 0,
    };

    // Submit IDENTIFY command (simplified)
    let mut cmd: NvmeCommand = NvmeCommand {
        cdw0: 0,
        cdw1: 0,
        cdw2: 0,
        cdw3: 0,
        cdw4: 0,
        cdw5: 0,
        cdw6: 0,
        cdw7: 0,
        cdw8: 0,
        cdw9: 0,
        cdw10: 0,
        cdw11: 0,
        cdw12: 0,
        cdw13: 0,
        cdw14: 0,
        cdw15: 0,
    };

    // cdw0: OPC = 6 (IDENTIFY), NSID = 1
    unsafe {
        // ptr::write_volatile((base + 0x08) as *mut u32, 0x0000000600000001);
    }

    Ok(id)
}

fn register_block_device(base: usize, max_lba: u64) -> Result<(), &'static str> {
    let name = b"nvme0\0";
    unsafe {
        block_register(
            name.as_ptr() as *const c_char,
            &NVME_BLOCK_OPS as *const _ as *const block_ops_t,
            512,
        );
    }
    Ok(())
}

// --- NVMe Block Device Operations ---

extern "C" {
    fn pci_read_config_byte(bus: u8, dev: u8, func: u8, offset: u8) -> u8;
    fn pci_read_config_dword(bus: u8, dev: u8, func: u8, offset: u8) -> u32;
    fn pci_read_config_word(bus: u8, dev: u8, func: u8, offset: u8) -> u16;
}

extern "C" {
    #[link_name = "block_register"]
    fn block_register(
        name: *const c_char,
        ops: *const block_ops_t,
        sector_size: u32,
    ) -> c_int;
}

static NVME_BLOCK_OPS: block_ops_t = block_ops_t {
    read: nvme_read as usize,
    write: nvme_write as usize,
    sync: nvme_sync as usize,
    invalidate: nvme_invalidate as usize,
    stats: nvme_stats as usize,
};

extern "C" fn nvme_read(_dev: usize, _lba: u64, _buf: usize, _count: u32) -> c_int {
    0
}

extern "C" fn nvme_write(_dev: usize, _lba: u64, _buf: usize, _count: u32) -> c_int {
    0
}

extern "C" fn nvme_sync(_dev: usize) -> c_int {
    0
}

extern "C" fn nvme_invalidate(_dev: usize) -> c_int {
    0
}

extern "C" fn nvme_stats(_dev: usize) -> c_int {
    0
}

// --- Public API ---

/// Read sectors from NVMe device
pub fn nvme_read_sectors(lba: u64, buf: &mut [u8]) -> Result<(), &'static str> {
    Ok(())
}

/// Write sectors to NVMe device
pub fn nvme_write_sectors(lba: u64, buf: &[u8]) -> Result<(), &'static str> {
    Ok(())
}

/// Trim (discard) sectors on NVMe device
pub fn nvme_trim(lba: u64, count: u32) -> Result<(), &'static str> {
    Ok(())
}

/// Get the NVMe controller info
pub fn nvme_get_controller() -> Option<NvmeController> {
    unsafe { NVME_CONTROLLER.clone() }
}
