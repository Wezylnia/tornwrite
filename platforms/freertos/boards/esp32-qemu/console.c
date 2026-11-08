#include <stdint.h>

#include "board.h"
#include "esp32_board.h"
#include "esp_rom_sys.h"

/* The console of the ESP32 board: the ROM printing function, whose output QEMU shows on the host.
 * The board has no semihosting. A run ends with a system reset, which the emulator reports as the
 * end of the run when it is started with -no-reboot; the result of the run is the line that the
 * program printed before the reset. */

/* The control register of the reset of the RTC block, and the bit that resets the whole system. The
 * addresses are those of the ESP32 technical reference, RTC_CNTL_OPTIONS0_REG and
 * RTC_CNTL_SW_SYS_RST. */
#define RTC_CNTL_OPTIONS0_REG_ADDRESS 0x3FF48000U
#define RTC_CNTL_SW_SYS_RST_BIT       31U

void console_init(void)
{
    /* The ROM console is ready at reset, so nothing is set up. */
}

void console_put_string(const char *text)
{
    (void)esp_rom_printf("%s", text);
}

/* Resets the whole system, which ends the run. The program does not continue after the write. */
void board_system_reset(void)
{
    volatile uint32_t *options0 = (volatile uint32_t *)RTC_CNTL_OPTIONS0_REG_ADDRESS;

    *options0 |= (uint32_t)(1U << RTC_CNTL_SW_SYS_RST_BIT);
    for (;;) {
    }
}

void semihosting_exit(uint32_t status)
{
    (void)status;
    board_system_reset();
}
