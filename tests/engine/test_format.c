#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <unity.h>

#include "codec.h"
#include "crc32c.h"
#include "flashkv/config.h"
#include "format.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* Sector headers of sequence 1 without the snapshot flag, and of sequence 0x01020304 with it. The
 * CRC bytes were computed outside the engine. */
static const uint8_t plain_sector_header[FKV_SECTOR_HEADER_BYTES] = {
    0x46U, 0x4BU, 0x56U, 0x31U, 0x03U, 0x00U, 0x00U, 0x00U,
    0x01U, 0x00U, 0x00U, 0x00U, 0xD0U, 0x7DU, 0xB9U, 0xE6U};

static const uint8_t snapshot_sector_header[FKV_SECTOR_HEADER_BYTES] = {
    0x46U, 0x4BU, 0x56U, 0x31U, 0x03U, 0x01U, 0x00U, 0x00U,
    0x04U, 0x03U, 0x02U, 0x01U, 0xCDU, 0xB9U, 0xDDU, 0x17U};

/* Entries and records with the CRC bytes computed outside the engine. Key "k" is 0x6B; the value
 * "abc" is 0x61 0x62 0x63; a commit count of 2 is 0x02 0x00 0x00 0x00. An entry is its kind (0x01
 * put, 0x02 delete), its key length, its value length as two bytes, then its key and its value. */
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t count_two[4] = {0x02U, 0x00U, 0x00U, 0x00U};

static const uint8_t entry_put_abc[8] = {0x01U, 0x01U, 0x03U, 0x00U, 0x6BU, 0x61U, 0x62U, 0x63U};
static const uint8_t entry_put_empty[5] = {0x01U, 0x01U, 0x00U, 0x00U, 0x6BU};
static const uint8_t entry_delete_k[5] = {0x02U, 0x01U, 0x00U, 0x00U, 0x6BU};

/* The payloads of the two-entry record, put "k" to "abc" then delete "k", and of the one-entry
 * records. */
static const uint8_t payload_put_abc_delete_k[13] = {
    0x01U, 0x01U, 0x03U, 0x00U, 0x6BU, 0x61U, 0x62U, 0x63U, 0x02U, 0x01U, 0x00U, 0x00U, 0x6BU};

static const uint8_t operations_put_abc_delete_k[25] = {
    0x05U, 0x00U, 0x0DU, 0x00U, 0x01U, 0x00U, 0x00U, 0x00U, 0xB7U, 0xC9U, 0x72U, 0x21U, 0x01U,
    0x01U, 0x03U, 0x00U, 0x6BU, 0x61U, 0x62U, 0x63U, 0x02U, 0x01U, 0x00U, 0x00U, 0x6BU};

static const uint8_t operations_put_abc[20] = {0x05U, 0x00U, 0x08U, 0x00U, 0x01U, 0x00U, 0x00U,
                                               0x00U, 0x56U, 0x0FU, 0xA2U, 0x47U, 0x01U, 0x01U,
                                               0x03U, 0x00U, 0x6BU, 0x61U, 0x62U, 0x63U};

static const uint8_t operations_delete_k[17] = {0x05U, 0x00U, 0x05U, 0x00U, 0x01U, 0x00U,
                                                0x00U, 0x00U, 0xC3U, 0x22U, 0xB9U, 0x2FU,
                                                0x02U, 0x01U, 0x00U, 0x00U, 0x6BU};

static const uint8_t operations_put_empty[17] = {0x05U, 0x00U, 0x05U, 0x00U, 0x01U, 0x00U,
                                                 0x00U, 0x00U, 0x37U, 0x92U, 0x8AU, 0x67U,
                                                 0x01U, 0x01U, 0x00U, 0x00U, 0x6BU};

static const uint8_t commit_record_count_two[16] = {0x03U, 0x00U, 0x04U, 0x00U, 0x05U, 0x00U,
                                                    0x00U, 0x00U, 0x41U, 0x60U, 0xD9U, 0x8CU,
                                                    0x02U, 0x00U, 0x00U, 0x00U};

static const uint8_t seal_record[12] = {0x04U, 0x00U, 0x00U, 0x00U, 0x05U, 0x00U,
                                        0x00U, 0x00U, 0xACU, 0xABU, 0x52U, 0x0BU};

/* The largest entry: a put of the longest key and the longest value. */
#define MAX_ENTRY_BYTES (FKV_ENTRY_HEADER_BYTES + FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES)

struct length_case {
    uint8_t type;
    uint8_t key_length;
    uint16_t value_length;
};

/* Recomputes the header CRC after a test changes one field, so that only that field is wrong. */
static void refresh_sector_crc(uint8_t *bytes)
{
    uint32_t running = fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, 12U);

    fkv_store_u32(bytes + 12U, fkv_crc32c_finish(running));
}

static void expect_garbage_with_byte(size_t index, uint8_t value)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    memcpy(bytes, plain_sector_header, sizeof(bytes));
    bytes[index] = value;
    refresh_sector_crc(bytes);
    TEST_ASSERT_EQUAL(FKV_SECTOR_GARBAGE, fkv_sector_header_parse(bytes, &header));
}

