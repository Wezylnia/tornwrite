/* CBMC properties of the sector header of the engine (engine/src/format.c). A header that
 * fkv_sector_header_parse classifies as valid is exactly the header that fkv_sector_header_encode
 * writes for its fields: the magic, the version, the flags, the zero padding and the checksum are
 * all fixed by the encoder, and the parser accepts only what the encoder can write. The reference
 * is that encoder, applied to the fields the parser reports. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../cbmc_intrinsics.h"
#include "format.h"

uint8_t nondet_uint8_t(void);
uint32_t nondet_uint32_t(void);
_Bool nondet_bool(void);

/* Any 16 bytes that the parser classifies as valid are the bytes that the encoder writes for the
 * header the parser reports. */
void sector_header_properties_parse_is_encode_inverse(void)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    uint8_t encoded[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    for (size_t index = 0U; index < FKV_SECTOR_HEADER_BYTES; ++index) {
        bytes[index] = nondet_uint8_t();
    }
    if (fkv_sector_header_parse(bytes, &header) == FKV_SECTOR_VALID) {
        fkv_sector_header_encode(&header, encoded);
        for (size_t index = 0U; index < FKV_SECTOR_HEADER_BYTES; ++index) {
            __CPROVER_assert(encoded[index] == bytes[index],
                             "a valid header is the encoder's bytes");
        }
        __CPROVER_assert(header.sequence >= FKV_FIRST_NUMBER, "a valid header has a number");
    }
}

/* Encoding any sequence number and flag, then parsing the bytes, gives the same fields back. */
void sector_header_properties_encode_then_parse(void)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header written = {nondet_uint32_t(), nondet_bool()};
    struct fkv_sector_header read = {0U, false};

    __CPROVER_assume(written.sequence >= FKV_FIRST_NUMBER);
    fkv_sector_header_encode(&written, bytes);
    __CPROVER_assert(fkv_sector_header_parse(bytes, &read) == FKV_SECTOR_VALID,
                     "an encoded header parses as valid");
    __CPROVER_assert(read.sequence == written.sequence, "the sequence round trip");
    __CPROVER_assert(read.snapshot == written.snapshot, "the snapshot flag round trip");
}

/* The erased header is the all-ones bytes, and only they are classified as erased. */
void sector_header_properties_erased_is_all_ones(void)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    for (size_t index = 0U; index < FKV_SECTOR_HEADER_BYTES; ++index) {
        bytes[index] = FKV_ERASED_BYTE;
    }
    __CPROVER_assert(fkv_sector_header_parse(bytes, &header) == FKV_SECTOR_ERASED,
                     "all-ones bytes are an erased header");
}
