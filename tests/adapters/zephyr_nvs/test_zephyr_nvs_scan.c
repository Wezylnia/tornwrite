#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <flashsim/flashsim.h>
#include <kvapi/kvapi.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <unity.h>
#include <zephyr_nvs_kv/scan_target.h>

/* Returns how many times `needle` occurs in the whole stream. The stream must fit the buffer, which
 * the test asserts, so no record can be missed by truncation. */
static size_t count_occurrences(FILE *stream, const char *needle)
{
    static char buffer[1U << 23];
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_END));
    const long size = ftell(stream);
    TEST_ASSERT_TRUE(size >= 0L && (size_t)size < sizeof(buffer));
    TEST_ASSERT_EQUAL_INT(0, fseek(stream, 0L, SEEK_SET));
    const size_t length = fread(buffer, 1U, (size_t)size, stream);
    TEST_ASSERT_EQUAL_UINT(length, (size_t)size);
    buffer[length] = '\0';
    size_t occurrences = 0U;
    for (const char *found = strstr(buffer, needle); found != NULL;
         found = strstr(found + strlen(needle), needle)) {
        ++occurrences;
    }
    return occurrences;
}

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_scan_target_is_named_zephyr_nvs(void)
{
    TEST_ASSERT_EQUAL_STRING("zephyr_nvs", zephyr_nvs_scan_target()->name);
}

static void test_scan_target_supports_only_the_flash_layout(void)
{
    const struct scan_target *target = zephyr_nvs_scan_target();
    const struct fsim_geometry supported_layout = {.sector_size_bytes = 4096U,
                                                   .sector_count = 16U,
                                                   .read_unit_bytes = 1U,
                                                   .program_unit_bytes = 1U};
    const struct fsim_geometry other_sector_count = {.sector_size_bytes = 4096U,
                                                     .sector_count = 8U,
                                                     .read_unit_bytes = 1U,
                                                     .program_unit_bytes = 1U};
    const struct fsim_geometry word_program = {.sector_size_bytes = 4096U,
                                               .sector_count = 16U,
                                               .read_unit_bytes = 1U,
                                               .program_unit_bytes = 16U};
    TEST_ASSERT_TRUE(target->supports_geometry(&supported_layout));
    TEST_ASSERT_FALSE(target->supports_geometry(&other_sector_count));
    TEST_ASSERT_FALSE(target->supports_geometry(&word_program));
}

/* Creates and formats the target's store on a fresh simulated device with the flash layout. */
static void create_formatted_target(struct fsim_device **device_out, void **adapter_out)
{
    const struct fsim_geometry layout = {.sector_size_bytes = 4096U,
                                         .sector_count = 16U,
                                         .read_unit_bytes = 1U,
                                         .program_unit_bytes = 1U};
    const struct scan_target *target = zephyr_nvs_scan_target();
    TEST_ASSERT_EQUAL_INT(FSIM_STATUS_OK,
                          fsim_device_create(&layout, &fsim_profile_generic_nor, device_out));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->create(*device_out, adapter_out));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, target->format_and_mount(*adapter_out));
}

/* NVS addresses an entry by the low sixteen bits of its key, so keys that differ only in their two
 * high bytes name the same entry. */
static void test_store_addresses_an_entry_by_the_low_sixteen_bits_of_its_key(void)
{
    static const uint8_t first_key[] = {0x18U, 0x10U, 0x00U, 0x00U};
    static const uint8_t second_key[] = {0x18U, 0x10U, 0x34U, 0x12U};
    static const uint8_t value[] = {0xA5U, 0x5AU};
    uint8_t output[sizeof(value)] = {0U};
    size_t output_length = 0U;
    struct fsim_device *device = NULL;
    void *adapter = NULL;

    create_formatted_target(&device, &adapter);
    const struct kv_store store = zephyr_nvs_scan_target()->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_OK, store.put(store.context, first_key, sizeof(first_key), value, sizeof(value)));
    TEST_ASSERT_EQUAL_INT(KV_STATUS_OK, store.get(store.context, second_key, sizeof(second_key),
                                                  output, sizeof(output), &output_length));
    TEST_ASSERT_EQUAL_UINT(sizeof(value), output_length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(value, output, sizeof(value));
    zephyr_nvs_scan_target()->destroy(adapter);
    fsim_device_destroy(device);
}

