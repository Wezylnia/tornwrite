#ifndef FREERTOS_BOARD_H
#define FREERTOS_BOARD_H

#include <stdint.h>

#include <flashkv/flash_port.h>

/* The functions that each board of platforms/freertos/boards/ defines, the board-independent
 * functions of platforms/freertos/src/, and the entry point that each program of
 * platforms/freertos/programs/ defines. */

/* The console of the board: a UART that the emulator shows to the host. */
void console_init(void);
void console_put_string(const char *text);

/* Ends the run with the status: 0 when the program passed, another value when it failed. */
void semihosting_exit(uint32_t status);

/* The flash port of the board, which the store uses as its flash. Its sectors are erased by the
 * program before the store is formatted. */
struct fkv_flash_port board_flash_port(void);

/* Starts the console, the tasks of the program and the scheduler. */
int main(void);

#endif /* FREERTOS_BOARD_H */
