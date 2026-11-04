/* Memory of the ESP32 FreeRTOS build for the Espressif QEMU fork. The exception vectors sit at the table
 * base that reset.S sets, at the offsets of the ESP32 core configuration (XCHAL_*_VECTOR_VADDR minus
 * XCHAL_VECBASE_RESET_VADDR). The code follows them in instruction RAM, and the data in data RAM. */
ENTRY(_start)

MEMORY
{
  iram (rx) : ORIGIN = 0x40080000, LENGTH = 0x18000
  dram (rw) : ORIGIN = 0x3FFB0000, LENGTH = 0x2B000
}

/* The ROM functions of the ESP32 that the program calls, at the addresses of the ROM symbol tables of
 * ESP-IDF v5.5.6 (components/esp_rom/esp32/ld/esp32.rom.ld and esp32.rom.spiflash_legacy.ld). */
PROVIDE(esp_rom_printf = 0x40007d54);
PROVIDE(esp_rom_spiflash_erase_sector = 0x40062ccc);
PROVIDE(esp_rom_spiflash_write = 0x40062d50);
PROVIDE(esp_rom_spiflash_read = 0x40062ed8);

/* Alignment of the thread-local section, which the port reads with its empty thread-local area. */
PROVIDE(_tls_section_alignment = 4);

/* The heap takes the data RAM between the static data and the reserved stack, which is the last 8 KB. */
linker_heap_end = ORIGIN(dram) + LENGTH(dram) - 0x2000;
__stack_top = ORIGIN(dram) + LENGTH(dram) - 16;

SECTIONS
{
  .WindowVectors.text 0x40080000 : { _window_vectors_start = .; KEEP(*(.WindowVectors.text)) } > iram
  .Level2InterruptVector.text 0x40080180 : { KEEP(*(.Level2InterruptVector.text)) } > iram
  .Level3InterruptVector.text 0x400801C0 : { KEEP(*(.Level3InterruptVector.text)) } > iram
  .Level4InterruptVector.text 0x40080200 : { KEEP(*(.Level4InterruptVector.text)) } > iram
  .Level5InterruptVector.text 0x40080240 : { KEEP(*(.Level5InterruptVector.text)) } > iram
  .Level6InterruptVector.text 0x40080280 : { KEEP(*(.Level6InterruptVector.text)) } > iram
  .NMIExceptionVector.text 0x400802C0 : { KEEP(*(.NMIExceptionVector.text)) } > iram
  .KernelExceptionVector.text 0x40080300 : { KEEP(*(.KernelExceptionVector.text)) } > iram
  .UserExceptionVector.text 0x40080340 : { KEEP(*(.UserExceptionVector.text)) } > iram
  .DoubleExceptionVector.text 0x400803C0 : { KEEP(*(.DoubleExceptionVector.text)) } > iram

  /* The literal pools come before the code of their output section, so that every l32r reaches an
   * earlier literal. */
  .text : { *(.start .start.*) *(.iram1 .iram1.*) *(.literal .literal.*) *(.text .text.*) } > iram

  .rodata : { *(.rodata .rodata.*) } > dram
  .data : { *(.data .data.*) } > dram
  .bss (NOLOAD) : { linker_bss_start = .; *(.bss .bss.*) *(COMMON) linker_bss_end = .; } > dram
  .noinit (NOLOAD) : { *(.noinit .noinit.*) } > dram
  /* The program has no thread-local data. The port reads these empty bounds to size its thread-local area. */
  .tls_empty (NOLOAD) : {
    _thread_local_data_start = .;
    _thread_local_data_end = .;
    _thread_local_bss_start = .;
    _thread_local_bss_end = .;
  } > dram
  .heap_region (NOLOAD) : { . = ALIGN(16); linker_heap_start = .; } > dram

  /DISCARD/ : { *(.eh_frame .comment) }
}
