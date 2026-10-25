/* CBMC properties of the little-endian field codec of the engine (engine/src/codec.c). The
 * harness draws every input from nondeterministic values and asserts properties that hold for each
 * of them. The fixed byte patterns are the independent reference: the layout written by the
 * little-endian rule, not the code under test. */
#include <stddef.h>
#include <stdint.h>

#include "../cbmc_intrinsics.h"
#include "codec.h"

uint8_t nondet_uint8_t(void);
uint16_t nondet_uint16_t(void);
uint32_t nondet_uint32_t(void);

/* Stores a 16-bit value and reads it back, and checks the bytes: the low byte comes first. */
void codec_properties_u16(void)
{
    uint8_t bytes[2];
    const uint16_t value = nondet_uint16_t();

    fkv_store_u16(bytes, value);
    __CPROVER_assert(bytes[0] == (uint8_t)(value & 0xFFU), "u16 low byte first");
    __CPROVER_assert(bytes[1] == (uint8_t)(value >> 8U), "u16 high byte second");
    __CPROVER_assert(fkv_load_u16(bytes) == value, "u16 round trip");
}

/* Stores a 32-bit value and reads it back, and checks the four bytes in little-endian order. */
void codec_properties_u32(void)
{
    uint8_t bytes[4];
    const uint32_t value = nondet_uint32_t();

    fkv_store_u32(bytes, value);
    __CPROVER_assert(bytes[0] == (uint8_t)(value & 0xFFU), "u32 byte 0");
    __CPROVER_assert(bytes[1] == (uint8_t)((value >> 8U) & 0xFFU), "u32 byte 1");
    __CPROVER_assert(bytes[2] == (uint8_t)((value >> 16U) & 0xFFU), "u32 byte 2");
    __CPROVER_assert(bytes[3] == (uint8_t)(value >> 24U), "u32 byte 3");
    __CPROVER_assert(fkv_load_u32(bytes) == value, "u32 round trip");
}

/* Loads any four bytes and checks the value that the little-endian rule gives them. */
void codec_properties_load_u32(void)
{
    uint8_t bytes[4];
    uint32_t expected = 0U;

    for (size_t index = 0U; index < 4U; ++index) {
        bytes[index] = nondet_uint8_t();
    }
    expected = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8U) | ((uint32_t)bytes[2] << 16U) |
               ((uint32_t)bytes[3] << 24U);
    __CPROVER_assert(fkv_load_u32(bytes) == expected, "u32 load of arbitrary bytes");
}

void codec_properties_copy_and_fill(void)
{
    uint8_t source[8];
    uint8_t destination[8];
    const uint8_t fill = nondet_uint8_t();

    for (size_t index = 0U; index < 8U; ++index) {
        source[index] = nondet_uint8_t();
    }
    fkv_copy_bytes(destination, source, sizeof(source));
    for (size_t index = 0U; index < 8U; ++index) {
        __CPROVER_assert(destination[index] == source[index], "copy");
    }
    fkv_fill_bytes(destination, fill, sizeof(destination));
    for (size_t index = 0U; index < 8U; ++index) {
        __CPROVER_assert(destination[index] == fill, "fill");
    }
}
