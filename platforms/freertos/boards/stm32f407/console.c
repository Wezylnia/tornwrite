#include <stddef.h>
#include <stdint.h>

#include "board.h"

/* USART2 of the STM32F407 (RM0090): the clock enable bit of USART2 in RCC_APB1ENR; the status
 * register, whose TXE bit is set when the data register takes a byte; the data register; the baud
 * rate register; and control register 1, whose UE and TE bits enable the USART and its transmitter.
 * The divider gives 115200 baud from the 16 MHz clock after reset. The program configures no pins:
 * Renode's USART model passes its bytes to the host without GPIO. */
#define RCC_APB1ENR                (*(volatile uint32_t *)0x40023840U)
#define RCC_APB1ENR_USART2EN       (1U << 17U)
#define USART2_SR                  (*(volatile uint32_t *)0x40004400U)
#define USART2_DR                  (*(volatile uint32_t *)0x40004404U)
#define USART2_BRR                 (*(volatile uint32_t *)0x40004408U)
#define USART2_CR1                 (*(volatile uint32_t *)0x4000440CU)
#define USART_SR_TXE               (1U << 7U)
#define USART_CR1_TE               (1U << 3U)
#define USART_CR1_UE               (1U << 13U)
#define USART_BRR_115200_AT_16_MHZ 0x8BU

static void put_char(char character)
{
    while ((USART2_SR & USART_SR_TXE) == 0U) {
    }
    USART2_DR = (uint32_t)(uint8_t)character;
}

void console_init(void)
{
    RCC_APB1ENR |= RCC_APB1ENR_USART2EN;
    USART2_BRR = USART_BRR_115200_AT_16_MHZ;
    USART2_CR1 = USART_CR1_UE | USART_CR1_TE;
}

void console_put_string(const char *text)
{
    for (size_t index = 0U; text[index] != '\0'; ++index) {
        put_char(text[index]);
    }
}
