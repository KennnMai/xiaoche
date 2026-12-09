ENTRY(Reset_Handler)
MEMORY
{
    /* Preserve the two calibration pages at 0x0800F800 and 0x0800FC00. */
    FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 0xF800
    RAM (rwx)  : ORIGIN = 0x20000000, LENGTH = 0x5000
}
_estack = ORIGIN(RAM) + LENGTH(RAM);
SECTIONS
{
    .isr_vector : { KEEP(*(.isr_vector)) } > FLASH
    .text :
    {
        *(.text*) *(.rodata*)
        . = ALIGN(4);
    } > FLASH
    .ARM.extab : { *(.ARM.extab*) } > FLASH
    .ARM.exidx : { *(.ARM.exidx*) } > FLASH
    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH
    _sidata = LOADADDR(.data);
    .bss (NOLOAD) :
    {
        . = ALIGN(8);
        _sbss = .;
        *(.bss*) *(COMMON)
        . = ALIGN(8);
        _ebss = .;
    } > RAM
    . = ALIGN(8);
    end = .;
    _end = .;
    ASSERT(_ebss <= _estack - 0x1000, "Insufficient space for the original 4 KiB stack")
}
