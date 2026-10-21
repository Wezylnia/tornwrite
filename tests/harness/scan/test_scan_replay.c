#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include <littlefs_kv/scan_target.h>
#include <scan/replay.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>

static const struct scan_config replay_config = {
    .flash_geometry = {.sector_size_bytes = 4096U,
                       .sector_count = 16U,
                       .read_unit_bytes = 1U,
                       .program_unit_bytes = 1U},
    .workload_seed = UINT64_C(0x20261018),
};

/* LittleFS in 8 sectors of 256 bytes with 16-byte read and program units: its update erases a
 * sector. */
static const struct scan_config erase_config = {
    .flash_geometry = {.sector_size_bytes = 256U,
                       .sector_count = 8U,
                       .read_unit_bytes = 16U,
                       .program_unit_bytes = 16U},
    .workload_seed = UINT64_C(0x20261018),
};

/* The choice sequence of the torn-erase record at cut 105 of the LittleFS scan in that geometry. */
static const uint32_t recorded_torn_erase_choices[] = {
    2U, 0U, 1U, 1U, 2U, 1U, 0U, 2U, 0U, 1U, 2U, 2U, 2U, 1U, 0U, 1U, 0U, 1U, 0U, 2U, 2U, 2U, 2U, 0U,
    2U, 0U, 1U, 0U, 0U, 0U, 1U, 0U, 1U, 2U, 1U, 1U, 1U, 2U, 1U, 2U, 1U, 2U, 2U, 0U, 0U, 1U, 0U, 2U,
    1U, 2U, 2U, 2U, 0U, 0U, 1U, 1U, 1U, 2U, 1U, 0U, 0U, 2U, 1U, 0U, 1U, 0U, 0U, 1U, 2U, 2U, 2U, 1U,
    2U, 2U, 0U, 2U, 1U, 2U, 0U, 1U, 0U, 2U, 2U, 0U, 0U, 0U, 1U, 1U, 2U, 0U, 2U, 1U, 1U, 2U, 0U, 1U,
    2U, 2U, 2U, 2U, 0U, 1U, 2U, 1U, 2U, 2U, 2U, 1U, 2U, 2U, 2U, 2U, 2U, 1U, 2U, 0U, 0U, 1U, 2U, 0U,
    0U, 2U, 1U, 1U, 0U, 0U, 0U, 1U, 0U, 1U, 1U, 0U, 2U, 1U, 1U, 1U, 2U, 2U, 2U, 1U, 1U, 2U, 2U, 0U,
    1U, 0U, 0U, 1U, 1U, 1U, 1U, 1U, 2U, 0U, 0U, 2U, 1U, 0U, 0U, 2U, 1U, 0U, 1U, 0U, 1U, 1U, 1U, 2U,
    0U, 1U, 2U, 1U, 2U, 0U, 2U, 1U, 1U, 2U, 2U, 2U, 1U, 2U, 2U, 0U, 2U, 2U, 0U, 0U, 0U, 2U, 1U, 2U,
    0U, 0U, 2U, 0U, 1U, 1U, 0U, 1U, 2U, 1U, 2U, 1U, 2U, 0U, 2U, 1U, 1U, 0U, 0U, 0U, 0U, 2U, 1U, 2U,
    0U, 2U, 1U, 2U, 0U, 1U, 0U, 1U, 2U, 2U, 1U, 1U, 2U, 0U, 1U, 0U, 1U, 2U, 2U, 2U, 0U, 2U, 0U, 1U,
    2U, 1U, 0U, 0U, 1U, 2U, 0U, 1U, 0U, 0U, 1U, 2U, 0U, 2U, 1U, 1U, 1U, 1U, 0U, 1U, 2U, 2U, 1U, 0U,
    0U, 0U, 0U, 1U, 2U, 1U, 1U, 2U, 1U, 2U, 1U, 1U, 1U, 2U, 0U, 1U, 2U, 2U, 2U, 0U, 0U, 0U, 0U, 0U,
    0U, 1U, 0U, 2U, 0U, 1U, 0U, 1U, 1U, 0U, 1U, 2U, 0U, 2U, 0U, 2U, 2U, 2U, 1U, 2U, 2U, 1U, 2U, 2U,
    2U, 2U, 2U, 1U, 0U, 0U, 0U, 2U, 0U, 0U, 1U, 0U, 2U, 1U, 1U, 1U, 0U, 1U, 1U, 0U, 0U, 2U, 2U, 1U,
    1U, 1U, 2U, 2U, 2U, 0U, 0U, 2U, 2U, 1U, 2U, 2U, 0U, 0U, 0U, 0U, 2U, 1U, 1U, 2U, 0U, 1U, 0U, 0U,
    2U, 2U, 1U, 1U, 2U, 1U, 2U, 1U, 0U, 0U, 1U, 0U, 0U, 1U, 2U, 1U, 0U, 2U, 1U, 1U, 2U, 1U, 1U, 1U,
    2U, 2U, 1U, 0U, 2U, 1U, 2U, 2U, 2U, 0U, 2U, 1U, 2U, 1U, 2U, 1U, 1U, 1U, 0U, 2U, 0U, 0U, 0U, 1U,
    1U, 2U, 0U, 1U, 0U, 0U, 0U, 2U, 2U, 2U, 2U, 2U, 1U, 0U, 2U, 0U, 1U, 1U, 1U, 2U, 2U, 2U, 0U, 1U,
    2U, 2U, 2U, 0U, 1U, 2U, 1U, 1U, 0U, 2U, 2U, 2U, 2U, 0U, 0U, 2U, 1U, 0U, 0U, 0U, 0U, 2U, 1U, 1U,
    0U, 0U, 1U, 0U, 2U, 2U, 1U, 0U, 1U, 1U, 0U, 2U, 0U, 2U, 1U, 1U, 1U, 1U, 0U, 0U, 1U, 0U, 0U, 0U,
    2U, 1U, 1U, 2U, 0U, 1U, 0U, 2U, 2U, 0U, 0U, 0U, 1U, 1U, 1U, 2U, 0U, 2U, 0U, 1U, 1U, 2U, 2U, 1U,
    0U, 2U, 2U, 1U, 2U, 0U, 1U, 1U, 1U, 2U, 2U, 2U, 2U, 2U, 2U, 0U, 1U, 2U, 2U, 2U, 2U, 1U, 1U, 2U,
    0U, 1U, 1U, 0U, 2U, 1U, 2U, 0U, 1U, 0U, 2U, 2U, 0U, 2U, 1U, 2U, 0U, 1U, 2U, 1U, 1U, 1U, 1U, 2U,
    1U, 2U, 2U, 2U, 1U, 0U, 2U, 2U, 2U, 2U, 1U, 2U, 2U, 1U, 2U, 2U, 1U, 2U, 1U, 1U, 2U, 0U, 1U, 1U,
    2U, 2U, 0U, 0U, 0U, 2U, 1U, 2U, 2U, 0U, 2U, 2U, 1U, 2U, 0U, 2U, 1U, 0U, 0U, 2U, 1U, 0U, 1U, 0U,
    0U, 1U, 2U, 2U, 1U, 1U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 2U, 0U, 0U, 2U, 0U, 1U, 1U, 0U, 2U, 2U, 2U,
    1U, 0U, 2U, 1U, 2U, 1U, 1U, 2U, 2U, 1U, 1U, 1U, 1U, 0U, 2U, 1U, 1U, 0U, 1U, 0U, 2U, 2U, 0U, 1U,
    1U, 0U, 2U, 0U, 2U, 1U, 1U, 1U, 0U, 1U, 1U, 0U, 2U, 2U, 1U, 0U, 2U, 0U, 1U, 1U, 2U, 2U, 0U, 2U,
    0U, 0U, 2U, 0U, 1U, 0U, 0U, 1U, 0U, 0U, 1U, 0U, 1U, 2U, 0U, 2U, 0U, 0U, 2U, 1U, 2U, 0U, 0U, 2U,
    0U, 1U, 1U, 1U, 1U, 0U, 1U, 0U, 2U, 1U, 2U, 2U, 1U, 2U, 1U, 2U, 2U, 2U, 1U, 0U, 1U, 0U, 0U, 0U,
    1U, 2U, 0U, 0U, 0U, 0U, 2U, 1U, 1U, 1U, 1U, 0U, 2U, 0U, 2U, 2U, 1U, 2U, 2U, 1U, 2U, 2U, 0U, 2U,
    2U, 2U, 0U, 0U, 1U, 2U, 2U, 2U, 2U, 1U, 2U, 0U, 0U, 2U, 1U, 2U, 2U, 1U, 2U, 0U, 0U, 1U, 0U, 1U,
    0U, 2U, 1U, 0U, 1U, 2U, 0U, 0U, 1U, 2U, 2U, 0U, 2U, 2U, 1U, 2U, 2U, 0U, 1U, 1U, 2U, 0U, 2U, 1U,
    2U, 0U, 1U, 0U, 0U, 1U, 2U, 2U, 0U, 2U, 1U, 2U, 2U, 2U, 1U, 2U, 2U, 0U, 0U, 1U, 1U, 1U, 0U, 0U,
    2U, 0U, 2U, 2U, 2U, 2U, 1U, 0U, 1U, 1U, 1U, 2U, 1U, 0U, 0U, 1U, 2U, 2U, 0U, 2U, 1U, 0U, 0U, 2U,
    1U, 1U, 0U, 2U, 0U, 1U, 2U, 1U, 2U, 2U, 1U, 1U, 2U, 2U, 2U, 0U, 1U, 2U, 2U, 2U, 2U, 2U, 1U, 2U,
    0U, 1U, 2U, 1U, 2U, 1U, 0U, 0U, 1U, 2U, 1U, 2U, 1U, 1U, 0U, 2U, 2U, 0U, 1U, 1U, 2U, 2U, 1U, 1U,
    1U, 0U, 2U, 1U, 1U, 0U, 1U, 0U, 0U, 2U, 2U, 0U, 2U, 1U, 1U, 1U, 0U, 1U, 0U, 0U, 0U, 1U, 0U, 1U,
    0U, 2U, 2U, 0U, 0U, 2U, 2U, 0U, 1U, 1U, 0U, 1U, 1U, 2U, 1U, 0U, 2U, 0U, 1U, 1U, 0U, 2U, 0U, 1U,
    2U, 1U, 0U, 0U, 1U, 2U, 0U, 0U, 1U, 1U, 0U, 0U, 1U, 1U, 1U, 1U, 2U, 2U, 1U, 2U, 0U, 2U, 1U, 2U,
    2U, 2U, 0U, 0U, 1U, 1U, 0U, 1U, 2U, 1U, 2U, 1U, 1U, 1U, 1U, 1U, 2U, 1U, 1U, 0U, 2U, 0U, 0U, 0U,
    2U, 1U, 2U, 0U, 0U, 1U, 2U, 2U, 2U, 2U, 1U, 2U, 1U, 1U, 1U, 0U, 1U, 2U, 1U, 1U, 2U, 1U, 1U, 0U,
    0U, 1U, 1U, 0U, 2U, 0U, 1U, 2U, 1U, 1U, 0U, 2U, 2U, 0U, 2U, 0U, 0U, 0U, 0U, 0U, 0U, 2U, 0U, 1U,
    2U, 0U, 1U, 1U, 1U, 1U, 0U, 0U, 1U, 2U, 1U, 2U, 2U, 0U, 0U, 0U, 1U, 2U, 2U, 0U, 2U, 0U, 2U, 0U,
    1U, 1U, 2U, 0U, 0U, 1U, 0U, 0U, 1U, 1U, 1U, 0U, 2U, 0U, 1U, 1U, 0U, 1U, 2U, 0U, 0U, 2U, 0U, 0U,
    0U, 2U, 0U, 2U, 1U, 2U, 1U, 0U, 2U, 2U, 0U, 0U, 0U, 0U, 2U, 2U, 2U, 0U, 0U, 0U, 0U, 0U, 1U, 0U,
    1U, 0U, 1U, 2U, 0U, 1U, 1U, 0U, 0U, 1U, 0U, 2U, 0U, 0U, 0U, 0U, 1U, 2U, 1U, 2U, 0U, 2U, 0U, 2U,
    0U, 0U, 2U, 2U, 2U, 0U, 1U, 2U, 0U, 2U, 2U, 2U, 1U, 0U, 1U, 0U, 2U, 0U, 2U, 0U, 2U, 2U, 2U, 0U,
    2U, 1U, 0U, 0U, 1U, 0U, 0U, 1U, 2U, 2U, 2U, 1U, 0U, 2U, 2U, 1U, 0U, 2U, 0U, 2U, 0U, 0U, 0U, 0U,
    1U, 0U, 1U, 1U, 2U, 2U, 2U, 1U, 2U, 2U, 1U, 2U, 1U, 0U, 0U, 1U, 1U, 0U, 0U, 1U, 2U, 0U, 2U, 2U,
    2U, 0U, 0U, 0U, 2U, 1U, 1U, 2U, 2U, 2U, 2U, 1U, 0U, 1U, 0U, 2U, 0U, 2U, 2U, 0U, 0U, 0U, 2U, 1U,
    2U, 0U, 2U, 0U, 0U, 1U, 0U, 1U, 0U, 0U, 0U, 0U, 1U, 2U, 0U, 1U, 0U, 0U, 1U, 0U, 0U, 0U, 1U, 2U,
    0U, 0U, 1U, 1U, 1U, 1U, 1U, 1U, 2U, 2U, 1U, 2U, 2U, 0U, 1U, 0U, 0U, 0U, 2U, 0U, 1U, 2U, 0U, 0U,
    1U, 2U, 0U, 0U, 2U, 2U, 1U, 2U, 0U, 2U, 0U, 2U, 0U, 1U, 2U, 1U, 2U, 1U, 0U, 0U, 0U, 2U, 2U, 2U,
    1U, 0U, 2U, 1U, 0U, 1U, 0U, 2U, 1U, 2U, 2U, 0U, 1U, 2U, 2U, 1U, 0U, 2U, 1U, 0U, 1U, 0U, 0U, 1U,
    1U, 2U, 0U, 2U, 2U, 2U, 1U, 2U, 2U, 0U, 0U, 1U, 0U, 1U, 2U, 1U, 2U, 2U, 2U, 0U, 0U, 0U, 0U, 0U,
    0U, 1U, 0U, 1U, 2U, 1U, 1U, 0U, 0U, 1U, 1U, 2U, 2U, 2U, 0U, 1U, 1U, 0U, 2U, 2U, 2U, 1U, 2U, 1U,
    0U, 0U, 2U, 1U, 0U, 2U, 2U, 1U, 0U, 2U, 0U, 1U, 2U, 1U, 2U, 1U, 2U, 2U, 1U, 1U, 2U, 1U, 2U, 1U,
    0U, 0U, 2U, 0U, 2U, 0U, 1U, 0U, 1U, 2U, 0U, 1U, 2U, 2U, 0U, 1U, 1U, 2U, 1U, 0U, 1U, 0U, 0U, 0U,
    2U, 2U, 0U, 2U, 1U, 1U, 1U, 0U, 2U, 2U, 1U, 2U, 2U, 0U, 1U, 2U, 0U, 0U, 1U, 2U, 0U, 0U, 2U, 0U,
    2U, 2U, 1U, 1U, 1U, 0U, 0U, 0U, 1U, 1U, 1U, 2U, 2U, 2U, 0U, 0U, 0U, 1U, 1U, 1U, 0U, 1U, 1U, 1U,
    2U, 2U, 2U, 0U, 1U, 2U, 2U, 1U, 0U, 1U, 0U, 1U, 1U, 2U, 1U, 0U, 0U, 1U, 0U, 2U, 1U, 2U, 2U, 0U,
    0U, 2U, 2U, 1U, 0U, 2U, 1U, 1U, 0U, 1U, 0U, 2U, 2U, 0U, 2U, 0U, 1U, 1U, 1U, 1U, 2U, 2U, 1U, 1U,
    1U, 2U, 0U, 2U, 2U, 1U, 1U, 0U, 0U, 2U, 0U, 1U, 2U, 1U, 0U, 0U, 1U, 1U, 2U, 0U, 2U, 1U, 2U, 0U,
    0U, 2U, 1U, 0U, 0U, 1U, 1U, 2U, 2U, 0U, 1U, 1U, 0U, 1U, 2U, 0U, 2U, 2U, 1U, 2U, 0U, 1U, 0U, 1U,
    1U, 1U, 2U, 2U, 1U, 2U, 1U, 0U, 1U, 0U, 2U, 1U, 2U, 2U, 1U, 2U, 2U, 0U, 0U, 2U, 0U, 0U, 0U, 1U,
    2U, 2U, 2U, 2U, 2U, 2U, 1U, 1U, 0U, 1U, 0U, 1U, 1U, 1U, 1U, 0U, 1U, 1U, 1U, 2U, 2U, 2U, 0U, 2U,
    0U, 1U, 2U, 0U, 0U, 2U, 2U, 0U, 0U, 0U, 2U, 0U, 2U, 0U, 0U, 0U, 2U, 2U, 0U, 1U, 0U, 2U, 2U, 2U,
    0U, 0U, 1U, 1U, 0U, 1U, 0U, 0U, 2U, 1U, 1U, 1U, 2U, 2U, 2U, 1U, 2U, 2U, 1U, 2U, 1U, 1U, 1U, 1U,
    0U, 1U, 0U, 2U, 1U, 2U, 0U, 0U, 0U, 0U, 2U, 0U, 0U, 1U, 2U, 2U, 2U, 1U, 0U, 0U, 1U, 0U, 2U, 1U,
    1U, 1U, 0U, 0U, 1U, 2U, 1U, 1U, 0U, 1U, 0U, 1U, 1U, 2U, 2U, 2U, 1U, 1U, 2U, 0U, 1U, 0U, 1U, 2U,
    1U, 1U, 0U, 1U, 0U, 1U, 1U, 2U, 2U, 1U, 0U, 2U, 2U, 1U, 1U, 0U, 2U, 0U, 0U, 0U, 0U, 2U, 2U, 2U,
    0U, 2U, 0U, 0U, 0U, 0U, 2U, 1U, 0U, 0U, 0U, 2U, 2U, 2U, 2U, 1U, 2U, 2U, 0U, 2U, 0U, 1U, 0U, 1U,
    1U, 1U, 1U, 1U, 2U, 0U, 0U, 2U, 2U, 2U, 0U, 2U, 2U, 1U, 1U, 0U, 2U, 2U, 0U, 1U, 1U, 0U, 1U, 1U,
    2U, 1U, 0U, 1U, 2U, 1U, 0U, 0U, 2U, 2U, 1U, 0U, 0U, 0U, 1U, 2U, 1U, 2U, 0U, 1U, 1U, 0U, 2U, 0U,
    1U, 2U, 0U, 0U, 1U, 2U, 1U, 1U, 0U, 0U, 0U, 1U, 0U, 0U, 0U, 0U, 1U, 2U, 0U, 2U, 2U, 1U, 1U, 1U,
    0U, 0U, 1U, 1U, 2U, 1U, 1U, 1U, 2U, 1U, 0U, 1U, 0U, 0U, 1U, 1U, 0U, 2U, 1U, 1U, 0U, 2U, 1U, 2U,
    0U, 0U, 0U, 2U, 1U, 2U, 2U, 1U, 0U, 0U, 2U, 0U, 2U, 1U, 0U, 2U, 2U, 0U, 1U, 0U, 0U, 1U, 0U, 2U,
    0U, 2U, 2U, 1U, 0U, 2U, 2U, 2U, 2U, 2U, 0U, 2U, 1U, 2U, 0U, 1U, 2U, 2U, 1U, 0U, 2U, 0U, 0U, 0U,
    2U, 1U, 1U, 1U, 0U, 1U, 2U, 1U, 2U, 2U, 1U, 1U, 1U, 0U, 2U, 2U, 1U, 1U, 2U, 2U, 1U, 2U, 1U, 0U,
    1U, 0U, 2U, 1U, 0U, 0U, 0U, 1U, 0U, 1U, 1U, 1U, 2U, 0U, 0U, 2U, 1U, 1U, 2U, 0U, 0U, 2U, 2U, 0U,
    0U, 0U, 1U, 0U, 2U, 2U, 0U, 2U, 1U, 1U, 2U, 1U, 1U, 1U, 2U, 2U, 0U, 1U, 0U, 2U, 0U, 1U, 0U, 2U,
    1U, 1U, 2U, 1U, 1U, 2U, 1U, 0U, 2U, 1U, 2U, 1U, 0U, 1U, 0U, 0U, 1U, 2U, 2U, 0U, 2U, 1U, 0U, 2U,
    0U, 1U, 1U, 0U, 2U, 0U, 0U, 0U, 0U, 2U, 1U, 2U, 0U, 2U, 0U, 2U, 0U, 1U, 1U, 0U, 0U, 2U, 2U, 2U,
    2U, 1U, 0U, 0U, 2U, 0U, 2U, 2U, 2U, 0U, 2U, 2U, 1U, 0U, 2U, 1U, 1U, 0U, 1U, 1U, 2U, 1U, 1U, 2U,
    1U, 2U, 1U, 2U, 1U, 1U, 1U, 2U, 1U, 1U, 0U, 1U, 1U, 1U, 0U, 0U, 0U, 1U, 0U, 1U, 0U, 1U, 0U, 1U,
    0U, 0U, 0U, 0U, 1U, 1U, 0U, 1U, 1U, 0U, 1U, 1U, 1U, 1U, 0U, 0U, 0U, 0U, 1U, 0U, 0U, 1U, 1U, 0U,
    1U, 1U, 1U, 1U, 0U, 1U, 1U, 0U, 1U, 1U, 1U, 1U, 1U, 0U, 0U, 1U, 0U, 1U, 1U, 1U, 0U, 0U, 0U, 1U,
    0U, 1U, 0U, 0U, 1U, 0U, 0U, 1U, 1U, 1U, 0U, 0U, 0U, 0U, 1U, 1U, 1U, 0U, 1U, 0U, 1U, 1U, 1U, 0U,
    1U, 1U, 1U, 1U, 0U, 1U, 0U, 0U, 0U, 0U, 0U, 0U,
};

