OUTPUT_ARCH(riscv)
ENTRY(_start)
SECTIONS {
  . = 0x80000000;
  .text : { *(.text.init) *(.text*) }
  .rodata : { *(.rodata*) }
  .data : ALIGN(4) { *(.data*) }
  .bss : { *(.bss*) *(COMMON) }
}
