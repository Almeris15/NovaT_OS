/*
 * NovaT_OS UEFI Bootloader
 * Loads kernel from ESP with full handoff (memory map, framebuffer, RSDP)
 */

#include <efi.h>
#include <efilib.h>

#define KERNEL_LOAD_ADDR    0x100000  /* 1 MiB */
#define KERNEL_MAX_SIZE     (8 * 1024 * 1024)  /* 8 MiB max */

/* Boot parameter structure passed to kernel */
typedef struct {
    uint64_t magic;              /* Magic number for validation */
    uint64_t version;            /* Boot protocol version */
    uint64_t memory_map_addr;    /* Physical address of memory map */
    uint64_t memory_map_size;    /* Size of memory map in bytes */
    uint64_t memory_map_desc_size; /* Size of each descriptor */
    uint64_t memory_map_desc_ver;  /* Descriptor version */
    uint64_t framebuffer_addr;   /* Physical address of framebuffer */
    uint64_t framebuffer_size;   /* Framebuffer size in bytes */
    uint32_t framebuffer_width;  /* Framebuffer width in pixels */
    uint32_t framebuffer_height; /* Framebuffer height in pixels */
    uint32_t framebuffer_pitch;  /* Framebuffer pitch (bytes per scanline) */
    uint32_t framebuffer_bpp;    /* Bits per pixel */
    uint8_t  framebuffer_red_mask_size;   /* Red mask size */
    uint8_t  framebuffer_red_mask_shift;  /* Red mask shift */
    uint8_t  framebuffer_green_mask_size; /* Green mask size */
    uint8_t  framebuffer_green_mask_shift;/* Green mask shift */
    uint8_t  framebuffer_blue_mask_size;  /* Blue mask size */
    uint8_t  framebuffer_blue_mask_shift; /* Blue mask shift */
    uint8_t  framebuffer_reserved_mask_size; /* Reserved mask size */
    uint8_t  framebuffer_reserved_mask_shift;/* Reserved mask shift */
    uint64_t rsdp_addr;          /* Physical address of ACPI RSDP */
    uint64_t kernel_load_addr;   /* Where kernel was loaded */
    uint64_t kernel_size;        /* Kernel size in bytes */
} boot_params_t;

#define BOOT_PARAMS_MAGIC 0x4E4F5641544F5300ULL  /* "NOVATOS\0" */
#define BOOT_PARAMS_VERSION 1

