ENTRY(_start)
MEMORY { ROM (rx) : ORIGIN = 0, LENGTH = 4M
         RAM (rw) : ORIGIN = 0xff0000, LENGTH = 64K }
SECTIONS {
  .vectors 0 : { KEEP(*(.vectors)) } > ROM
  .header 0x100 : { KEEP(*(.header)) } > ROM
  .text 0x200 : { *(.text.start) *(.text*) *(.rodata*) . = ALIGN(2); } > ROM
  __rom_end = .;
  .bss (NOLOAD) : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(2); __bss_end = .; } > RAM
  /DISCARD/ : { *(.note*) *(.comment*) *(.eh_frame*) }
}
