ENTRY(start)
MEMORY { iram (rx) : ORIGIN = 0x40380000, LENGTH = 4096 }
SECTIONS {
    .text : ALIGN(4) { *(.literal .literal.*) *(.text .text.*) . = ALIGN(4); } >iram
    .unexpected : { *(.data* .sdata* .bss* .sbss* .rodata* .noinit* .init_array*) } >iram
    ASSERT(SIZEOF(.unexpected) == 0, "Only instructions and literals allowed")
}
