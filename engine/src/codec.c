#include "codec.h"

#include <stddef.h>

void fkv_store_u16(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)(value & FKV_LOW_BYTE_MASK);
    bytes[1] = (uint8_t)(value >> FKV_BITS_PER_BYTE);
}

void fkv_store_u32(uint8_t *bytes, uint32_t value)
{
    for (size_t index = 0U; index < FKV_U32_BYTES; ++index) {
        bytes[index] = (uint8_t)(value >> (FKV_BITS_PER_BYTE * index));
    }
}

uint16_t fkv_load_u16(const uint8_t *bytes)
{
    return (uint16_t)((uint16_t)bytes[0] | (uint16_t)((uint16_t)bytes[1] << FKV_BITS_PER_BYTE));
}

uint32_t fkv_load_u32(const uint8_t *bytes)
{
    uint32_t value = 0U;
    for (size_t index = 0U; index < FKV_U32_BYTES; ++index) {
        value |= (uint32_t)((uint32_t)bytes[index] << (FKV_BITS_PER_BYTE * index));
    }
    return value;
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
