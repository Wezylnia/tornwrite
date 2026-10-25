#ifndef FREERTOS_BOARD_H
#define FREERTOS_BOARD_H

#include <stdint.h>

#include <flashkv/flash_port.h>

/* The console of the board: the UART that QEMU shows on its standard output. */
void console_init(void);
void console_put_string(const char *text);
void console_put_unsigned(uint32_t value);

/* Ends the run with the status: 0 when the program passed, another value when it failed. */
void semihosting_exit(uint32_t status);

/* The RAM flash of the board: five sectors of 4096 bytes, programmed one byte at a time, which the
 * store uses as its flash. */
struct fkv_flash_port ram_nor_port(void);
void ram_nor_erase_all(void);

/* The task that formats the store, writes it, closes it, opens it again and checks every value. Its
 * stack is in words, and it runs at the given priority. */
#define STORE_TASK_STACK_WORDS 2048U
#define STORE_TASK_PRIORITY    2U
void store_task(void *parameters);

int main(void);

#endif /* FREERTOS_BOARD_H */
