/* Zone Scanner: .data/.bss (10752 bytes) at the top of the RAM window, the canvas keeps 57 rows */
ENTRY(cdk_header)

MEMORY
{
    SLOT (rx)  : ORIGIN = 0x080d0000, LENGTH = 108K
    WRAM (rwx) : ORIGIN = 0x20006C00, LENGTH = 0x2A00
}

SECTIONS
{
    .text :
    {
        KEEP(*(.cdk_header))
        ASSERT(. == ORIGIN(SLOT) + 64, "the component header must be first and 64 bytes");
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    } > SLOT

    .ARM.exidx : { *(.ARM.exidx*) } > SLOT

    .data : ALIGN(4)
    {
        _sdata = .;
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > WRAM AT > SLOT
    _sidata = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        _sbss = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > WRAM

    _ram_size = _ebss - _sdata;


    /DISCARD/ : { *(.ARM.attributes) *(.comment) *(.init*) *(.fini*) }
}
