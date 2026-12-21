ENTRY(_start)
SECTIONS {
 . = 0x8c010000;
 .text : { *(.text.start) *(.text*) *(.rodata*) }
 .data : { *(.data*) }
 .bss (NOLOAD) : { *(.bss*) *(COMMON) }
 /DISCARD/ : { *(.comment) *(.eh_frame*) }
}
