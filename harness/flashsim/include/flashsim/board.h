#ifndef FLASHSIM_BOARD_H
#define FLASHSIM_BOARD_H

#include <flashsim/flashsim.h>

/* A named flash part: the geometry, the timing and the profile of a device. The profile has the
 * generic NOR bit rules, a program page and an endurance. The values come from the datasheets named
 * in docs/fault-model.md. */
struct fsim_board {
    const char *name;
    struct fsim_geometry geometry;
    struct fsim_timing timing;
    struct fsim_profile profile;
};

/* The external SPI NOR of an ESP32 module, "esp32-spi-nor". */
extern const struct fsim_board fsim_board_esp32_spi_nor;

/* The internal flash of an nRF52840, "nrf52-flash". */
extern const struct fsim_board fsim_board_nrf52_flash;

/* Returns the board named `name`, or NULL when no board has that name or `name` is NULL. The names
 * are compared whole and by case. */
const struct fsim_board *fsim_board_find(const char *name);

/* Creates a device with the geometry and the profile of `board` and sets its timing. Clears
 * `device_out` on failure. The caller owns the returned handle. Returns INVALID_ARGUMENT for NULL
 * inputs, or NO_MEMORY. */
FSIM_WARN_UNUSED_RESULT enum fsim_status fsim_board_create_device(const struct fsim_board *board,
                                                                  struct fsim_device **device_out);

#endif
