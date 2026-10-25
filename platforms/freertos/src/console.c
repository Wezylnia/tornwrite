#include <stddef.h>
#include <stdint.h>

#include "board.h"

/* The CMSDK UART0 of the AN385: a data register, a state register whose bit 0 is set while the
 * transmit buffer is full, and a control register whose bit 0 enables the transmitter. */
#define UART0_DATA      (*(volatile uint32_t *)0x40004000U)
#define UART0_STATE     (*(volatile uint32_t *)0x40004004U)
#define UART0_CONTROL   (*(volatile uint32_t *)0x40004008U)
#define UART0_TX_FULL   0x1U
#define UART0_TX_ENABLE 0x1U

static void put_char(char character)
{
    while ((UART0_STATE & UART0_TX_FULL) != 0U) {
    }
    UART0_DATA = (uint32_t)(uint8_t)character;
}

void console_init(void)
{
    UART0_CONTROL = UART0_TX_ENABLE;
}

void console_put_string(const char *text)
{
    for (size_t index = 0U; text[index] != '\0'; ++index) {
        put_char(text[index]);
    }
}

void console_put_unsigned(uint32_t value)
{
    char digits[10];
    size_t count = 0U;

    do {
        digits[count] = (char)('0' + (char)(value % 10U));
        ++count;
        value /= 10U;
    } while (value != 0U);
    while (count > 0U) {
        --count;
        put_char(digits[count]);
    }
}
