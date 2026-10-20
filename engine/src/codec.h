#ifndef FLASHKV_SRC_CODEC_H
#define FLASHKV_SRC_CODEC_H

#include <stdint.h>

/* Little-endian encoding of the engine's integer fields. Every field is written and read through
 * these functions, so the layout does not depend on the host byte order. */

void fkv_store_u16(uint8_t *bytes, uint16_t value);
void fkv_store_u32(uint8_t *bytes, uint32_t value);
uint16_t fkv_load_u16(const uint8_t *bytes);
uint32_t fkv_load_u32(const uint8_t *bytes);

#endif
