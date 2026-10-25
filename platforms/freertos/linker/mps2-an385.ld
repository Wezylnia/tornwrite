/* The memory of the ARM MPS2 AN385 board of QEMU: the image in the first megabyte of the ROM
 * alias, the data and the stack in the first megabyte of the RAM. */

ENTRY(reset_handler)

MEMORY
{
    FLASH (rx) : ORIGIN = 0x00000000, LENGTH = 1M
    RAM (rwx)  : ORIGIN = 0x20000000, LENGTH = 1M
}

stack_top = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .isr_vector :
    {
        KEEP(*(.isr_vector))
    } > FLASH

    .text :
    {
        *(.text*)
        *(.rodata*)
        *(.init)
        *(.fini)
    } > FLASH

    .ARM.exidx :
    {
        *(.ARM.exidx*)
    } > FLASH

    .data :
    {
        data_start = .;
        *(.data*)
        data_end = .;
    } > RAM AT > FLASH
    data_load_start = LOADADDR(.data);

    .bss :
    {
        bss_start = .;
        *(.bss*)
        *(COMMON)
        bss_end = .;
    } > RAM
}
