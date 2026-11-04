#include <stdint.h>

#include "board.h"
#include "esp_rom_sys.h"

/* The console of the ESP32 board: the ROM printing function, whose output QEMU shows on the host.
 * The board has no semihosting, so a run ends by halting at semihosting_exit. Its result is the
 * line that the program printed before it halted. */

void console_init(void)
{
    /* The ROM console is ready at reset, so nothing is set up. */
}

void console_put_string(const char *text)
{
    (void)esp_rom_printf("%s", text);
}

void semihosting_exit(uint32_t status)
{
    (void)status;
    for (;;) {
    }
}
