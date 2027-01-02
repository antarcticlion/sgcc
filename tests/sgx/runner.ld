/* QEMU mps2-an505 用: コードと作業域は SSRAM、プログラムの PSRAM は 0x80000000 の 16MB */
MEMORY { RAM (rwx) : ORIGIN = 0x10000000, LENGTH = 4M }
ENTRY(reset_handler)
SECTIONS {
    .text : { KEEP(*(.vectors)) *(.text*) *(.rodata*) . = ALIGN(8); } > RAM
    .ARM.exidx : { *(.ARM.exidx*) } > RAM
    .data : { *(.data*) . = ALIGN(8); } > RAM
    .bss (NOLOAD) : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(8); __bss_end = .; } > RAM
    end = .;
    .stack (NOLOAD) : { . = ALIGN(8); . += 256K; __stack_top = .; } > RAM
}
