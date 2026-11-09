ENTRY(_start)
OUTPUT_FORMAT(elf64-x86-64)

PHDRS
{
  text PT_LOAD FLAGS(5);  /* Read + Execute */
  rodata PT_LOAD FLAGS(4);  /* Read only */
  data PT_LOAD FLAGS(6);  /* Read + Write */
}

SECTIONS
{
  /* Load the kernel at 1 MiB */
  . = 1M;
  __kernel_start = .;

  .text : ALIGN(4K) {
    *(.text*)
  } :text

  .rodata : ALIGN(4K) {
    *(.rodata*)
  } :rodata

  .data : ALIGN(4K) {
    *(.data*)
  } :data
  __kernel_file_end = .;

  .bss : ALIGN(4K) {
    __bss_start = .;
    *(.bss*)
    *(COMMON)
    __bss_end = .;
  } :data
  __kernel_end = .;
}