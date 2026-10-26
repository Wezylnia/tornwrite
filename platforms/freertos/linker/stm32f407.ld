/* The memory of the STM32F407 as Renode's STM32F4 platform maps it: the image in sectors 0 to 5 of
 * the flash, the first 256 KiB from 0x08000000, and the data and the stack in the 128 KiB of SRAM1
 * and SRAM2 from 0x20000000. The flash sectors from 6 on hold the store. */

ENTRY(reset_handler)

MEMORY
{
    FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 256K
    RAM (rwx)  : ORIGIN = 0x20000000, LENGTH = 128K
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
