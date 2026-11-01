#include <stddef.h>
#include <stdint.h>

#include <flashsim/flashsim.h>
#include <unity.h>

#include "engine_fixture.h"
#include "flash_image_bit_flip.h"

/* The stored flash of a device is damaged through an image (flash_image_bit_flip.h), and the store
 * is opened on the damaged device. A record whose checksum fails stops the reading of its sector,
 * so the records after it are not applied. */

#define STORED_BIT_FLIP_IMAGE_PATH "stored-bit-flip-image.bin"

static struct fsim_device *test_device;
static struct fsim_device *damaged_device;

void setUp(void)
{
}

void tearDown(void)
{
    fsim_device_destroy(test_device);
    fsim_device_destroy(damaged_device);
    test_device = NULL;
    damaged_device = NULL;
}

/* Keys "j" and "k", one byte each, and the values "abc" and "xyz". */
static const uint8_t key_j[1] = {0x6AU};
static const uint8_t key_k[1] = {0x6BU};
static const uint8_t value_abc[3] = {0x61U, 0x62U, 0x63U};
static const uint8_t value_xyz[3] = {0x78U, 0x79U, 0x7AU};

/* Writes the damaged copy of the test device, with bit_index of the byte at address_bytes
 * inverted. */
static void flip_stored_bit(size_t address_bytes, unsigned int bit_index)
{
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          flash_image_flip_stored_bit(test_device, address_bytes, bit_index,
                                                      STORED_BIT_FLIP_IMAGE_PATH, &damaged_device));
}

/* The sector holds a committed put of k and a committed put of j. The first value byte of j is
 * 0x78. Its record starts after the committed put of k and its commit, and the value starts after
 * the record header, the entry header and the one-byte key. Bit 0 inverted gives 0x79. */
static void test_open_drops_a_put_whose_stored_value_bit_flipped(void)
{
    static const uint8_t flipped_value_byte[1] = {0x79U};
    struct sector_image image;
    struct fkv_store store;
    size_t second_put_start = 0U;
    size_t value_address_bytes = 0U;

    test_device = fixture_create_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    second_put_start = image.length;
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 2U, 1U);
    fixture_program_sector(test_device, 0U, &image);
    value_address_bytes =
        second_put_start + FKV_RECORD_HEADER_BYTES + FKV_ENTRY_HEADER_BYTES + sizeof(key_j);
    flip_stored_bit(value_address_bytes, 0U);

    fixture_expect_flash(test_device, value_address_bytes, value_xyz, 1U);
    fixture_expect_flash(damaged_device, value_address_bytes, flipped_value_byte, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(damaged_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

/* The one-byte key of the put of j is 0x6A. Bit 0 inverted gives 0x6B, the key k. The checksum of
 * the record then fails, so the put is not applied and the value of k is not replaced. */
static void test_open_drops_a_put_whose_stored_key_bit_flipped(void)
{
    struct sector_image image;
    struct fkv_store store;
    size_t put_start = 0U;
    size_t key_address_bytes = 0U;

    test_device = fixture_create_device();
    image_begin(&image, 1U, true);
    image_put(&image, 1U, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    image_commit(&image, 1U, 1U);
    put_start = image.length;
    image_put(&image, 2U, key_j, sizeof(key_j), value_xyz, sizeof(value_xyz));
    image_commit(&image, 2U, 1U);
    fixture_program_sector(test_device, 0U, &image);
    key_address_bytes = put_start + FKV_RECORD_HEADER_BYTES + FKV_ENTRY_HEADER_BYTES;
    flip_stored_bit(key_address_bytes, 0U);

    fixture_expect_flash(test_device, key_address_bytes, key_j, 1U);
    fixture_expect_flash(damaged_device, key_address_bytes, key_k, 1U);
    TEST_ASSERT_EQUAL(FKV_OK, fixture_open(damaged_device, &store));
    fixture_expect_value(&store, key_k, sizeof(key_k), value_abc, sizeof(value_abc));
    fixture_expect_absent(&store, key_j, sizeof(key_j));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_open_drops_a_put_whose_stored_value_bit_flipped);
    RUN_TEST(test_open_drops_a_put_whose_stored_key_bit_flipped);
    return UNITY_END();
}
