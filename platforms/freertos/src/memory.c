#include <stddef.h>
#include <stdint.h>

/* The memory and string functions of the C library. The image is linked without the C library, so
 * the engine and FreeRTOS get them from here. The loops below must not be turned back into calls of
 * these functions: the build compiles this file with -fno-tree-loop-distribute-patterns and
 * -fno-builtin.
 */

void *memcpy(void *destination, const void *source, size_t length)
{
    uint8_t *target = destination;
    const uint8_t *origin = source;

    for (size_t index = 0U; index < length; ++index) {
        target[index] = origin[index];
    }
    return destination;
}

void *memmove(void *destination, const void *source, size_t length)
{
    uint8_t *target = destination;
    const uint8_t *origin = source;

    if (target < origin) {
        for (size_t index = 0U; index < length; ++index) {
            target[index] = origin[index];
        }
    } else {
        for (size_t index = length; index > 0U; --index) {
            target[index - 1U] = origin[index - 1U];
        }
    }
    return destination;
}

void *memset(void *destination, int value, size_t length)
{
    uint8_t *target = destination;

    for (size_t index = 0U; index < length; ++index) {
        target[index] = (uint8_t)value;
    }
    return destination;
}

int memcmp(const void *left, const void *right, size_t length)
{
    const uint8_t *first = left;
    const uint8_t *second = right;

    for (size_t index = 0U; index < length; ++index) {
        if (first[index] != second[index]) {
            return (int)first[index] - (int)second[index];
        }
    }
    return 0;
}

size_t strlen(const char *text)
{
    size_t length = 0U;

    while (text[length] != '\0') {
        ++length;
    }
    return length;
}
