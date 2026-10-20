#include "crc32c.h"

/* The reflected form of the Castagnoli polynomial. */
#define FKV_CRC32C_REFLECTED_POLYNOMIAL UINT32_C(0x82F63B78)
#define FKV_CRC32C_FINAL_XOR            UINT32_C(0xFFFFFFFF)

uint32_t fkv_crc32c_update(uint32_t running, const uint8_t *bytes, size_t length_bytes)
{
    uint32_t crc = running;
    for (size_t index = 0U; index < length_bytes; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            crc = (crc & 1U) != 0U ? (crc >> 1U) ^ FKV_CRC32C_REFLECTED_POLYNOMIAL : crc >> 1U;
        }
    }
    return crc;
}

uint32_t fkv_crc32c_finish(uint32_t running)
{
    return running ^ FKV_CRC32C_FINAL_XOR;
}
