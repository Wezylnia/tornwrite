#include "codec.h"

#include <stddef.h>

void fkv_store_u16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)(value & 0xFFU);
    bytes[1] = (uint8_t)(value >> 8U);
}

void fkv_store_u32(uint8_t *bytes, uint32_t value)
{
    for (size_t index = 0U; index < 4U; ++index) {
        bytes[index] = (uint8_t)(value >> (8U * index));
    }
}

uint16_t fkv_load_u16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | (uint16_t)((uint16_t)bytes[1] << 8U));
}

uint32_t fkv_load_u32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) | ((uint32_t)bytes[2] << 16U) |
           ((uint32_t)bytes[3] << 24U);
}

void fkv_copy_bytes(uint8_t *destination, const uint8_t *source, size_t length_bytes)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        destination[index] = source[index];
    }
}

void fkv_fill_bytes(uint8_t *destination, uint8_t value, size_t length_bytes)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        destination[index] = value;
    }
}
