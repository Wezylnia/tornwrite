/* CBMC properties of the CRC32C of the engine (engine/src/crc32c.c). The known check value of the
 * Castagnoli CRC, of the nine ASCII digits "123456789", is an independent reference: it is the
 * value that the standard publishes for the CRC-32C algorithm, not one the code produces. The
 * streaming property does not depend on how the code runs its loops: a message split into two parts
 * gives the same checksum as the whole message. */
#include <stddef.h>
#include <stdint.h>

#include "../cbmc_intrinsics.h"
#include "crc32c.h"

uint8_t nondet_uint8_t(void);
size_t nondet_size_t(void);

/* The check value of "123456789", from the CRC-32C definition. */
#define CRC32C_CHECK_VALUE  0xE3069283U
#define CHECK_MESSAGE_BYTES 9U

void crc32c_properties_check_value(void)
{
    static const uint8_t message[CHECK_MESSAGE_BYTES] = {'1', '2', '3', '4', '5',
                                                         '6', '7', '8', '9'};
    const uint32_t running = fkv_crc32c_update(0xFFFFFFFFU, message, CHECK_MESSAGE_BYTES);

    __CPROVER_assert(fkv_crc32c_finish(running) == CRC32C_CHECK_VALUE, "CRC-32C check value");
}

/* The checksum of the empty message is the initial value finished: no byte changes it. */
void crc32c_properties_empty_message(void)
{
    uint8_t unused[1];
    const uint32_t running = fkv_crc32c_update(0xFFFFFFFFU, unused, 0U);

    __CPROVER_assert(running == 0xFFFFFFFFU, "empty message keeps the initial value");
}

/* A message of up to four bytes: the checksum of its two parts, updated one after the other, is the
 * checksum of the whole. */
void crc32c_properties_streaming(void)
{
    uint8_t message[4];
    const size_t length = nondet_size_t();
    const size_t split = nondet_size_t();

    __CPROVER_assume(length <= 4U);
    __CPROVER_assume(split <= length);
    for (size_t index = 0U; index < 4U; ++index) {
        message[index] = nondet_uint8_t();
    }
    const uint32_t whole = fkv_crc32c_update(0xFFFFFFFFU, message, length);
    const uint32_t parts = fkv_crc32c_update(fkv_crc32c_update(0xFFFFFFFFU, message, split),
                                             &message[split], length - split);

    __CPROVER_assert(whole == parts, "CRC-32C streams over a split message");
}
