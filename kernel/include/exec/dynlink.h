#ifndef _DYNLINK_H
#define _DYNLINK_H

#include <stdint.h>
#include <stddef.h>
#include <exec/elf.h>

struct task;

/* Fixed, deterministic load bias for the PT_INTERP interpreter. The main PIE
 * loads at ELF_PIE_BASE and shared libraries load above ELF_LIBRARY_BASE, so
 * the three regions cannot collide. */
#define ELF_INTERP_BASE  0x0000000002000000ULL
#define ELF_LIBRARY_BASE 0x0000000004000000ULL

/* Non-standard auxv entry carrying the main executable's ET_DYN load bias to
 * the interpreter. Linux-compatible AT_BASE carries the interpreter bias. */
#define AT_NOVAT_MAIN_BASE 0x20240001ULL

/* Read a whole ELF image from /bin, /mem, or Btrfs into a heap buffer. */
int elf_read_image(const char* path, uint8_t** out, size_t* out_size);

/* Register the dynamic metadata of the main executable that the kernel just
 * mapped. Called before control transfers to the PT_INTERP. The image buffer
 * is the file image (link-time addresses). */
int dynlink_register_main(struct task* task, uint64_t load_bias,
                          const uint8_t* image, size_t image_size);

/* Map a PT_INTERP image into the task and apply its self-contained
 * relocations. Returns the interpreter entry and load bias. */
int dynlink_map_interpreter(struct task* task, const char* path,
                            uint64_t* entry_out, uint64_t* base_out);

/* Drop every registry entry owned by the task (exec or task deletion). */
void dynlink_forget_task(struct task* task);

/* Snapshot/restore helpers for exec: the old image's objects must survive a
 * rejected exec and are only retired once the replacement has been loaded.
 * Isolating the snapshot keeps the loader from reusing objects whose pages
 * belong to the address space being replaced. */
uint32_t dynlink_snapshot_task(struct task* task);
void dynlink_isolate_snapshot(struct task* task, uint32_t mask);
void dynlink_restore_snapshot(struct task* task, uint32_t mask);
void dynlink_release_snapshot(struct task* task, uint32_t mask);
void dynlink_discard_after(struct task* task, uint32_t mask);

/* dlopen/dlsym/dlclose implementation used by the syscall layer. */
void* dynlink_open(struct task* task, const char* name, int flags);
void* dynlink_sym(struct task* task, void* handle, const char* name);
int dynlink_close(struct task* task, void* handle);

#endif
