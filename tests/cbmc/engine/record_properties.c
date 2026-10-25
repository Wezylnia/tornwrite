/* CBMC properties of the record slot of the engine (engine/src/format.c): the encoder and the
 * parser of a record, and the parser of any bytes in a slot of a bounded size. The slot is the
 * largest record of the default capacities, 12 + 16 + 64 bytes, and its bytes come from
 * nondeterministic values, so every path of the parser is reached. The reference for a record that
 * is written and read back is the record that the encoder was given. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../cbmc_intrinsics.h"
#include "format.h"

uint8_t nondet_uint8_t(void);
uint16_t nondet_uint16_t(void);
uint32_t nondet_uint32_t(void);
size_t nondet_size_t(void);

/* The largest record of the default capacities: its header and its key and value. */
#define LARGEST_RECORD_BYTES (FKV_RECORD_HEADER_BYTES + 16U + 64U)
/* Commit records hold a 4-byte value; the largest put holds 16-byte keys and 64-byte values. */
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

/* A put of a key of up to ROUND_TRIP_KEY_BYTES bytes and a value of up to ROUND_TRIP_VALUE_BYTES
 * bytes, encoded and parsed from its own bytes, gives back its type, transaction, key and value. */
void record_properties_put_round_trip(void)
{
    uint8_t key[ROUND_TRIP_KEY_BYTES];
    uint8_t value[ROUND_TRIP_VALUE_BYTES];
    uint8_t slot[LARGEST_RECORD_BYTES];
    const uint8_t key_length = (uint8_t)(1U + (nondet_uint8_t() % ROUND_TRIP_KEY_BYTES));
    const uint16_t value_length = (uint16_t)(nondet_uint16_t() % (ROUND_TRIP_VALUE_BYTES + 1U));
    struct fkv_record written = {key, value, 0U, value_length, FKV_RECORD_PUT, key_length};
    struct fkv_record read = {NULL, NULL, 0U, 0U, 0U, 0U};

    written.transaction = nondet_uint32_t();
    __CPROVER_assume(written.transaction >= FKV_FIRST_NUMBER);
    for (size_t index = 0U; index < ROUND_TRIP_KEY_BYTES; ++index) {
        key[index] = nondet_uint8_t();
    }
    for (size_t index = 0U; index < ROUND_TRIP_VALUE_BYTES; ++index) {
        value[index] = nondet_uint8_t();
    }
    __CPROVER_assert(fkv_record_encode(&written, slot) == FKV_OK, "a valid put encodes");
    const size_t size = fkv_record_size_bytes(key_length, value_length);
    __CPROVER_assert(fkv_record_parse(slot, size, &read) == FKV_SLOT_VALID,
                     "an encoded put parses as valid");
    __CPROVER_assert(read.type == FKV_RECORD_PUT, "the type round trip");
    __CPROVER_assert(read.transaction == written.transaction, "the transaction round trip");
    __CPROVER_assert(read.key_length == key_length && read.value_length == value_length,
                     "the lengths round trip");
    for (size_t index = 0U; index < key_length; ++index) {
        __CPROVER_assert(read.key[index] == key[index], "the key round trip");
    }
    for (size_t index = 0U; index < value_length; ++index) {
        __CPROVER_assert(read.value[index] == value[index], "the value round trip");
    }
}

/* A slot holding one byte less than its record is torn, never valid. */
void record_properties_a_record_cut_short_is_torn(void)
{
    uint8_t key[KEY_BYTES_LIMIT];
    uint8_t value[VALUE_BYTES_LIMIT];
    uint8_t slot[LARGEST_RECORD_BYTES];
    struct fkv_record written = {
        key, value, 1U, VALUE_BYTES_LIMIT, FKV_RECORD_PUT, KEY_BYTES_LIMIT};
    struct fkv_record read = {NULL, NULL, 0U, 0U, 0U, 0U};
    const size_t size = fkv_record_size_bytes(KEY_BYTES_LIMIT, VALUE_BYTES_LIMIT);

    for (size_t index = 0U; index < KEY_BYTES_LIMIT; ++index) {
        key[index] = (uint8_t)(0x41U + index);
    }
    for (size_t index = 0U; index < VALUE_BYTES_LIMIT; ++index) {
        value[index] = (uint8_t)index;
    }
    __CPROVER_assert(fkv_record_encode(&written, slot) == FKV_OK, "the largest put encodes");
    __CPROVER_assert(fkv_record_parse(slot, size - 1U, &read) == FKV_SLOT_TORN,
                     "one byte short of the record is torn");
}
