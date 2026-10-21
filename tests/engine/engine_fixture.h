#ifndef FLASHKV_TESTS_ENGINE_ENGINE_FIXTURE_H
#define FLASHKV_TESTS_ENGINE_ENGINE_FIXTURE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashkv/flashkv.h>
#include <flashkv_kv/flashkv_port.h>
#include <flashsim/flashsim.h>
#include <unity.h>

#include "codec.h"
#include "format.h"

/* Shared helpers of the engine tests. The fixture devices have 16 sectors of 4096 bytes, programmed
 * one byte at a time. Sector images are built in RAM and programmed in one call, and their records
 * are encoded by the engine's encoder, whose byte layout test_format checks. */

#define FIXTURE_SECTOR_SIZE_BYTES 4096U
#define FIXTURE_SECTOR_COUNT      16U
#define FIXTURE_IMAGE_BYTES       1024U
/* Offset of the record checksum inside a record header. */
#define FIXTURE_RECORD_CHECKSUM_OFFSET 8U

struct sector_image {
    uint8_t bytes[FIXTURE_IMAGE_BYTES];
    size_t length;
};

static inline struct fsim_device *fixture_create_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = FIXTURE_SECTOR_SIZE_BYTES,
                                           .sector_count = FIXTURE_SECTOR_COUNT,
                                           .read_unit_bytes = 1U,
                                           .program_unit_bytes = 1U};
    struct fsim_device *device = NULL;

    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&geometry, &fsim_profile_generic_nor, &device));
    return device;
}

static inline void image_begin(struct sector_image *image, uint32_t sequence, bool snapshot)
{
    struct fkv_sector_header header = {sequence, snapshot};

    memset(image->bytes, 0xFF, sizeof(image->bytes));
    fkv_sector_header_encode(&header, image->bytes);
    image->length = FKV_SECTOR_HEADER_BYTES;
}

static inline void image_append(struct sector_image *image, const struct fkv_record *record)
{
    TEST_ASSERT_EQUAL(FKV_OK, fkv_record_encode(record, image->bytes + image->length));
    image->length += fkv_record_size_bytes(record->key_length, record->value_length);
}

static inline void image_put(struct sector_image *image, uint32_t transaction, const uint8_t *key,
                             size_t key_length, const uint8_t *value, size_t value_length)
{
    struct fkv_record record = {.key = key,
                                .value = value,
                                .transaction = transaction,
                                .value_length = (uint16_t)value_length,
                                .type = FKV_RECORD_PUT,
                                .key_length = (uint8_t)key_length};

    image_append(image, &record);
}

static inline void image_delete(struct sector_image *image, uint32_t transaction,
                                const uint8_t *key, size_t key_length)
{
    struct fkv_record record = {.key = key,
                                .transaction = transaction,
                                .type = FKV_RECORD_DELETE,
                                .key_length = (uint8_t)key_length};

    image_append(image, &record);
}

static inline void image_commit(struct sector_image *image, uint32_t transaction,
                                uint32_t operation_count)
{
    uint8_t count[FKV_COMMIT_VALUE_BYTES];
    struct fkv_record record = {.value = count,
                                .transaction = transaction,
                                .value_length = FKV_COMMIT_VALUE_BYTES,
                                .type = FKV_RECORD_COMMIT};

    fkv_store_u32(count, operation_count);
    image_append(image, &record);
}

/* Appends the seal that closes a session; transaction is the last committed transaction. */
static inline void image_seal(struct sector_image *image, uint32_t transaction)
{
    struct fkv_record record = {.transaction = transaction, .type = FKV_RECORD_SEAL};

    image_append(image, &record);
}

/* Changes one checksum bit of the record that starts at record_start, so that the record is torn.
 */
static inline void image_damage_record(struct sector_image *image, size_t record_start)
{
    image->bytes[record_start + FIXTURE_RECORD_CHECKSUM_OFFSET] ^= 0x01U;
}

static inline void fixture_program_sector(struct fsim_device *device, size_t sector_index,
                                          const struct sector_image *image)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_program(device, sector_index * FIXTURE_SECTOR_SIZE_BYTES,
                                       image->bytes, image->length));
}

static inline enum fkv_status fixture_open(struct fsim_device *device, struct fkv_store *store)
{
    struct fkv_flash_port port = {0};

    TEST_ASSERT_EQUAL_INT(FLASHKV_KV_STATUS_OK, flashkv_port_from_device(device, &port));
    return fkv_open(store, &port);
}

static inline void fixture_expect_value(const struct fkv_store *store, const uint8_t *key,
                                        size_t key_length, const uint8_t *expected,
                                        size_t expected_length)
{
    uint8_t value[FKV_MAX_VALUE_BYTES] = {0U};
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_OK, fkv_get(store, key, key_length, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL(expected_length, length);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, value, expected_length);
}

static inline void fixture_expect_absent(const struct fkv_store *store, const uint8_t *key,
                                         size_t key_length)
{
    uint8_t value[1] = {0U};
    size_t length = 0U;

    TEST_ASSERT_EQUAL(FKV_NOT_FOUND,
                      fkv_get(store, key, key_length, value, sizeof(value), &length));
}

#endif