/* Writes a record with the given fields and a correct CRC, whatever the lengths. The payload holds
 * the key bytes followed by the value bytes. */
static void craft_record(uint8_t *bytes, uint8_t type, uint8_t key_length, uint16_t value_length,
                         uint32_t transaction, const uint8_t *payload)
{
    size_t payload_bytes = (size_t)key_length + (size_t)value_length;
    uint32_t running;

    bytes[0U] = type;
    bytes[1U] = key_length;
    fkv_store_u16(bytes + 2U, value_length);
    fkv_store_u32(bytes + 4U, transaction);
    memcpy(bytes + FKV_RECORD_HEADER_BYTES, payload, payload_bytes);
    running = fkv_crc32c_update(FKV_CRC32C_INITIAL, bytes, 8U);
    running = fkv_crc32c_update(running, bytes + FKV_RECORD_HEADER_BYTES, payload_bytes);
    fkv_store_u32(bytes + 8U, fkv_crc32c_finish(running));
}

/* Writes an entry with the given fields, whatever they are: the key and value bytes follow the
 * four-byte entry header, which holds the kind, the key length and the value length. */
static void craft_entry(uint8_t *bytes, uint8_t kind, uint8_t key_length, uint16_t value_length,
                        const uint8_t *payload)
{
    bytes[0U] = kind;
    bytes[1U] = key_length;
    fkv_store_u16(bytes + 2U, value_length);
    memcpy(bytes + FKV_ENTRY_HEADER_BYTES, payload, (size_t)key_length + (size_t)value_length);
}

static void expect_encoded_record(const struct fkv_record *record, const uint8_t *expected,
                                  size_t length_bytes)
{
    uint8_t bytes[FKV_MAX_RECORD_BYTES];

    memset(bytes, 0xA5, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_OK, fkv_record_encode(record, bytes));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, bytes, length_bytes);
}

static void test_sector_header_encodes_the_literal_bytes(void)
{
    struct fkv_sector_header header = {1U, false};
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];

    fkv_sector_header_encode(&header, bytes);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(plain_sector_header, bytes, FKV_SECTOR_HEADER_BYTES);
}

static void test_snapshot_header_stores_the_flag_and_the_sequence_little_endian(void)
{
    struct fkv_sector_header header = {UINT32_C(0x01020304), true};
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];

    fkv_sector_header_encode(&header, bytes);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(snapshot_sector_header, bytes, FKV_SECTOR_HEADER_BYTES);
}

static void test_valid_header_parses_to_its_sequence_and_flag(void)
{
    struct fkv_sector_header header = {0U, false};

    TEST_ASSERT_EQUAL(FKV_SECTOR_VALID, fkv_sector_header_parse(snapshot_sector_header, &header));
    TEST_ASSERT_EQUAL_HEX32(UINT32_C(0x01020304), header.sequence);
    TEST_ASSERT_TRUE(header.snapshot);
}

static void test_all_erased_header_is_classified_as_erased(void)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    memset(bytes, 0xFF, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_SECTOR_ERASED, fkv_sector_header_parse(bytes, &header));
}

/* Version 2 headers are garbage to the version 3 engine: the format changed, so no v2 sector is
 * read. */
static void test_header_with_a_wrong_magic_version_padding_or_flag_is_garbage(void)
{
    expect_garbage_with_byte(0U, 0x47U);
    expect_garbage_with_byte(4U, 0x01U);
    expect_garbage_with_byte(4U, 0x02U);
    expect_garbage_with_byte(6U, 0x01U);
    expect_garbage_with_byte(7U, 0x01U);
    expect_garbage_with_byte(5U, 0x02U);
}

static void test_header_with_a_wrong_crc_is_garbage(void)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    memcpy(bytes, plain_sector_header, sizeof(bytes));
    bytes[12U] ^= 0x01U;
    TEST_ASSERT_EQUAL(FKV_SECTOR_GARBAGE, fkv_sector_header_parse(bytes, &header));
}

static void test_partly_erased_header_is_garbage(void)
{
    uint8_t bytes[FKV_SECTOR_HEADER_BYTES];
    struct fkv_sector_header header = {0U, false};

    memcpy(bytes, plain_sector_header, sizeof(bytes));
    bytes[0U] = 0xFFU;
    TEST_ASSERT_EQUAL(FKV_SECTOR_GARBAGE, fkv_sector_header_parse(bytes, &header));
}

/* An operations record holds the entries of one or more operations, here a put and a delete. */
static void test_operations_record_encodes_its_entries_as_the_literal_bytes(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_OPERATIONS,
        .transaction = 1U,
        .key_length = 0U,
        .value_length = sizeof(payload_put_abc_delete_k),
        .value = payload_put_abc_delete_k,
    };

    expect_encoded_record(&record, operations_put_abc_delete_k,
                          sizeof(operations_put_abc_delete_k));
}