/* NVS reserves the id 0xFFFF, so a key whose low sixteen bits are 0xFFFF is refused. */
static void test_store_refuses_a_key_whose_low_sixteen_bits_are_the_reserved_id(void)
{
    static const uint8_t reserved_key[] = {0xFFU, 0xFFU, 0x00U, 0x00U};
    static const uint8_t value[] = {0x01U};
    struct fsim_device *device = NULL;
    void *adapter = NULL;

    create_formatted_target(&device, &adapter);
    const struct kv_store store = zephyr_nvs_scan_target()->as_store(adapter);
    TEST_ASSERT_EQUAL_INT(
        KV_STATUS_INVALID_ARGUMENT,
        store.put(store.context, reserved_key, sizeof(reserved_key), value, sizeof(value)));
    zephyr_nvs_scan_target()->destroy(adapter);
    fsim_device_destroy(device);
}

/* Pins the campaign result for seed 0x20261018. The update makes 5 flash operations, which give 10
 * clean cuts; with 2 torn programs, 1 weak-sector case and 1 nested recovery case, the campaign
 * writes 14 records. Its one violation is the weak-sector case at cut 1606. The case marks every
 * sector weak, so it is a stress case, and its violation is recorded and never a library bug: the
 * committed state differs from the expected one after an accepted update. */
static void test_campaign_finds_only_the_weak_sector_stress_case(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 4096U,
                           .sector_count = 16U,
                           .read_unit_bytes = 1U,
                           .program_unit_bytes = 1U},
        .workload_seed = UINT64_C(0x20261018),
    };
    struct scan_summary summary = {0};
    FILE *output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    const enum scan_status status =
        scan_run_campaign(zephyr_nvs_scan_target(), &config, output, &summary);
    const size_t weak_sector_records = count_occurrences(output, "\"fault_model\":\"weak_sector\"");
    const size_t weak_sector_cut_records =
        count_occurrences(output, "\"cut_operation_index\":1606,\"fault_model\":\"weak_sector\"");
    const size_t committed_state_violations =
        count_occurrences(output, "\"violation_rule\":\"confirmed_write_missing\"");
    // cppcheck-suppress nullPointerOutOfResources
    TEST_ASSERT_EQUAL_INT(0, fclose(output));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, status);
    TEST_ASSERT_EQUAL_UINT64(14U, summary.record_count);
    TEST_ASSERT_EQUAL_UINT64(1U, summary.violation_count);
    TEST_ASSERT_EQUAL_UINT(1U, weak_sector_records);
    TEST_ASSERT_EQUAL_UINT(1U, weak_sector_cut_records);
    TEST_ASSERT_EQUAL_UINT(1U, committed_state_violations);
}

/* The Zephyr NVS update, preloaded with filler puts, reaches an erase at a filler count within the
 * cap. A preloaded campaign of this target then writes its records. */
static void test_preload_plan_of_zephyr_nvs_reaches_an_erase_within_the_cap(void)
{
    const struct scan_config config = {
        .flash_geometry = {.sector_size_bytes = 4096U,
                           .sector_count = 16U,
                           .read_unit_bytes = 1U,
                           .program_unit_bytes = 1U},
        .workload_seed = UINT64_C(0x20261018),
        .preload_before_update = true,
    };
    struct scan_preload_plan plan = {false, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK,
                          scan_plan_preload(zephyr_nvs_scan_target(), &config, &plan));
    TEST_ASSERT_TRUE(plan.reached);
    TEST_ASSERT_TRUE(plan.filler_put_count <= SCAN_PRELOAD_MAX_FILLER_PUTS);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_preload_plan_of_zephyr_nvs_reaches_an_erase_within_the_cap);
    RUN_TEST(test_scan_target_is_named_zephyr_nvs);
    RUN_TEST(test_scan_target_supports_only_the_flash_layout);
    RUN_TEST(test_store_addresses_an_entry_by_the_low_sixteen_bits_of_its_key);
    RUN_TEST(test_store_refuses_a_key_whose_low_sixteen_bits_are_the_reserved_id);
    RUN_TEST(test_campaign_finds_only_the_weak_sector_stress_case);
    return UNITY_END();
}
