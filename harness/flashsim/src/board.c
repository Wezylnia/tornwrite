#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashsim/board.h>
#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

/* The Winbond W25Q32JV: 4 KiB sectors, 256-byte program pages, at least 100,000 erases per sector,
 * a program page in 3 ms at most (11,719 ns per byte), a sector erase in 400 ms at most, and a read
 * of one byte as 8 clocks at 50 MHz (160 ns). 4 MiB is 1024 sectors. */
#define FSIM_ESP32_SECTOR_BYTES        4096U
#define FSIM_ESP32_SECTOR_COUNT        1024U
#define FSIM_ESP32_PROGRAM_PAGE_BYTES  256U
#define FSIM_ESP32_ENDURANCE_ERASES    100000U
#define FSIM_ESP32_READ_NS_PER_BYTE    160U
#define FSIM_ESP32_PROGRAM_NS_PER_BYTE 11719U
#define FSIM_ESP32_ERASE_NS_PER_SECTOR 400000000U

/* The nRF52840: 1 MiB in 256 pages of 4 KiB, words of 4 bytes written in 41 us (10,250 ns per
 * byte), a page erased in 85 ms, 10,000 erases per page, and no read time in the specification. */
#define FSIM_NRF52_SECTOR_BYTES        4096U
#define FSIM_NRF52_SECTOR_COUNT        256U
#define FSIM_NRF52_PROGRAM_UNIT_BYTES  4U
#define FSIM_NRF52_ENDURANCE_ERASES    10000U
#define FSIM_NRF52_READ_NS_PER_BYTE    0U
#define FSIM_NRF52_PROGRAM_NS_PER_BYTE 10250U
#define FSIM_NRF52_ERASE_NS_PER_SECTOR 85000000U

/* The STM32F405/407 main block at 2.7 to 3.6 V, with x32 parallelism: words of 4 bytes that do not
 * cross a 128-bit row, a word written in 100 us at most (25,000 ns per byte), 10,000 erases per
 * sector, and a 128-bit read in 6 cycles at 168 MHz (5 wait states), 2.23 ns per byte rounded up to
 * 3 ns. The region of four 16-Kbyte sectors erases a sector in 500 ms at most, and the region of
 * seven 128-Kbyte sectors in 2 s at most. */
#define FSIM_STM32F407_PROGRAM_UNIT_BYTES       4U
#define FSIM_STM32F407_PROGRAM_PAGE_BYTES       16U
#define FSIM_STM32F407_ENDURANCE_ERASES         10000U
#define FSIM_STM32F407_READ_NS_PER_BYTE         3U
#define FSIM_STM32F407_PROGRAM_NS_PER_BYTE      25000U
#define FSIM_STM32F407_16K_SECTOR_BYTES         16384U
#define FSIM_STM32F407_16K_SECTOR_COUNT         4U
#define FSIM_STM32F407_16K_ERASE_NS_PER_SECTOR  500000000U
#define FSIM_STM32F407_128K_SECTOR_BYTES        131072U
#define FSIM_STM32F407_128K_SECTOR_COUNT        7U
#define FSIM_STM32F407_128K_ERASE_NS_PER_SECTOR 2000000000U

const struct fsim_board fsim_board_esp32_spi_nor = {
    .name = "esp32-spi-nor",
    .geometry = {.sector_size_bytes = FSIM_ESP32_SECTOR_BYTES,
                 .sector_count = FSIM_ESP32_SECTOR_COUNT,
                 .read_unit_bytes = 1U,
                 .program_unit_bytes = 1U},
    .timing = {.read_ns_per_byte = FSIM_ESP32_READ_NS_PER_BYTE,
               .program_ns_per_byte = FSIM_ESP32_PROGRAM_NS_PER_BYTE,
               .erase_ns_per_sector = FSIM_ESP32_ERASE_NS_PER_SECTOR},
    .profile = {.erased_value = FSIM_GENERIC_NOR_ERASED_VALUE,
                .program_bytes = fsim_generic_nor_program,
                .erase_bytes = fsim_generic_nor_erase,
                .context = NULL,
                .program_page_bytes = FSIM_ESP32_PROGRAM_PAGE_BYTES,
                .endurance_erases = FSIM_ESP32_ENDURANCE_ERASES},
};