/* The weak-sector record of the LittleFS scan for seed 0x20261018 in 16x4096-prog1 holds this many
 * choices, all 1. */
#define RECORDED_WEAK_SECTOR_CHOICE_COUNT 525025U

void setUp(void)
{
}

void tearDown(void)
{
}

/* The scan record for LittleFS at cut 30 with choice sequence [1] is a clean cut whose recovered
 * state matches a complete update. Replaying it yields the same outcome. */
static void test_replayed_clean_cut_reproduces_the_recorded_outcome(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 30U, choices, 1U, &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

/* A clean cut draws its phase when it is armed. An empty sequence is one value short, so arming
 * fails as a device error and the sequence is reported as exhausted. */
static void test_replay_reports_a_sequence_that_runs_out(void)
{
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_DEVICE_ERROR,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 30U, NULL, 0U, &result));
    TEST_ASSERT_TRUE(result.choices_exhausted);
}

static void test_replay_refuses_invalid_arguments(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 0U, choices, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_INVALID, 30U, choices, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_CLEAN_CUT, 30U, NULL, 1U, &result));
}

/* The torn-erase record at cut 105 replays to its recorded outcome: the recovered state matches a
 * complete update. */
static void test_replayed_torn_erase_reproduces_the_recorded_outcome(void)
{
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_replay_case(littlefs_scan_target(), &erase_config,
                                           SCAN_FAULT_TORN_ERASE, 105U, recorded_torn_erase_choices,
                                           sizeof(recorded_torn_erase_choices) /
                                               sizeof(recorded_torn_erase_choices[0]),
                                           &result));
    TEST_ASSERT_TRUE(result.cut_triggered);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("recovered state matches a complete update state", result.details);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