EFI_STATUS
efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
    EFI_STATUS Status;
    EFI_LOADED_IMAGE_PROTOCOL *LoadedImage;
    EFI_DEVICE_PATH_PROTOCOL *DevicePath;
    EFI_FILE_PROTOCOL *RootDir, *KernelFile;
    UINTN KernelSize;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *GOP = NULL;
    EFI_MEMORY_DESCRIPTOR *MemoryMap = NULL;
    UINTN MemoryMapSize = 0, MapKey, DescriptorSize;
    UINT32 DescriptorVersion;
    VOID *RSDP = NULL;
    boot_params_t *BootParams;

    InitializeLib(ImageHandle, SystemTable);

    Print(L"NovaT_OS UEFI Bootloader v1.0\n");
    Print(L"==============================\n");

    /* Get loaded image protocol to find our device path */
    Status = uefi_call_wrapper(BS->HandleProtocol, 3, ImageHandle,
                               &gEfiLoadedImageProtocolGuid, (VOID**)&LoadedImage);
    if (EFI_ERROR(Status)) {
        Print(L"ERROR: HandleProtocol failed: %r\n", Status);
        goto error;
    }

    /* Get the device path for our volume */
    DevicePath = LoadedImage->FilePath;
    if (!DevicePath) {
        Print(L"ERROR: No device path\n");
        Status = EFI_NOT_FOUND;
        goto error;
    }

    /* Open the root directory of our volume (ESP) */
    Status = uefi_call_wrapper(BS->HandleProtocol, 3, LoadedImage->DeviceHandle,
                               &gEfiSimpleFileSystemProtocolGuid, (VOID**)&RootDir);
    if (EFI_ERROR(Status)) {
        Print(L"ERROR: SimpleFileSystemProtocol failed: %r\n", Status);
        goto error;
    }

    /* Open kernel file from ESP: \EFI\novatos\kernel.bin */
    Status = RootDir->Open(RootDir, &KernelFile, L"\\EFI\\novatos\\kernel.bin",
                           EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(Status)) {
        Print(L"ERROR: Failed to open kernel.bin: %r\n", Status);
        Print(L"       Expected at \\EFI\\novatos\\kernel.bin\n");
        goto error;
    }

    /* Get file size */
    EFI_FILE_INFO *FileInfo;
    UINTN FileInfoSize = sizeof(EFI_FILE_INFO) + 256;
    FileInfo = AllocatePool(FileInfoSize);
    if (!FileInfo) {
        Print(L"ERROR: Out of memory\n");
        Status = EFI_OUT_OF_RESOURCES;
        goto error;
    }

    Status = KernelFile->GetInfo(KernelFile, &gEfiFileInfoGuid, &FileInfoSize, FileInfo);
    if (EFI_ERROR(Status)) {
        Print(L"ERROR: GetInfo failed: %r\n", Status);
        FreePool(FileInfo);
        goto error;
    }

    KernelSize = (UINTN)FileInfo->FileSize;
    FreePool(FileInfo);

    if (KernelSize == 0 || KernelSize > KERNEL_MAX_SIZE) {
        Print(L"ERROR: Invalid kernel size: %u bytes\n", KernelSize);
        Status = EFI_BAD_BUFFER_SIZE;
        goto error;
    }

    Print(L"Loading kernel (%u bytes) to 0x%lx...\n", KernelSize, KERNEL_LOAD_ADDR);

    /* Allocate kernel buffer at fixed address */
    EFI_PHYSICAL_ADDRESS KernelAddr = KERNEL_LOAD_ADDR;
    Status = uefi_call_wrapper(BS->AllocatePages, 4, AllocateAddress, EfiLoaderData,
                               (KernelSize + 4095) / 4096, &KernelAddr);
    if (EFI_ERROR(Status)) {
        Print(L"ERROR: AllocatePages failed: %r\n", Status);
        goto error;
    }

    /* Read kernel */
    Status = KernelFile->Read(KernelFile, &KernelSize, (VOID*)(UINTN)KernelAddr);
    if (EFI_ERROR(Status)) {
        Print(L"ERROR: Read kernel failed: %r\n", Status);
        goto error;
    }

    Print(L"Kernel loaded successfully\n");

    /* Close file handles */
    KernelFile->Close(KernelFile);
    RootDir->Close(RootDir);

    /* ============================================================
     * Gather boot information for kernel handoff
     * ============================================================ */

    /* 1. Get Graphics Output Protocol (framebuffer) */
    Status = uefi_call_wrapper(BS->HandleProtocol, 3, ImageHandle,
                               &gEfiGraphicsOutputProtocolGuid, (VOID**)&GOP);
    if (EFI_ERROR(Status)) {
        /* Try locating GOP globally */
        EFI_HANDLE *Handles = NULL;
        UINTN HandleCount = 0;
        Status = uefi_call_wrapper(BS->LocateHandleBuffer, 5, ByProtocol,
                                   &gEfiGraphicsOutputProtocolGuid, NULL,
                                   &HandleCount, &Handles);
        if (!EFI_ERROR(Status) && HandleCount > 0) {
            Status = uefi_call_wrapper(BS->HandleProtocol, 3, Handles[0],
                                       &gEfiGraphicsOutputProtocolGuid, (VOID**)&GOP);
            FreePool(Handles);
        }
    }

    /* 2. Get ACPI RSDP from system configuration table */
    for (UINTN i = 0; i < SystemTable->NumberOfTableEntries; i++) {
        EFI_CONFIGURATION_TABLE *Table = &SystemTable->ConfigurationTable[i];
        if (CompareGuid(&Table->VendorGuid, &gEfiAcpiTableGuid) ||
            CompareGuid(&Table->VendorGuid, &gEfiAcpi20TableGuid)) {
            RSDP = Table->VendorTable;
            Print(L"Found RSDP at 0x%lx\n", (UINTN)RSDP);
            break;
        }
    }

    /* 3. Get memory map */
    Status = uefi_call_wrapper(BS->GetMemoryMap, 5, &MemoryMapSize, MemoryMap,
                               &MapKey, &DescriptorSize, &DescriptorVersion);
    if (Status == EFI_BUFFER_TOO_SMALL) {
        MemoryMap = AllocatePool(MemoryMapSize);
        if (!MemoryMap) {
            Print(L"ERROR: Out of memory for memory map\n");
            goto error;
        }
        Status = uefi_call_wrapper(BS->GetMemoryMap, 5, &MemoryMapSize, MemoryMap,
                                   &MapKey, &DescriptorSize, &DescriptorVersion);
    }

    if (EFI_ERROR(Status)) {
        Print(L"ERROR: GetMemoryMap failed: %r\n", Status);
        goto error;
    }

    Print(L"Memory map: %u entries, descriptor size %u, version %u\n",
          (UINTN)(MemoryMapSize / DescriptorSize), DescriptorSize, DescriptorVersion);

    /* Allocate boot parameters structure at a known location (below 1MB) */
    EFI_PHYSICAL_ADDRESS ParamsAddr = 0x8000; /* 32 KiB - safe area */
    Status = uefi_call_wrapper(BS->AllocatePages, 4, AllocateAddress, EfiLoaderData,
                               1, &ParamsAddr);
    if (EFI_ERROR(Status)) {
        Print(L"ERROR: Failed to allocate boot params: %r\n", Status);
        goto error;
    }
    BootParams = (boot_params_t*)(UINTN)ParamsAddr;
    ZeroMem(BootParams, sizeof(boot_params_t));

    /* Fill boot parameters */
    BootParams->magic = BOOT_PARAMS_MAGIC;
    BootParams->version = BOOT_PARAMS_VERSION;
    BootParams->memory_map_addr = (UINTN)MemoryMap;
    BootParams->memory_map_size = MemoryMapSize;
    BootParams->memory_map_desc_size = DescriptorSize;
    BootParams->memory_map_desc_ver = DescriptorVersion;
    BootParams->rsdp_addr = (UINTN)RSDP;
    BootParams->kernel_load_addr = KERNEL_LOAD_ADDR;
    BootParams->kernel_size = KernelSize;

    /* Fill framebuffer info if available */
    if (GOP && GOP->Mode) {
        BootParams->framebuffer_addr = GOP->Mode->FrameBufferBase;
        BootParams->framebuffer_size = GOP->Mode->FrameBufferSize;
        BootParams->framebuffer_width = GOP->Mode->Info->HorizontalResolution;
        BootParams->framebuffer_height = GOP->Mode->Info->VerticalResolution;
        BootParams->framebuffer_pitch = GOP->Mode->Info->PixelsPerScanLine * 4;
        BootParams->framebuffer_bpp = 32;

        /* Pixel format info */
        switch (GOP->Mode->Info->PixelFormat) {
            case PixelRedGreenBlueReserved8BitPerColor:
                BootParams->framebuffer_red_mask_size = 8;
                BootParams->framebuffer_red_mask_shift = 0;
                BootParams->framebuffer_green_mask_size = 8;
                BootParams->framebuffer_green_mask_shift = 8;
                BootParams->framebuffer_blue_mask_size = 8;
                BootParams->framebuffer_blue_mask_shift = 16;
                BootParams->framebuffer_reserved_mask_size = 8;
                BootParams->framebuffer_reserved_mask_shift = 24;
                break;
            case PixelBlueGreenRedReserved8BitPerColor:
                BootParams->framebuffer_red_mask_size = 8;
                BootParams->framebuffer_red_mask_shift = 16;
                BootParams->framebuffer_green_mask_size = 8;
                BootParams->framebuffer_green_mask_shift = 8;
                BootParams->framebuffer_blue_mask_size = 8;
                BootParams->framebuffer_blue_mask_shift = 0;
                BootParams->framebuffer_reserved_mask_size = 8;
                BootParams->framebuffer_reserved_mask_shift = 24;
                break;
            case PixelBitMask:
                BootParams->framebuffer_red_mask_size = 8;
                BootParams->framebuffer_red_mask_shift = 0;
                BootParams->framebuffer_green_mask_size = 8;
                BootParams->framebuffer_green_mask_shift = 8;
                BootParams->framebuffer_blue_mask_size = 8;
                BootParams->framebuffer_blue_mask_shift = 16;
                break;
            default:
                BootParams->framebuffer_red_mask_size = 8;
                BootParams->framebuffer_red_mask_shift = 0;
                BootParams->framebuffer_green_mask_size = 8;
                BootParams->framebuffer_green_mask_shift = 8;
                BootParams->framebuffer_blue_mask_size = 8;
                BootParams->framebuffer_blue_mask_shift = 16;
                break;
        }
        Print(L"Framebuffer: %ux%u @ 0x%lx (%u bpp, pitch %u)\n",
              BootParams->framebuffer_width, BootParams->framebuffer_height,
              BootParams->framebuffer_addr, BootParams->framebuffer_bpp,
              BootParams->framebuffer_pitch);
    } else {
        Print(L"WARNING: No GOP framebuffer found\n");
    }

    /* ============================================================
     * Exit Boot Services
     * ============================================================ */
    Print(L"Exiting boot services...\n");

    Status = uefi_call_wrapper(BS->ExitBootServices, 2, ImageHandle, MapKey);
    if (EFI_ERROR(Status)) {
        Print(L"ERROR: ExitBootServices failed: %r\n", Status);
        /* Memory map key may have changed, retry once */
        MemoryMapSize = 0;
        Status = uefi_call_wrapper(BS->GetMemoryMap, 5, &MemoryMapSize, NULL,
                                   &MapKey, &DescriptorSize, &DescriptorVersion);
        if (Status == EFI_BUFFER_TOO_SMALL) {
            MemoryMap = AllocatePool(MemoryMapSize);
            Status = uefi_call_wrapper(BS->GetMemoryMap, 5, &MemoryMapSize, MemoryMap,
                                       &MapKey, &DescriptorSize, &DescriptorVersion);
            if (!EFI_ERROR(Status)) {
                BootParams->memory_map_addr = (UINTN)MemoryMap;
                BootParams->memory_map_size = MemoryMapSize;
                Status = uefi_call_wrapper(BS->ExitBootServices, 2, ImageHandle, MapKey);
            }
        }
        if (EFI_ERROR(Status)) {
            Print(L"ERROR: ExitBootServices failed after retry: %r\n", Status);
            goto error;
        }
    }

    Print(L"Boot services exited. Jumping to kernel...\n");

    /* Pass boot parameters pointer in RDI (x86-64 System V ABI) */
    typedef void (*kernel_entry_t)(boot_params_t*);
    kernel_entry_t kernel_entry = (kernel_entry_t)(UINTN)KERNEL_LOAD_ADDR;
    kernel_entry(BootParams);

    /* Should never reach here */
    return EFI_SUCCESS;

error:
    Print(L"Boot failed. Halt.\n");
    while (1) {
        __asm__ __volatile__("hlt");
    }
}