static void test_operations_record_with_one_put_encodes_the_literal_bytes(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_OPERATIONS,
        .transaction = 1U,
        .value_length = sizeof(entry_put_abc),
        .value = entry_put_abc,
    };

    expect_encoded_record(&record, operations_put_abc, sizeof(operations_put_abc));
}

static void test_operations_record_with_one_delete_encodes_the_literal_bytes(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_OPERATIONS,
        .transaction = 1U,
        .value_length = sizeof(entry_delete_k),
        .value = entry_delete_k,
    };

    expect_encoded_record(&record, operations_delete_k, sizeof(operations_delete_k));
}

static void test_operations_record_with_an_empty_value_put_encodes_the_literal_bytes(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_OPERATIONS,
        .transaction = 1U,
        .value_length = sizeof(entry_put_empty),
        .value = entry_put_empty,
    };

    expect_encoded_record(&record, operations_put_empty, sizeof(operations_put_empty));
}

static void test_commit_record_encodes_its_count_as_the_value(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_COMMIT,
        .transaction = 5U,
        .key_length = 0U,
        .value_length = 4U,
        .value = count_two,
    };

    expect_encoded_record(&record, commit_record_count_two, sizeof(commit_record_count_two));
}

static void test_seal_record_encodes_the_literal_bytes(void)
{
    struct fkv_record record = {
        .type = FKV_RECORD_SEAL,
        .transaction = 5U,
        .key_length = 0U,
        .value_length = 0U,
    };

    expect_encoded_record(&record, seal_record, sizeof(seal_record));
}

static void test_entry_encodes_the_literal_bytes(void)
{
    struct fkv_entry_ref put = {
        .key = key_k,
        .value = value_abc,
        .key_length = 1U,
        .value_length = 3U,
        .is_delete = false,
    };
    struct fkv_entry_ref deletion = {
        .key = key_k,
        .key_length = 1U,
        .is_delete = true,
    };
    uint8_t bytes[MAX_ENTRY_BYTES];

    TEST_ASSERT_EQUAL_size_t(sizeof(entry_put_abc), fkv_entry_encode(&put, bytes));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(entry_put_abc, bytes, sizeof(entry_put_abc));
    TEST_ASSERT_EQUAL_size_t(sizeof(entry_delete_k), fkv_entry_encode(&deletion, bytes));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(entry_delete_k, bytes, sizeof(entry_delete_k));
}

/* A delete entry with a value, and an entry with an empty key, are refused and write nothing. */
static void test_entry_encode_refuses_a_delete_with_a_value_and_an_empty_key(void)
{
    struct fkv_entry_ref with_value = {
        .key = key_k,
        .value = value_abc,
        .key_length = 1U,
        .value_length = 3U,
        .is_delete = true,
    };
    struct fkv_entry_ref empty_key = {
        .key = key_k,
        .value = value_abc,
        .key_length = 0U,
        .value_length = 3U,
        .is_delete = false,
    };
    uint8_t bytes[MAX_ENTRY_BYTES];

    memset(bytes, 0xA5, sizeof(bytes));
    TEST_ASSERT_EQUAL_size_t(0U, fkv_entry_encode(&with_value, bytes));
    TEST_ASSERT_EQUAL_size_t(0U, fkv_entry_encode(&empty_key, bytes));
    for (size_t index = 0U; index < sizeof(bytes); ++index) {
        TEST_ASSERT_EQUAL_HEX8(0xA5U, bytes[index]);
    }
}

/* An operations payload that its entries do not fill exactly is refused: the record is not
 * encoded, and the bytes stay unchanged. */
static void test_encode_refuses_an_operations_payload_that_its_entries_do_not_fill(void)
{
    static const uint8_t bad_payload[6] = {0x02U, 0x01U, 0x00U, 0x01U, 0x6BU, 0x61U};
    uint8_t bytes[FKV_MAX_RECORD_BYTES];
    struct fkv_record record = {
        .type = FKV_RECORD_OPERATIONS,
        .transaction = 1U,
        .value_length = sizeof(bad_payload),
        .value = bad_payload,
    };

    memset(bytes, 0xA5, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_record_encode(&record, bytes));
    TEST_ASSERT_EQUAL_HEX8(0xA5U, bytes[0U]);
}

static void test_encode_refuses_lengths_that_the_type_does_not_allow(void)
{
    static const uint8_t payload[FKV_OPERATIONS_MAX_PAYLOAD_BYTES + 1U] = {0U};
    uint8_t bytes[FKV_MAX_RECORD_BYTES];
    struct fkv_record commit = {.type = FKV_RECORD_COMMIT,
                                .transaction = 2U,
                                .key_length = 1U,
                                .value_length = 4U,
                                .key = key_k,
                                .value = count_two};
    struct fkv_record seal = {
        .type = FKV_RECORD_SEAL, .transaction = 2U, .value_length = 1U, .value = value_abc};
    struct fkv_record short_payload = {
        .type = FKV_RECORD_OPERATIONS, .transaction = 2U, .value_length = 4U, .value = payload};
    struct fkv_record long_payload = {.type = FKV_RECORD_OPERATIONS,
                                      .transaction = 2U,
                                      .value_length = sizeof(payload),
                                      .value = payload};

    memset(bytes, 0xA5, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_record_encode(&commit, bytes));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_record_encode(&seal, bytes));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_record_encode(&short_payload, bytes));
    TEST_ASSERT_EQUAL(FKV_INVALID_ARGUMENT, fkv_record_encode(&long_payload, bytes));
    for (size_t index = 0U; index < sizeof(bytes); ++index) {
        TEST_ASSERT_EQUAL_HEX8(0xA5U, bytes[index]);
    }
}