const struct fsim_board fsim_board_nrf52_flash = {
    .name = "nrf52-flash",
    .geometry = {.sector_size_bytes = FSIM_NRF52_SECTOR_BYTES,
                 .sector_count = FSIM_NRF52_SECTOR_COUNT,
                 .read_unit_bytes = 1U,
                 .program_unit_bytes = FSIM_NRF52_PROGRAM_UNIT_BYTES},
    .timing = {.read_ns_per_byte = FSIM_NRF52_READ_NS_PER_BYTE,
               .program_ns_per_byte = FSIM_NRF52_PROGRAM_NS_PER_BYTE,
               .erase_ns_per_sector = FSIM_NRF52_ERASE_NS_PER_SECTOR},
    .profile = {.erased_value = FSIM_GENERIC_NOR_ERASED_VALUE,
                .program_bytes = fsim_generic_nor_program,
                .erase_bytes = fsim_generic_nor_erase,
                .context = NULL,
                .program_page_bytes = 0U,
                .endurance_erases = FSIM_NRF52_ENDURANCE_ERASES},
};

const struct fsim_board fsim_board_stm32f407_16k_sectors = {
    .name = "stm32f407-16k-sectors",
    .geometry = {.sector_size_bytes = FSIM_STM32F407_16K_SECTOR_BYTES,
                 .sector_count = FSIM_STM32F407_16K_SECTOR_COUNT,
                 .read_unit_bytes = 1U,
                 .program_unit_bytes = FSIM_STM32F407_PROGRAM_UNIT_BYTES},
    .timing = {.read_ns_per_byte = FSIM_STM32F407_READ_NS_PER_BYTE,
               .program_ns_per_byte = FSIM_STM32F407_PROGRAM_NS_PER_BYTE,
               .erase_ns_per_sector = FSIM_STM32F407_16K_ERASE_NS_PER_SECTOR},
    .profile = {.erased_value = FSIM_GENERIC_NOR_ERASED_VALUE,
                .program_bytes = fsim_generic_nor_program,
                .erase_bytes = fsim_generic_nor_erase,
                .context = NULL,
                .program_page_bytes = FSIM_STM32F407_PROGRAM_PAGE_BYTES,
                .endurance_erases = FSIM_STM32F407_ENDURANCE_ERASES},
};

const struct fsim_board fsim_board_stm32f407_128k_sectors = {
    .name = "stm32f407-128k-sectors",
    .geometry = {.sector_size_bytes = FSIM_STM32F407_128K_SECTOR_BYTES,
                 .sector_count = FSIM_STM32F407_128K_SECTOR_COUNT,
                 .read_unit_bytes = 1U,
                 .program_unit_bytes = FSIM_STM32F407_PROGRAM_UNIT_BYTES},
    .timing = {.read_ns_per_byte = FSIM_STM32F407_READ_NS_PER_BYTE,
               .program_ns_per_byte = FSIM_STM32F407_PROGRAM_NS_PER_BYTE,
               .erase_ns_per_sector = FSIM_STM32F407_128K_ERASE_NS_PER_SECTOR},
    .profile = {.erased_value = FSIM_GENERIC_NOR_ERASED_VALUE,
                .program_bytes = fsim_generic_nor_program,
                .erase_bytes = fsim_generic_nor_erase,
                .context = NULL,
                .program_page_bytes = FSIM_STM32F407_PROGRAM_PAGE_BYTES,
                .endurance_erases = FSIM_STM32F407_ENDURANCE_ERASES},
};

const struct fsim_board *fsim_board_find(const char *name)
{
    static const struct fsim_board *const boards[] = {
        &fsim_board_esp32_spi_nor, &fsim_board_nrf52_flash, &fsim_board_stm32f407_16k_sectors,
        &fsim_board_stm32f407_128k_sectors};

    if (name == NULL) {
        return NULL;
    }
    for (size_t index = 0U; index < sizeof(boards) / sizeof(boards[0]); ++index) {
        if (strcmp(boards[index]->name, name) == 0) {
            return boards[index];
        }
    }
    return NULL;
}

enum fsim_status fsim_board_create_device(const struct fsim_board *board,
                                          struct fsim_device **device_out)
{
    if (device_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    *device_out = NULL;
    if (board == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    const enum fsim_status status =
        fsim_device_create(&board->geometry, &board->profile, device_out);
    if (status == FSIM_STATUS_OK) {
        (*device_out)->timing = board->timing;
    }
    return status;
}
