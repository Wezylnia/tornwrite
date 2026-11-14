#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <flashsim/flashsim.h>
#include <littlefs_kv/littlefs_kv.h>
#include <littlefs_kv/scan_target.h>
#include <unity.h>

/* Tests of the cross-pair put mode of the LittleFS adapter: the staging file `t<key>` is written in
 * the root and renamed into the directory `values` as `k<key>`, so the rename crosses two metadata
 * pairs. The tests find a name in the flash image because LittleFS writes a name once, in the
 * commit that creates the entry (lfs.c lines 3125 to 3128), and a rename writes the new name but
 * not the old one (lfs.c lines 4062 to 4070). The scan campaign of the target is tested in
 * test_littlefs_cross_pair_scan.c.
 *
 * Two statuses of the headers are not reached here. NO_MEMORY of lfs_kv_create is an allocation
 * failure that the test cannot cause, and LITTLEFS_ERROR of the format when the creation of
 * `values` fails needs a device that fails that one program. */

#define BLOCK_SIZE_BYTES  4096U
#define BLOCK_COUNT       32U
#define UNIT_BYTES        16U
#define LARGEST_KEY_BYTES LFS_KV_MAX_KEY_LENGTH_BYTES
#define VALUE_CAPACITY    8U

static struct fsim_device *test_device;
static struct lfs_kv *test_adapter;

/* The flash image of the test device, read whole to search it for a name. */
static uint8_t test_flash_image[BLOCK_COUNT * BLOCK_SIZE_BYTES];

void setUp(void)
{
}

void tearDown(void)
{
    lfs_kv_destroy(test_adapter);
    test_adapter = NULL;
    fsim_device_destroy(test_device);
    test_device = NULL;
}

static void create_test_device(void)
{
    const struct fsim_geometry geometry = {.sector_size_bytes = BLOCK_SIZE_BYTES,
                                           .sector_count = BLOCK_COUNT,
                                           .read_unit_bytes = UNIT_BYTES,
                                           .program_unit_bytes = UNIT_BYTES};
    TEST_ASSERT_EQUAL(FSIM_STATUS_OK,
                      fsim_device_create(&geometry, &fsim_profile_generic_nor, &test_device));
}

/* Replaces the adapter of the test by one in `put_mode`, over the device of the test, and formats
 * the volume when `format` is true and mounts it otherwise. Returns the status of the last call. */
static enum lfs_kv_status open_store(enum lfs_kv_put_mode put_mode, bool format)
{
    const struct lfs_kv_geometry geometry = {.block_size_bytes = BLOCK_SIZE_BYTES,
                                             .block_count = BLOCK_COUNT,
                                             .read_size_bytes = UNIT_BYTES,
                                             .program_size_bytes = UNIT_BYTES};

    lfs_kv_destroy(test_adapter);
    test_adapter = NULL;
    enum lfs_kv_status status =
        lfs_kv_create_with_put_mode(test_device, &geometry, put_mode, &test_adapter);
    if (status == LFS_KV_STATUS_OK) {
        status = format ? lfs_kv_format_and_mount(test_adapter) : lfs_kv_mount(test_adapter);
    }
    return status;
}

/* Returns how many times `text` occurs in the flash image of the test device, read at the call. */
static size_t flash_image_occurrences(const char *text)
{
    const size_t text_length = strlen(text);
    size_t count = 0U;

    TEST_ASSERT_EQUAL(FSIM_STATUS_OK,
                      fsim_read(test_device, 0U, test_flash_image, sizeof(test_flash_image)));
    for (size_t offset = 0U; offset + text_length <= sizeof(test_flash_image); ++offset) {
        if (memcmp(test_flash_image + offset, text, text_length) == 0) {
            ++count;
        }
    }
    return count;
}

static void assert_value_of(const uint8_t *key, size_t key_length, const uint8_t *expected,
                            size_t expected_length)
{
    uint8_t value[VALUE_CAPACITY];
    size_t length = 0U;
    struct kv_store store = lfs_kv_as_store(test_adapter);

    TEST_ASSERT_EQUAL(KV_STATUS_OK,
                      store.get(store.context, key, key_length, value, sizeof(value), &length));
    TEST_ASSERT_EQUAL_UINT(expected_length, length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, value, expected_length);
}

