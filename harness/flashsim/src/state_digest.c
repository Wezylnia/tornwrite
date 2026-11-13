#include <stdbool.h>
#include <stdint.h>

#include <flashsim/flashsim.h>

#include "flashsim_internal.h"

#define FSIM_FNV1A_64_OFFSET_BASIS UINT64_C(0xCBF29CE484222325)
#define FSIM_FNV1A_64_PRIME        UINT64_C(0x100000001B3)
#define FSIM_BYTE_MASK             0xFFU
#define FSIM_COUNT_BYTES           4U

static uint64_t fsim_digest_bytes(uint64_t digest, const uint8_t *bytes, size_t length_bytes)
{
    for (size_t index = 0U; index < length_bytes; ++index) {
        digest ^= (uint64_t)bytes[index];
        digest *= FSIM_FNV1A_64_PRIME;
    }
    return digest;
}

/* Adds the four bytes of `count`, least significant first. */
static uint64_t fsim_digest_count(uint64_t digest, uint32_t count)
{
    uint8_t count_bytes[FSIM_COUNT_BYTES] = {0U};
    for (size_t index = 0U; index < FSIM_COUNT_BYTES; ++index) {
        count_bytes[index] = (uint8_t)((count >> (index * FSIM_BITS_PER_BYTE)) & FSIM_BYTE_MASK);
    }
    return fsim_digest_bytes(digest, count_bytes, FSIM_COUNT_BYTES);
}

enum fsim_status fsim_device_get_state_digest(const struct fsim_device *device,
                                              uint64_t *digest_out)
{
    if (device == NULL || digest_out == NULL) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    uint64_t digest = FSIM_FNV1A_64_OFFSET_BASIS;
    digest = fsim_digest_bytes(digest, device->storage, device->size_bytes);
    digest = fsim_digest_bytes(digest, device->unstable_masks, device->size_bytes);
    digest = fsim_digest_bytes(digest, device->deferred_masks, device->size_bytes);
    digest = fsim_digest_bytes(digest, device->last_read_values, device->size_bytes);
    digest = fsim_digest_bytes(digest, device->weak_sectors, device->geometry.sector_count);

    digest = fsim_digest_count(digest, device->value_change_count);
    if (device->mixed_byte_count != 0U) {
        digest = fsim_digest_count(digest, device->mixed_byte_count);
    }
    if (device->resolve_erases_at_first_access) {
        digest = fsim_digest_bytes(digest, device->erase_bases, device->size_bytes);
        digest = fsim_digest_count(digest, device->erase_deviation_count);
    }
    if (device->hold_reads_until_released) {
        digest = fsim_digest_bytes(digest, device->read_holds, device->size_bytes);
    }

    const uint8_t interrupted_byte = device->interrupted ? 1U : 0U;
    digest = fsim_digest_bytes(digest, &interrupted_byte, 1U);
    *digest_out = digest;
    return FSIM_STATUS_OK;
}
