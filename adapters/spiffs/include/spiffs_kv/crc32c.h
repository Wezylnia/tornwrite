#ifndef SPIFFS_KV_CRC32C_H
#define SPIFFS_KV_CRC32C_H

#include <stddef.h>
#include <stdint.h>

/* CRC32C (Castagnoli, reflected polynomial 0x82F63B78). A running value starts at the initial
 * value, takes any number of byte runs through spiffs_kv_crc32c_update, and is completed by
 * spiffs_kv_crc32c_finish. */
#define SPIFFS_KV_CRC32C_INITIAL UINT32_C(0xFFFFFFFF)

uint32_t spiffs_kv_crc32c_update(uint32_t running, const uint8_t *bytes, size_t length_bytes);
uint32_t spiffs_kv_crc32c_finish(uint32_t running);

#endif