static void test_format_in_the_cross_pair_mode_creates_the_values_directory(void)
{
    create_test_device();
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_CROSS_PAIR, true));
    /* The directory's name is written once, by the commit that creates its entry in the root. */
    TEST_ASSERT_EQUAL_UINT(1U, flash_image_occurrences("values"));
}

static void test_format_in_the_staged_mode_creates_no_values_directory(void)
{
    create_test_device();
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_STAGED, true));
    TEST_ASSERT_EQUAL_UINT(0U, flash_image_occurrences("values"));
}

static void test_cross_pair_put_names_the_key_in_values_and_returns_it_from_get(void)
{
    const uint8_t key[] = {0xA5U, 0x5AU};
    const uint8_t value[] = {1U, 2U, 3U};

    create_test_device();
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_CROSS_PAIR, true));
    struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_OK,
                      store.put(store.context, key, sizeof(key), value, sizeof(value)));
    assert_value_of(key, sizeof(key), value, sizeof(value));
    /* The staging name is written once, when the staging file is created in the root. The rename
     * writes the key's name once, in the commit of the directory `values`. */
    TEST_ASSERT_EQUAL_UINT(1U, flash_image_occurrences("ta55a"));
    TEST_ASSERT_EQUAL_UINT(1U, flash_image_occurrences("ka55a"));

    /* The key is not in the root, where the staged mode looks for it. */
    uint8_t buffer[VALUE_CAPACITY];
    size_t length = 0U;
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_STAGED, false));
    store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_NOT_FOUND,
                      store.get(store.context, key, sizeof(key), buffer, sizeof(buffer), &length));
}

static void test_cross_pair_put_replaces_the_value_of_a_key(void)
{
    const uint8_t key[] = {0xA5U, 0x5AU};
    const uint8_t first[] = {1U, 2U, 3U};
    const uint8_t second[] = {9U, 8U};

    create_test_device();
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_CROSS_PAIR, true));
    struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_OK,
                      store.put(store.context, key, sizeof(key), first, sizeof(first)));
    TEST_ASSERT_EQUAL(KV_STATUS_OK,
                      store.put(store.context, key, sizeof(key), second, sizeof(second)));
    assert_value_of(key, sizeof(key), second, sizeof(second));
}

static void test_cross_pair_remove_deletes_the_key_from_values(void)
{
    const uint8_t key[] = {0xA5U, 0x5AU};
    const uint8_t value[] = {1U, 2U, 3U};
    uint8_t buffer[VALUE_CAPACITY];
    size_t length = 0U;

    create_test_device();
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_CROSS_PAIR, true));
    struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_OK,
                      store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(KV_STATUS_OK, store.remove(store.context, key, sizeof(key)));
    TEST_ASSERT_EQUAL(KV_STATUS_NOT_FOUND,
                      store.get(store.context, key, sizeof(key), buffer, sizeof(buffer), &length));
    TEST_ASSERT_EQUAL(KV_STATUS_NOT_FOUND, store.remove(store.context, key, sizeof(key)));
}

static void test_cross_pair_keys_of_one_and_of_the_largest_length_round_trip(void)
{
    uint8_t key[LARGEST_KEY_BYTES + 1U];
    const uint8_t value[] = {7U};

    memset(key, 0x6BU, sizeof(key));
    create_test_device();
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_CROSS_PAIR, true));
    struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, store.put(store.context, key, 1U, value, sizeof(value)));
    assert_value_of(key, 1U, value, sizeof(value));
    TEST_ASSERT_EQUAL(KV_STATUS_OK,
                      store.put(store.context, key, LARGEST_KEY_BYTES, value, sizeof(value)));
    assert_value_of(key, LARGEST_KEY_BYTES, value, sizeof(value));
}

static void test_cross_pair_keys_of_no_length_and_one_past_the_largest_are_refused(void)
{
    uint8_t key[LARGEST_KEY_BYTES + 1U];
    const uint8_t value[] = {7U};
    uint8_t buffer[VALUE_CAPACITY];
    size_t length = 0U;

    memset(key, 0x6BU, sizeof(key));
    create_test_device();
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_CROSS_PAIR, true));
    struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT,
                      store.put(store.context, key, 0U, value, sizeof(value)));
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT,
                      store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT,
                      store.get(store.context, key, 0U, buffer, sizeof(buffer), &length));
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT,
                      store.get(store.context, key, sizeof(key), buffer, sizeof(buffer), &length));
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT, store.remove(store.context, key, 0U));
    TEST_ASSERT_EQUAL(KV_STATUS_INVALID_ARGUMENT, store.remove(store.context, key, sizeof(key)));
}

