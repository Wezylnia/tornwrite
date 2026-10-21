#ifndef FLASHKV_SRC_CODEC_H
#define FLASHKV_SRC_CODEC_H

#include <stddef.h>
#include <stdint.h>

/* Little-endian encoding of the engine's integer fields. Every field is written and read through
 * these functions, so the layout does not depend on the host byte order. */

#define FKV_BITS_PER_BYTE 8U
/* The low byte of an integer. */
#define FKV_LOW_BYTE_MASK 0xFFU
#define FKV_U32_BYTES     4U

void fkv_store_u16(uint8_t *bytes, uint16_t value);
void fkv_store_u32(uint8_t *bytes, uint32_t value);
uint16_t fkv_load_u16(const uint8_t *bytes);
uint32_t fkv_load_u32(const uint8_t *bytes);

/* Copies length_bytes bytes from source to destination. The two ranges must not overlap. */
void fkv_copy_bytes(uint8_t *destination, const uint8_t *source, size_t length_bytes);

/* Sets length_bytes bytes at destination to value. */
void fkv_fill_bytes(uint8_t *destination, uint8_t value, size_t length_bytes);

#endif
