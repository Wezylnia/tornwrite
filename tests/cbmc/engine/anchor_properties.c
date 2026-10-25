/* CBMC properties of the anchor record parse of the engine (engine/src/anchor.c). The harness draws
 * the slot bytes and the data sector count from nondeterministic values. A valid slot must
 * reproduce its own bytes when it is encoded again, which holds only when its checksum matches the
 * sequence number and the sector index, and it must name a data sector below the count. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../cbmc_intrinsics.h"
#include "anchor.h"

uint8_t nondet_uint8_t(void);
size_t nondet_size_t(void);

/* Parses a slot of nondeterministic bytes. A valid slot names a data sector below the count, and
 * encoding its anchor gives back the same bytes. */
void anchor_properties_valid_slot_names_a_data_sector_and_round_trips(void)
{
    uint8_t bytes[FKV_ANCHOR_RECORD_BYTES];
    uint8_t encoded[FKV_ANCHOR_RECORD_BYTES];
    struct fkv_anchor anchor = {0U, 0U};
    const size_t data_sector_count = nondet_size_t();
    enum fkv_slot_class slot_class;

    for (size_t index = 0U; index < FKV_ANCHOR_RECORD_BYTES; ++index) {
        bytes[index] = nondet_uint8_t();
    }
    slot_class = fkv_anchor_parse(bytes, data_sector_count, &anchor);
    if (slot_class == FKV_SLOT_VALID) {
        __CPROVER_assert(anchor.sector_index < data_sector_count,
                         "valid anchor names a data sector");
        fkv_anchor_encode(&anchor, encoded);
        for (size_t index = 0U; index < FKV_ANCHOR_RECORD_BYTES; ++index) {
            __CPROVER_assert(encoded[index] == bytes[index], "valid anchor reproduces its bytes");
        }
    }
}

/* A slot is empty exactly when all its bytes are erased. */
void anchor_properties_slot_is_empty_only_when_erased(void)
{
    uint8_t bytes[FKV_ANCHOR_RECORD_BYTES];
    struct fkv_anchor anchor = {0U, 0U};
    const size_t data_sector_count = nondet_size_t();
    bool all_erased = true;
    enum fkv_slot_class slot_class;

    for (size_t index = 0U; index < FKV_ANCHOR_RECORD_BYTES; ++index) {
        bytes[index] = nondet_uint8_t();
        all_erased = all_erased && bytes[index] == 0xFFU;
    }
    slot_class = fkv_anchor_parse(bytes, data_sector_count, &anchor);
    __CPROVER_assert((slot_class == FKV_SLOT_EMPTY) == all_erased, "empty slot is erased");
}
