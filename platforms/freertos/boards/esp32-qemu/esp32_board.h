#ifndef FREERTOS_BOARD_ESP32_BOARD_H
#define FREERTOS_BOARD_ESP32_BOARD_H

/* The functions of the ESP32 board that its other sources call. */

/* Resets the whole system, which ends the run of the board. The call does not return. It is defined
 * in console.c. */
void board_system_reset(void);

#endif /* FREERTOS_BOARD_ESP32_BOARD_H */