static void test_operations_record_parses_back_to_its_payload(void)
{
    struct fkv_record record;

    TEST_ASSERT_EQUAL(FKV_SLOT_VALID,
                      fkv_record_parse(operations_put_abc_delete_k,
                                       sizeof(operations_put_abc_delete_k), &record));
    TEST_ASSERT_EQUAL(FKV_RECORD_OPERATIONS, record.type);
    TEST_ASSERT_EQUAL_HEX32(1U, record.transaction);
    TEST_ASSERT_EQUAL_UINT8(0U, record.key_length);
    TEST_ASSERT_EQUAL_UINT16(sizeof(payload_put_abc_delete_k), record.value_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(payload_put_abc_delete_k, record.value,
                                 sizeof(payload_put_abc_delete_k));
}

static void test_entry_parses_back_to_its_fields(void)
{
    struct fkv_entry_ref entry;

    TEST_ASSERT_EQUAL_size_t(sizeof(entry_put_abc),
                             fkv_entry_parse(entry_put_abc, sizeof(entry_put_abc), &entry));
    TEST_ASSERT_FALSE(entry.is_delete);
    TEST_ASSERT_EQUAL_UINT8(1U, entry.key_length);
    TEST_ASSERT_EQUAL_UINT16(3U, entry.value_length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(key_k, entry.key, 1U);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(value_abc, entry.value, 3U);
    TEST_ASSERT_EQUAL_size_t(0U,
                             fkv_entry_parse(entry_put_abc, sizeof(entry_put_abc) - 1U, &entry));
}

static void test_commit_record_parses_back_to_its_count(void)
{
    struct fkv_record record;

    TEST_ASSERT_EQUAL(FKV_SLOT_VALID, fkv_record_parse(commit_record_count_two,
                                                       sizeof(commit_record_count_two), &record));
    TEST_ASSERT_EQUAL(FKV_RECORD_COMMIT, record.type);
    TEST_ASSERT_EQUAL_HEX32(5U, record.transaction);
    TEST_ASSERT_EQUAL_HEX32(2U, fkv_load_u32(record.value));
}

static void test_slot_is_empty_only_when_its_first_twelve_bytes_are_erased(void)
{
    uint8_t bytes[32];
    struct fkv_record record;

    memset(bytes, 0xFF, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, sizeof(bytes), &record));
    bytes[12U] = 0x00U;
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, sizeof(bytes), &record));
    bytes[12U] = 0xFFU;
    bytes[11U] = 0x01U;
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
}

static void test_slot_shorter_than_a_record_header_is_empty_only_when_erased(void)
{
    uint8_t bytes[5];
    struct fkv_record record;

    memset(bytes, 0xFF, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, sizeof(bytes), &record));
    bytes[4U] = 0x00U;
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
}

/* With one byte available only that byte is compared: the 11 bytes after it hold 0x00, and the
 * slot is empty when the first is erased and torn when it is not. */
static void test_slot_with_one_byte_available_is_empty_only_when_that_byte_is_erased(void)
{
    uint8_t bytes[FKV_RECORD_HEADER_BYTES];
    struct fkv_record record;

    memset(bytes, 0x00U, sizeof(bytes));
    bytes[0U] = 0xFFU;
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, 1U, &record));
    bytes[0U] = 0xFEU;
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, 1U, &record));
    bytes[0U] = 0x00U;
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, 1U, &record));
}

/* One byte less than a header compares 11 bytes, and exactly a header compares 12: the last byte of
 * a header lies inside the second slot only. */
static void test_slot_of_eleven_and_twelve_bytes_is_empty_only_when_all_are_erased(void)
{
    uint8_t bytes[FKV_RECORD_HEADER_BYTES];
    struct fkv_record record;

    memset(bytes, 0xFFU, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, 11U, &record));
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, 12U, &record));
    bytes[11U] = 0x00U;
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, 11U, &record));
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, 12U, &record));
    bytes[11U] = 0xFFU;
    bytes[10U] = 0x7FU;
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, 11U, &record));
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, 12U, &record));
}

/* With no bytes available the slot is empty, whatever its bytes hold: the erased check compares
 * none of them, as format.h documents. */
static void test_slot_with_no_bytes_available_is_empty(void)
{
    uint8_t bytes[FKV_RECORD_HEADER_BYTES];
    struct fkv_record record;

    memset(bytes, 0x00U, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, 0U, &record));
    memset(bytes, 0xFFU, sizeof(bytes));
    TEST_ASSERT_EQUAL(FKV_SLOT_EMPTY, fkv_record_parse(bytes, 0U, &record));
}

