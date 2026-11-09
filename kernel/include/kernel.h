#ifndef _KERNEL_H
#define _KERNEL_H

/*
 * NovaT_OS Kernel Master Header
 * Include this file to get all public kernel APIs
 */

/* Core types */
#include <types.h>
#include <errno.h>

/* Memory Management */
#include <mm/vmm.h>
#include <mm/frame.h>
#include <mm/heap.h>
#include <mm/paging.h>

/* Task Management */
#include <task/task.h>
#include <task/scheduler.h>
#include <task/signal.h>
#include <task/ipc.h>          /* Legacy IPC (deprecated) */

/* Filesystem */
#include <fs/vfs.h>
#include <fs/devfs.h>

/* Drivers */
#include <drivers/block.h>
#include <drivers/block_cache.h>
#include <drivers/pci.h>
#include <drivers/console.h>
#include <drivers/serial.h>
#include <drivers/keyboard.h>
#include <drivers/timer.h>
#include <drivers/framebuffer.h>
#include <drivers/acpi.h>
#include <drivers/nvme.h>
#include <drivers/xhci.h>
#include <drivers/i915.h>
#include <drivers/hda.h>

/* Capability IPC */
#include <capability/capability.h>
#include <capability/endpoint.h>
#include <capability/message.h>

/* Execution */
#include <exec/elf.h>

/* Library */
#include <string.h>
#include <panic.h>
#include <debug.h>
#include <debug/kgdb.h>
#include <debug/kdump.h>
#include <crypto.h>

/* Architecture */
#include <arch/x86_64/cpuid.h>
#include <arch/x86_64/msr.h>
#include <arch/x86_64/apic.h>

/* Kernel version */
#define KERNEL_VERSION_MAJOR 0
#define KERNEL_VERSION_MINOR 1
#define KERNEL_VERSION_PATCH 0
#define KERNEL_VERSION_STRING "0.1.0"

/* Build info */
#define KERNEL_BUILD_DATE __DATE__
#define KERNEL_BUILD_TIME __TIME__

/* Configuration */
#define CONFIG_SMP 0
#define CONFIG_KASLR 0
#define CONFIG_SMEP 1
#define CONFIG_SMAP 1
#define CONFIG_KPTI 0
#define CONFIG_DEBUG 1
#define CONFIG_VMM_DEBUG 0

#endif