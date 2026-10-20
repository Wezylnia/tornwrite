#include <spiffs_kv/crc32c.h>

#define SPIFFS_KV_CRC32C_POLYNOMIAL_REFLECTED UINT32_C(0x82F63B78)

uint32_t spiffs_kv_crc32c_update(uint32_t running, const uint8_t *bytes, size_t length_bytes)
{
    uint32_t crc = running;
    for (size_t index = 0U; index < length_bytes; ++index) {
        crc ^= bytes[index];
        for (unsigned int bit = 0U; bit < 8U; ++bit) {
            const uint32_t mask = UINT32_C(0) - (crc & UINT32_C(1));
            crc = (crc >> 1U) ^ (SPIFFS_KV_CRC32C_POLYNOMIAL_REFLECTED & mask);
        }
    }
    return crc;
}

uint32_t spiffs_kv_crc32c_finish(uint32_t running)
{
    return running ^ UINT32_C(0xFFFFFFFF);
}