/* The record codes of version 2 are not defined in version 3, so a record that carries one is torn.
 */
static void test_undefined_record_type_is_torn(void)
{
    static const uint8_t undefined_types[] = {0x00U, 0x01U, 0x02U, 0x06U, 0x7FU};
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + 1U];
    struct fkv_record record;

    for (size_t index = 0U; index < sizeof(undefined_types); ++index) {
        craft_record(bytes, undefined_types[index], 1U, 0U, 1U, key_k);
        TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
    }
}

static void test_record_lengths_outside_their_type_limits_are_torn(void)
{
    static const struct length_case refused[] = {
        {FKV_RECORD_OPERATIONS, 1U, 5U},
        {FKV_RECORD_OPERATIONS, 0U, 4U},
        {FKV_RECORD_OPERATIONS, 0U, FKV_OPERATIONS_MAX_PAYLOAD_BYTES + 1U},
        {FKV_RECORD_COMMIT, 1U, 4U},
        {FKV_RECORD_COMMIT, 0U, 3U},
        {FKV_RECORD_COMMIT, 0U, 5U},
        {FKV_RECORD_SEAL, 1U, 0U},
        {FKV_RECORD_SEAL, 0U, 1U},
    };
    uint8_t payload[FKV_OPERATIONS_MAX_PAYLOAD_BYTES + 1U];
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + sizeof(payload)];
    struct fkv_record record;

    memset(payload, 0, sizeof(payload));
    for (size_t index = 0U; index < sizeof(refused) / sizeof(refused[0]); ++index) {
        size_t length_bytes = FKV_RECORD_HEADER_BYTES + (size_t)refused[index].key_length +
                              (size_t)refused[index].value_length;

        craft_record(bytes, refused[index].type, refused[index].key_length,
                     refused[index].value_length, 1U, payload);
        TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, length_bytes, &record));
    }
}

static void test_record_lengths_at_their_type_limits_are_valid(void)
{
    static const struct length_case accepted[] = {
        {FKV_RECORD_OPERATIONS, 0U, FKV_ENTRY_MIN_BYTES},
        {FKV_RECORD_OPERATIONS, 0U, FKV_OPERATIONS_MAX_PAYLOAD_BYTES},
        {FKV_RECORD_COMMIT, 0U, 4U},
        {FKV_RECORD_SEAL, 0U, 0U},
    };

    for (size_t index = 0U; index < sizeof(accepted) / sizeof(accepted[0]); ++index) {
        TEST_ASSERT_TRUE(fkv_record_lengths_are_valid(
            accepted[index].type, accepted[index].key_length, accepted[index].value_length));
    }
}

/* Each entry kind and each length limit of an entry is tested at its limit, and one past it. */
static void test_entry_lengths_at_their_limits_are_valid_and_one_past_them_is_refused(void)
{
    static const uint8_t payload[MAX_ENTRY_BYTES] = {0U};
    uint8_t bytes[MAX_ENTRY_BYTES + 1U];
    struct fkv_entry_ref entry;

    craft_entry(bytes, FKV_ENTRY_PUT, 0U, 0U, payload);
    TEST_ASSERT_EQUAL_size_t(0U, fkv_entry_parse(bytes, sizeof(bytes), &entry));
    craft_entry(bytes, FKV_ENTRY_PUT, 1U, 0U, payload);
    TEST_ASSERT_EQUAL_size_t(5U, fkv_entry_parse(bytes, sizeof(bytes), &entry));
    craft_entry(bytes, FKV_ENTRY_PUT, FKV_MAX_KEY_BYTES, FKV_MAX_VALUE_BYTES, payload);
    TEST_ASSERT_EQUAL_size_t(MAX_ENTRY_BYTES, fkv_entry_parse(bytes, sizeof(bytes), &entry));
    craft_entry(bytes, FKV_ENTRY_PUT, FKV_MAX_KEY_BYTES + 1U, 0U, payload);
    TEST_ASSERT_EQUAL_size_t(0U, fkv_entry_parse(bytes, sizeof(bytes), &entry));
    craft_entry(bytes, FKV_ENTRY_PUT, 1U, FKV_MAX_VALUE_BYTES + 1U, payload);
    TEST_ASSERT_EQUAL_size_t(0U, fkv_entry_parse(bytes, sizeof(bytes), &entry));
    craft_entry(bytes, FKV_ENTRY_DELETE, FKV_MAX_KEY_BYTES, 0U, payload);
    TEST_ASSERT_EQUAL_size_t(FKV_ENTRY_HEADER_BYTES + FKV_MAX_KEY_BYTES,
                             fkv_entry_parse(bytes, sizeof(bytes), &entry));
    craft_entry(bytes, FKV_ENTRY_DELETE, 1U, 1U, payload);
    TEST_ASSERT_EQUAL_size_t(0U, fkv_entry_parse(bytes, sizeof(bytes), &entry));
}