/* The weak-sector record's update starts at operation 49 and commits. The case has no cut, and it
 * replays only at the index where its update starts. */
static void test_replayed_weak_sector_case_reproduces_the_recorded_outcome(void)
{
    uint32_t *choices = malloc(RECORDED_WEAK_SECTOR_CHOICE_COUNT * sizeof(*choices));
    struct scan_replay_result result = {0};

    TEST_ASSERT_NOT_NULL(choices);
    for (size_t index = 0U; index < RECORDED_WEAK_SECTOR_CHOICE_COUNT; ++index) {
        choices[index] = 1U;
    }
    const enum scan_status status =
        scan_replay_case(littlefs_scan_target(), &replay_config, SCAN_FAULT_WEAK_SECTOR, 49U,
                         choices, RECORDED_WEAK_SECTOR_CHOICE_COUNT, &result);
    struct scan_replay_result other_index_result = {0};
    const enum scan_status other_index_status =
        scan_replay_case(littlefs_scan_target(), &replay_config, SCAN_FAULT_WEAK_SECTOR, 50U,
                         choices, RECORDED_WEAK_SECTOR_CHOICE_COUNT, &other_index_result);
    free(choices);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, other_index_status);
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_FALSE(result.cut_triggered);
    TEST_ASSERT_NULL(result.violation_rule);
    TEST_ASSERT_EQUAL_STRING("update committed with weak-sector choices", result.details);
    TEST_ASSERT_FALSE(result.choices_exhausted);
}

/* A torn erase replays only at an index whose operation in the update is an erase; the LittleFS
 * update in 16x4096-prog1 erases nothing. */
static void test_replay_refuses_an_index_of_another_operation(void)
{
    static const uint32_t choices[] = {1U};
    struct scan_replay_result result = {0};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &replay_config,
                                           SCAN_FAULT_TORN_ERASE, 30U, choices, 1U, &result));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT,
                          scan_replay_case(littlefs_scan_target(), &erase_config,
                                           SCAN_FAULT_TORN_ERASE, 104U, choices, 1U, &result));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_replayed_clean_cut_reproduces_the_recorded_outcome);
    RUN_TEST(test_replay_reports_a_sequence_that_runs_out);
    RUN_TEST(test_replay_refuses_invalid_arguments);
    RUN_TEST(test_replayed_torn_erase_reproduces_the_recorded_outcome);
    RUN_TEST(test_replayed_weak_sector_case_reproduces_the_recorded_outcome);
    RUN_TEST(test_replay_refuses_an_index_of_another_operation);
    return UNITY_END();
}
