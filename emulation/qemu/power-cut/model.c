#include "model.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

static const char hex_digits[] = "0123456789abcdef";

void model_clear(struct model *state)
{
    for (size_t key = 0U; key < MODEL_KEY_COUNT; key++) {
        state->present[key] = false;
    }
}

void model_put(struct model *state, uint8_t key, uint8_t round)
{
    size_t index = (size_t)(key - (uint8_t)'a');

    for (size_t byte = 0U; byte < MODEL_VALUE_BYTES; byte++) {
        state->value[index][byte] = (uint8_t)(key + round + byte);
    }
    state->present[index] = true;
}

void model_delete(struct model *state, uint8_t key)
{
    state->present[(size_t)(key - (uint8_t)'a')] = false;
}

size_t model_format(const struct model *state, char *text)
{
    size_t length = 0U;

    for (size_t key = 0U; key < MODEL_KEY_COUNT; key++) {
        if (key > 0U) {
            text[length] = ' ';
            length++;
        }
        text[length] = (char)('a' + key);
        length++;
        text[length] = '=';
        length++;
        if (!state->present[key]) {
            text[length] = '-';
            length++;
            continue;
        }
        for (size_t byte = 0U; byte < MODEL_VALUE_BYTES; byte++) {
            text[length] = hex_digits[state->value[key][byte] >> 4U];
            length++;
            text[length] = hex_digits[state->value[key][byte] & 0x0FU];
            length++;
        }
    }
    return length;
}

size_t model_append_text(char *text, size_t length, const char *source)
{
    for (; *source != '\0'; source++) {
        text[length] = *source;
        length++;
    }
    return length;
}

size_t model_append_decimal(char *text, size_t length, uint32_t value)
{
    char digits[10];
    size_t count = 0U;

    do {
        digits[count] = (char)('0' + (char)(value % 10U));
        count++;
        value /= 10U;
    } while (value != 0U);
    while (count > 0U) {
        count--;
        text[length] = digits[count];
        length++;
    }
    return length;
}