/* A kind other than put and delete, including the record codes of version 2 and 3 that carry no
 * entry, is refused. */
static void test_entry_with_an_undefined_kind_is_refused(void)
{
    static const uint8_t undefined_kinds[] = {0x00U, 0x03U, 0x04U, 0x05U, 0xFFU};
    uint8_t bytes[sizeof(entry_put_abc)];
    struct fkv_entry_ref entry;

    for (size_t index = 0U; index < sizeof(undefined_kinds); ++index) {
        memcpy(bytes, entry_put_abc, sizeof(bytes));
        bytes[0U] = undefined_kinds[index];
        TEST_ASSERT_EQUAL_size_t(0U, fkv_entry_parse(bytes, sizeof(bytes), &entry));
    }
}

/* The payload of an operations record is a sequence of entries that fills it exactly. A payload
 * whose last entry runs past its end, or that has a byte after its last entry, is torn even when
 * its CRC matches. */
static void test_operations_payload_that_its_entries_do_not_fill_is_torn(void)
{
    static const uint8_t short_entry[] = {0x02U, 0x01U, 0x00U, 0x00U, 0x6BU, 0x01U,
                                          0x01U, 0x03U, 0x00U, 0x6BU, 0x61U};
    static const uint8_t trailing_byte[] = {0x02U, 0x01U, 0x00U, 0x00U, 0x6BU, 0x00U};
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + sizeof(short_entry)];
    struct fkv_record record;

    craft_record(bytes, FKV_RECORD_OPERATIONS, 0U, (uint16_t)sizeof(short_entry), 1U, short_entry);
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
    craft_record(bytes, FKV_RECORD_OPERATIONS, 0U, (uint16_t)sizeof(trailing_byte), 1U,
                 trailing_byte);
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN,
                      fkv_record_parse(bytes, FKV_RECORD_HEADER_BYTES + 6U, &record));
}

/* The largest payload is eight entries of the largest size: FKV_OPERATIONS_MAX_PAYLOAD_BYTES. One
 * byte more is refused before the entries are read. */
static void test_operations_payload_at_the_cap_is_valid_and_one_byte_more_is_torn(void)
{
    uint8_t payload[FKV_OPERATIONS_MAX_PAYLOAD_BYTES + 1U];
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + sizeof(payload)];
    uint8_t key_and_value[FKV_MAX_KEY_BYTES + FKV_MAX_VALUE_BYTES];
    struct fkv_record record;

    memset(key_and_value, 0x61, sizeof(key_and_value));
    memset(payload, 0, sizeof(payload));
    for (size_t entry = 0U; entry < FKV_MAX_TRANSACTION_OPERATIONS; ++entry) {
        craft_entry(&payload[entry * MAX_ENTRY_BYTES], FKV_ENTRY_PUT, FKV_MAX_KEY_BYTES,
                    FKV_MAX_VALUE_BYTES, key_and_value);
    }
    craft_record(bytes, FKV_RECORD_OPERATIONS, 0U, FKV_OPERATIONS_MAX_PAYLOAD_BYTES, 1U, payload);
    TEST_ASSERT_EQUAL(FKV_SLOT_VALID,
                      fkv_record_parse(bytes,
                                       FKV_RECORD_HEADER_BYTES + FKV_OPERATIONS_MAX_PAYLOAD_BYTES,
                                       &record));
    craft_record(bytes, FKV_RECORD_OPERATIONS, 0U, FKV_OPERATIONS_MAX_PAYLOAD_BYTES + 1U, 1U,
                 payload);
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
}

static void test_record_with_any_flipped_byte_is_torn(void)
{
    uint8_t bytes[sizeof(operations_put_abc)];
    struct fkv_record record;

    for (size_t index = 0U; index < sizeof(bytes); ++index) {
        memcpy(bytes, operations_put_abc, sizeof(bytes));
        bytes[index] ^= 0x01U;
        TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
    }
}

static void test_record_longer_than_the_bytes_left_in_the_sector_is_torn(void)
{
    struct fkv_record record;

    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(operations_put_abc,
                                                      sizeof(operations_put_abc) - 1U, &record));
    TEST_ASSERT_EQUAL(FKV_SLOT_VALID,
                      fkv_record_parse(operations_put_abc, sizeof(operations_put_abc), &record));
}

/* Sequence numbers start at 1, so a header with sequence 0 is garbage even with a matching CRC. */
static void test_header_with_sequence_zero_is_garbage(void)
{
    expect_garbage_with_byte(8U, 0x00U);
}

/* Transaction numbers start at 1, so a record with transaction 0 is torn even with a matching CRC.
 */
