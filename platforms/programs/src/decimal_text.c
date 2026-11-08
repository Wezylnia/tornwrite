#include "decimal_text.h"

#include <stddef.h>

#define DECIMAL_BASE 10U

/* Fills text from its end with the digits of value, the least significant digit first. The loop
 * runs once for each digit, and the longest value has ten digits, so the index stays inside the
 * text. */
const char *decimal_text_format(uint32_t value, char text[DECIMAL_TEXT_BYTES])
{
    size_t index = DECIMAL_TEXT_BYTES - 1U;

    text[index] = '\0';
    do {
        index -= 1U;
        text[index] = (char)('0' + (value % DECIMAL_BASE));
        value /= DECIMAL_BASE;
    } while (value != 0U);
    return &text[index];
}