static void test_mount_in_the_cross_pair_mode_does_not_create_the_values_directory(void)
{
    create_test_device();
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_STAGED, true));
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_CROSS_PAIR, false));
    TEST_ASSERT_EQUAL_UINT(0U, flash_image_occurrences("values"));
}

/* A volume that the staged mode formatted has no `values`: the rename of the cross-pair put fails
 * with NOENT, which the adapter reports as NOT_FOUND, and the keys of the volume are unchanged. */
static void test_put_without_the_values_directory_reports_not_found_and_keeps_the_keys(void)
{
    const uint8_t old_key[] = {0x01U, 0x02U};
    const uint8_t new_key[] = {0x03U, 0x04U};
    const uint8_t old_value[] = {5U, 6U};
    const uint8_t new_value[] = {7U};
    uint8_t buffer[VALUE_CAPACITY];
    size_t length = 0U;

    create_test_device();
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_STAGED, true));
    struct kv_store store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_OK, store.put(store.context, old_key, sizeof(old_key), old_value,
                                              sizeof(old_value)));
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_CROSS_PAIR, false));
    store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_NOT_FOUND, store.put(store.context, new_key, sizeof(new_key),
                                                     new_value, sizeof(new_value)));
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_OK, open_store(LFS_KV_PUT_STAGED, false));
    assert_value_of(old_key, sizeof(old_key), old_value, sizeof(old_value));
    store = lfs_kv_as_store(test_adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_NOT_FOUND, store.get(store.context, new_key, sizeof(new_key),
                                                     buffer, sizeof(buffer), &length));
}

static void test_create_with_the_value_after_the_last_put_mode_is_rejected(void)
{
    const struct lfs_kv_geometry geometry = {.block_size_bytes = BLOCK_SIZE_BYTES,
                                             .block_count = BLOCK_COUNT,
                                             .read_size_bytes = UNIT_BYTES,
                                             .program_size_bytes = UNIT_BYTES};

    create_test_device();
    TEST_ASSERT_EQUAL(LFS_KV_STATUS_INVALID_ARGUMENT,
                      lfs_kv_create_with_put_mode(
                          test_device, &geometry,
                          /* NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange) */
                          (enum lfs_kv_put_mode)3, &test_adapter));
    TEST_ASSERT_NULL(test_adapter);
}

static void test_cross_pair_scan_target_has_its_name_and_puts_through_values(void)
{
    const uint8_t key[] = {0xA5U, 0x5AU};
    const uint8_t value[] = {1U, 2U, 3U};
    const struct scan_target *target = littlefs_cross_pair_scan_target();
    void *adapter = NULL;

    TEST_ASSERT_EQUAL_STRING("littlefs_cross_pair", target->name);
    create_test_device();
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK, target->create(test_device, &adapter));
    TEST_ASSERT_EQUAL(SCAN_STATUS_OK, target->format_and_mount(adapter));
    struct kv_store store = target->as_store(adapter);
    TEST_ASSERT_EQUAL(KV_STATUS_OK,
                      store.put(store.context, key, sizeof(key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_UINT(1U, flash_image_occurrences("values"));
    TEST_ASSERT_EQUAL_UINT(1U, flash_image_occurrences("ka55a"));
    target->destroy(adapter);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_format_in_the_cross_pair_mode_creates_the_values_directory);
    RUN_TEST(test_format_in_the_staged_mode_creates_no_values_directory);
    RUN_TEST(test_cross_pair_put_names_the_key_in_values_and_returns_it_from_get);
    RUN_TEST(test_cross_pair_put_replaces_the_value_of_a_key);
    RUN_TEST(test_cross_pair_remove_deletes_the_key_from_values);
    RUN_TEST(test_cross_pair_keys_of_one_and_of_the_largest_length_round_trip);
    RUN_TEST(test_cross_pair_keys_of_no_length_and_one_past_the_largest_are_refused);
    RUN_TEST(test_mount_in_the_cross_pair_mode_does_not_create_the_values_directory);
    RUN_TEST(test_put_without_the_values_directory_reports_not_found_and_keeps_the_keys);
    RUN_TEST(test_create_with_the_value_after_the_last_put_mode_is_rejected);
    RUN_TEST(test_cross_pair_scan_target_has_its_name_and_puts_through_values);
    return UNITY_END();
}