static void test_record_with_transaction_zero_is_torn(void)
{
    uint8_t bytes[FKV_RECORD_HEADER_BYTES + sizeof(entry_delete_k)];
    struct fkv_record record;

    craft_record(bytes, FKV_RECORD_OPERATIONS, 0U, sizeof(entry_delete_k), 0U, entry_delete_k);
    TEST_ASSERT_EQUAL(FKV_SLOT_TORN, fkv_record_parse(bytes, sizeof(bytes), &record));
    craft_record(bytes, FKV_RECORD_OPERATIONS, 0U, sizeof(entry_delete_k), 1U, entry_delete_k);
    TEST_ASSERT_EQUAL(FKV_SLOT_VALID, fkv_record_parse(bytes, sizeof(bytes), &record));
}

/* The number after the largest is the exhausted marker, 0; every other number is followed by the
 * next one. */
static void test_next_number_stops_at_the_largest_number(void)
{
    TEST_ASSERT_EQUAL_UINT32(2U, fkv_next_number(1U));
    TEST_ASSERT_EQUAL_UINT32(1U, fkv_next_number(0U));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, fkv_next_number(UINT32_MAX - 1U));
    TEST_ASSERT_EQUAL_UINT32(0U, fkv_next_number(UINT32_MAX));
}

static void test_round_up_gives_the_next_multiple_of_the_program_unit(void)
{
    static const struct {
        size_t size_bytes;
        size_t unit_bytes;
        size_t expected_bytes;
    } cases[] = {
        {0U, 1U, 0U},   {13U, 1U, 13U},  {13U, 2U, 14U},  {13U, 4U, 16U},  {16U, 4U, 16U},
        {17U, 8U, 24U}, {16U, 16U, 16U}, {17U, 16U, 32U}, {16U, 32U, 32U}, {0U, 32U, 0U},
    };

    for (size_t index = 0U; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        TEST_ASSERT_EQUAL_UINT32(cases[index].expected_bytes,
                                 fkv_round_up(cases[index].size_bytes, cases[index].unit_bytes));
    }
}

/* A size whose next multiple does not fit in size_t gives SIZE_MAX, which no sector holds, instead
 * of a small wrapped size. SIZE_MAX is 3 modulo 4. */
static void test_round_up_gives_size_max_when_the_multiple_does_not_fit(void)
{
    TEST_ASSERT_TRUE(fkv_round_up(SIZE_MAX - 1U, 4U) == SIZE_MAX);
    TEST_ASSERT_TRUE(fkv_round_up(SIZE_MAX, 2U) == SIZE_MAX);
    TEST_ASSERT_TRUE(fkv_round_up(SIZE_MAX - 3U, 4U) == SIZE_MAX - 3U);
}

static void test_record_slot_is_rounded_up_to_each_program_unit(void)
{
    static const size_t units[] = {1U, 2U, 4U, 8U, 16U, 32U};
    static const size_t one_put_slots[] = {20U, 20U, 20U, 24U, 32U, 32U};
    static const size_t empty_value_slots[] = {17U, 18U, 20U, 24U, 32U, 32U};

    for (size_t index = 0U; index < sizeof(units) / sizeof(units[0]); ++index) {
        TEST_ASSERT_EQUAL_UINT32(
            one_put_slots[index],
            fkv_round_up(fkv_record_size_bytes(0U, sizeof(entry_put_abc)), units[index]));
        TEST_ASSERT_EQUAL_UINT32(
            empty_value_slots[index],
            fkv_round_up(fkv_record_size_bytes(0U, sizeof(entry_put_empty)), units[index]));
    }
}

/* The extent of a header is the size of the record it describes. A header whose type or lengths are
 * not valid has no extent. */
