#ifndef FREERTOS_BOARD_H
#define FREERTOS_BOARD_H

#include <stdbool.h>
#include <stdint.h>

#include <flashkv/flash_port.h>
#include <flashkv/lock_port.h>
#include <flashkv/time_port.h>

/* The tick clock of platforms/programs/include/tick_clock.h. The functions here take it by pointer,
 * so a program that holds one includes that header itself. */
struct tick_clock;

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

/* Creates a FreeRTOS mutex and fills lock_out with a lock port that takes and gives it, for
 * fkv_open_shared. The mutex raises the priority of the task that holds it while a task of higher
 * priority waits for it. Returns false, leaving lock_out unchanged, when the FreeRTOS heap has no
 * room for the mutex. */
bool freertos_lock_create(struct fkv_lock_port *lock_out);

/* Starts clock at base_ms on the tick counter of the kernel and fills time_out with a time port
 * that reads it. A second call restarts clock at its new base. clock must outlive the port.
 * Each read through the port changes clock, so the port has one reader, or its reads are made
 * under the store lock. */
void freertos_clock_start(struct tick_clock *clock, uint64_t base_ms,
                          struct fkv_time_port *time_out);

/* Starts the console, the tasks of the program and the scheduler. */
int main(void);

#endif /* FREERTOS_BOARD_H */
