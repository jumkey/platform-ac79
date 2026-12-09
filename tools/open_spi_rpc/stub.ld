ENTRY(_start)

MEMORY
{
    SRAM (rwx) : ORIGIN = 0x01C10000, LENGTH = 0x00001000
}

SECTIONS
{
    .text : ALIGN(4)
    {
        KEEP(*(.text.entry))
        *(.text .text.*)
        *(.rodata .rodata.*)
    } > SRAM

    /DISCARD/ :
    {
        *(.comment)
        *(.note*)
        *(.eh_frame*)
    }
}
