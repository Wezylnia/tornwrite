#ifndef FLASHKV_SRC_CRC32C_H
#define FLASHKV_SRC_CRC32C_H

#include <stddef.h>
#include <stdint.h>

/* CRC32C (Castagnoli) for the engine's sector headers and records. The running value starts at
 * FKV_CRC32C_INITIAL, takes any number of byte runs through fkv_crc32c_update, and is completed by
 * fkv_crc32c_finish. */
#define FKV_CRC32C_INITIAL UINT32_C(0xFFFFFFFF)

uint32_t fkv_crc32c_update(uint32_t running, const uint8_t *bytes, size_t length_bytes);
uint32_t fkv_crc32c_finish(uint32_t running);

#endif