static void test_extent_of_a_header_is_its_record_size_or_zero_when_invalid(void)
{
    const uint8_t operations_header[FKV_RECORD_HEADER_BYTES] = {
        0x05U, 0x00U, 0x05U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t operations_too_short_header[FKV_RECORD_HEADER_BYTES] = {
        0x05U, 0x00U, 0x04U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t old_put_header[FKV_RECORD_HEADER_BYTES] = {
        0x01U, 0x01U, 0x03U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t commit_header[FKV_RECORD_HEADER_BYTES] = {
        0x03U, 0x00U, 0x04U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t seal_header[FKV_RECORD_HEADER_BYTES] = {0x04U, 0x00U, 0x00U, 0x00U, 0x02U, 0x00U,
                                                          0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t unknown_type_header[FKV_RECORD_HEADER_BYTES] = {
        0x09U, 0x01U, 0x03U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t commit_with_key_header[FKV_RECORD_HEADER_BYTES] = {
        0x03U, 0x01U, 0x04U, 0x00U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t erased_header[FKV_RECORD_HEADER_BYTES] = {
        0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};

    TEST_ASSERT_EQUAL(17U, fkv_record_extent_bytes(operations_header));
    TEST_ASSERT_EQUAL(0U, fkv_record_extent_bytes(operations_too_short_header));
    TEST_ASSERT_EQUAL(0U, fkv_record_extent_bytes(old_put_header));
    TEST_ASSERT_EQUAL(16U, fkv_record_extent_bytes(commit_header));
    TEST_ASSERT_EQUAL(12U, fkv_record_extent_bytes(seal_header));
    TEST_ASSERT_EQUAL(0U, fkv_record_extent_bytes(unknown_type_header));
    TEST_ASSERT_EQUAL(0U, fkv_record_extent_bytes(commit_with_key_header));
    TEST_ASSERT_EQUAL(0U, fkv_record_extent_bytes(erased_header));
}

/* The bounds of the packing: a record that is not last holds at least
 * FKV_MAX_TRANSACTION_OPERATIONS entries, so n operations take at most ceil(n / 8) records; a
 * record of a payload of the cap takes the cap in bytes plus its header. */
static void test_operations_packing_bounds_for_the_default_capacities(void)
{
    TEST_ASSERT_EQUAL_size_t(0U, fkv_operations_max_records(0U));
    TEST_ASSERT_EQUAL_size_t(1U, fkv_operations_max_records(1U));
    TEST_ASSERT_EQUAL_size_t(1U, fkv_operations_max_records(8U));
    TEST_ASSERT_EQUAL_size_t(2U, fkv_operations_max_records(9U));
    TEST_ASSERT_EQUAL_size_t(4U, fkv_operations_max_records(32U));
    TEST_ASSERT_EQUAL_size_t(96U, fkv_operations_bytes_max(1U, 1U));
    TEST_ASSERT_EQUAL_size_t(684U, fkv_operations_bytes_max(8U, 1U));
    TEST_ASSERT_EQUAL_size_t(2736U, fkv_operations_bytes_max(32U, 1U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_sector_header_encodes_the_literal_bytes);
    RUN_TEST(test_snapshot_header_stores_the_flag_and_the_sequence_little_endian);
    RUN_TEST(test_valid_header_parses_to_its_sequence_and_flag);
    RUN_TEST(test_all_erased_header_is_classified_as_erased);
    RUN_TEST(test_header_with_a_wrong_magic_version_padding_or_flag_is_garbage);
    RUN_TEST(test_header_with_a_wrong_crc_is_garbage);
    RUN_TEST(test_partly_erased_header_is_garbage);
    RUN_TEST(test_header_with_sequence_zero_is_garbage);
    RUN_TEST(test_operations_record_encodes_its_entries_as_the_literal_bytes);
    RUN_TEST(test_operations_record_with_one_put_encodes_the_literal_bytes);
    RUN_TEST(test_operations_record_with_one_delete_encodes_the_literal_bytes);
    RUN_TEST(test_operations_record_with_an_empty_value_put_encodes_the_literal_bytes);
    RUN_TEST(test_commit_record_encodes_its_count_as_the_value);
    RUN_TEST(test_seal_record_encodes_the_literal_bytes);
    RUN_TEST(test_entry_encodes_the_literal_bytes);
    RUN_TEST(test_entry_encode_refuses_a_delete_with_a_value_and_an_empty_key);
    RUN_TEST(test_encode_refuses_an_operations_payload_that_its_entries_do_not_fill);
    RUN_TEST(test_encode_refuses_lengths_that_the_type_does_not_allow);
    RUN_TEST(test_operations_record_parses_back_to_its_payload);
    RUN_TEST(test_entry_parses_back_to_its_fields);
    RUN_TEST(test_commit_record_parses_back_to_its_count);
    RUN_TEST(test_slot_is_empty_only_when_its_first_twelve_bytes_are_erased);
    RUN_TEST(test_slot_shorter_than_a_record_header_is_empty_only_when_erased);
    RUN_TEST(test_slot_with_one_byte_available_is_empty_only_when_that_byte_is_erased);
    RUN_TEST(test_slot_of_eleven_and_twelve_bytes_is_empty_only_when_all_are_erased);
    RUN_TEST(test_slot_with_no_bytes_available_is_empty);
    RUN_TEST(test_undefined_record_type_is_torn);
    RUN_TEST(test_record_lengths_outside_their_type_limits_are_torn);
    RUN_TEST(test_record_lengths_at_their_type_limits_are_valid);
    RUN_TEST(test_entry_lengths_at_their_limits_are_valid_and_one_past_them_is_refused);
    RUN_TEST(test_entry_with_an_undefined_kind_is_refused);
    RUN_TEST(test_operations_payload_that_its_entries_do_not_fill_is_torn);
    RUN_TEST(test_operations_payload_at_the_cap_is_valid_and_one_byte_more_is_torn);
    RUN_TEST(test_record_with_any_flipped_byte_is_torn);
    RUN_TEST(test_record_longer_than_the_bytes_left_in_the_sector_is_torn);
    RUN_TEST(test_record_with_transaction_zero_is_torn);
    RUN_TEST(test_next_number_stops_at_the_largest_number);
    RUN_TEST(test_extent_of_a_header_is_its_record_size_or_zero_when_invalid);
    RUN_TEST(test_round_up_gives_the_next_multiple_of_the_program_unit);
    RUN_TEST(test_round_up_gives_size_max_when_the_multiple_does_not_fit);
    RUN_TEST(test_record_slot_is_rounded_up_to_each_program_unit);
    RUN_TEST(test_operations_packing_bounds_for_the_default_capacities);
    return UNITY_END();
}
