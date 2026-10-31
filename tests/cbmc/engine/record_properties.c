/* CBMC properties of the record slot of the engine (engine/src/format.c): the encoder and the
 * parser of a record, the codec of an entry of an operations payload, and the parser of any bytes
 * in a slot of a bounded size. The slot is the largest record of one entry, 12 + 84 bytes, and its
 * bytes come from nondeterministic values, so every path of the parser within the unwinding bound
 * is reached. The reference for a record that is written and read back is the record that the
 * encoder was given. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../cbmc_intrinsics.h"
#include "format.h"

uint8_t nondet_uint8_t(void);
uint16_t nondet_uint16_t(void);
uint32_t nondet_uint32_t(void);
size_t nondet_size_t(void);

/* The largest record of one entry: its header and the largest entry. A longer slot would need more
 * loop iterations than the unwinding bound of scripts/cbmc-engine.sh allows. */
#define LARGEST_RECORD_BYTES (FKV_RECORD_HEADER_BYTES + FKV_ENTRY_MAX_BYTES)
/* The largest entry holds 16-byte keys and 64-byte values. */
#define KEY_BYTES_LIMIT   16U
#define VALUE_BYTES_LIMIT 64U

/* Any slot of up to the largest record size: a valid record fits in the available bytes, and its
 * key and value lie inside the slot. */
void record_properties_parse_stays_inside_the_slot(void)
{
    uint8_t slot[LARGEST_RECORD_BYTES];
    struct fkv_record record = {NULL, NULL, 0U, 0U, 0U, 0U};
    const size_t available = nondet_size_t();

    __CPROVER_assume(available >= 1U && available <= LARGEST_RECORD_BYTES);
    for (size_t index = 0U; index < LARGEST_RECORD_BYTES; ++index) {
        slot[index] = nondet_uint8_t();
    }
    if (fkv_record_parse(slot, available, &record) == FKV_SLOT_VALID) {
        __CPROVER_assert(FKV_RECORD_HEADER_BYTES + (size_t)record.key_length +
                                 (size_t)record.value_length <=
                             available,
                         "a valid record fits the available bytes");
        __CPROVER_assert(
            fkv_record_lengths_are_valid(record.type, record.key_length, record.value_length),
            "a valid record has valid lengths for its type");
        __CPROVER_assert(record.transaction >= FKV_FIRST_NUMBER, "a valid record has a number");
    }
}

/* The round trip is checked for keys of up to 4 bytes and values of up to 8 bytes. The bound keeps
 * the checksum loops within the solver's reach; the parser's own length rules are the same for
 * every length, and the largest record is checked by the literal test below. */
#define ROUND_TRIP_KEY_BYTES   4U
#define ROUND_TRIP_VALUE_BYTES 8U

/* A put entry of a key of up to ROUND_TRIP_KEY_BYTES bytes and a value of up to
 * ROUND_TRIP_VALUE_BYTES bytes encodes to its size and parses back with its lengths, key and value.
 */
void record_properties_entry_round_trip(void)
{
    uint8_t key[ROUND_TRIP_KEY_BYTES];
    uint8_t value[ROUND_TRIP_VALUE_BYTES];
    uint8_t bytes[FKV_ENTRY_MAX_BYTES];
    const uint8_t key_length = (uint8_t)(1U + (nondet_uint8_t() % ROUND_TRIP_KEY_BYTES));
    const uint16_t value_length = (uint16_t)(nondet_uint16_t() % (ROUND_TRIP_VALUE_BYTES + 1U));
    struct fkv_entry_ref entry = {key, value, value_length, key_length, false};
    struct fkv_entry_ref parsed = {NULL, NULL, 0U, 0U, true};
    size_t encoded_bytes = 0U;

    for (size_t index = 0U; index < ROUND_TRIP_KEY_BYTES; ++index) {
        key[index] = nondet_uint8_t();
    }
    for (size_t index = 0U; index < ROUND_TRIP_VALUE_BYTES; ++index) {
        value[index] = nondet_uint8_t();
    }
    encoded_bytes = fkv_entry_encode(&entry, bytes);
    __CPROVER_assert(encoded_bytes == fkv_entry_size_bytes(key_length, value_length),
                     "a valid put entry encodes to its size");
    __CPROVER_assert(fkv_entry_parse(bytes, encoded_bytes, &parsed) == encoded_bytes,
                     "an encoded put entry parses to its size");
    __CPROVER_assert(!parsed.is_delete && parsed.key_length == key_length &&
                         parsed.value_length == value_length,
                     "the lengths round trip");
    for (size_t index = 0U; index < key_length; ++index) {
        __CPROVER_assert(parsed.key[index] == key[index], "the key round trip");
    }
    for (size_t index = 0U; index < value_length; ++index) {
        __CPROVER_assert(parsed.value[index] == value[index], "the value round trip");
    }
}

/* A slot holding one byte less than its record is torn, never valid. */
void record_properties_a_record_cut_short_is_torn(void)
{
    uint8_t key[KEY_BYTES_LIMIT];
    uint8_t value[VALUE_BYTES_LIMIT];
    uint8_t payload[FKV_ENTRY_MAX_BYTES];
    uint8_t slot[LARGEST_RECORD_BYTES];
    struct fkv_entry_ref entry = {key, value, VALUE_BYTES_LIMIT, KEY_BYTES_LIMIT, false};
    struct fkv_record written = {NULL, payload, 1U, 0U, FKV_RECORD_OPERATIONS, 0U};
    struct fkv_record read = {NULL, NULL, 0U, 0U, 0U, 0U};
    size_t payload_bytes = 0U;

    for (size_t index = 0U; index < KEY_BYTES_LIMIT; ++index) {
        key[index] = (uint8_t)(0x41U + index);
    }
    for (size_t index = 0U; index < VALUE_BYTES_LIMIT; ++index) {
        value[index] = (uint8_t)index;
    }
    payload_bytes = fkv_entry_encode(&entry, payload);
    written.value_length = (uint16_t)payload_bytes;
    const size_t size = fkv_record_size_bytes(0U, (uint16_t)payload_bytes);
    __CPROVER_assert(fkv_record_encode(&written, slot) == FKV_OK, "the largest put encodes");
    __CPROVER_assert(fkv_record_parse(slot, size - 1U, &read) == FKV_SLOT_TORN,
                     "one byte short of the record is torn");
}
