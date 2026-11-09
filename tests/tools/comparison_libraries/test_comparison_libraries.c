#include <stddef.h>
#include <stdint.h>

#include <flashkv_kv/scan_target.h>
#include <littlefs_kv/scan_target.h>
#include <spiffs_kv/scan_target.h>
#include <unity.h>

#include "comparison_libraries.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* The comparison names its nine libraries: the seven of the cross-library report, the SPIFFS
 * configuration whose mounts run SPIFFS_check, and the LittleFS configuration whose puts run in
 * place. Each name finds an entry with the same name. */
static void test_every_comparison_library_is_listed_under_its_name(void)
{
    static const char *const names[] = {"littlefs",     "littlefs_in_place", "flashdb",    "spiffs",
                                        "spiffs_check", "flashkv",           "zephyr_nvs", "zms",
                                        "esp_idf_nvs"};

    for (size_t index = 0U; index < sizeof(names) / sizeof(names[0]); ++index) {
        const struct comparison_library_entry *entry = comparison_libraries_find(names[index]);

        TEST_ASSERT_NOT_NULL(entry);
        TEST_ASSERT_EQUAL_STRING(names[index], entry->name);
    }
}

/* The SPIFFS configuration with the check runs the spiffs_check target and declares no key limit,
 * as the default SPIFFS configuration does. */
static void test_spiffs_check_runs_its_target_with_no_key_limit(void)
{
    const struct comparison_library_entry *entry = comparison_libraries_find("spiffs_check");

    TEST_ASSERT_NOT_NULL(entry);
    TEST_ASSERT_EQUAL_PTR(spiffs_check_scan_target(), entry->target());
    TEST_ASSERT_EQUAL_UINT32(0U, comparison_libraries_key_limit(entry));
}

/* The default SPIFFS configuration keeps its own target, so the check does not replace it. */
static void test_default_spiffs_keeps_its_own_target(void)
{
    const struct comparison_library_entry *entry = comparison_libraries_find("spiffs");

    TEST_ASSERT_NOT_NULL(entry);
    TEST_ASSERT_EQUAL_PTR(spiffs_scan_target(), entry->target());
    TEST_ASSERT_EQUAL_UINT32(0U, comparison_libraries_key_limit(entry));
}

/* The LittleFS configuration whose puts run in place runs its target and declares no key limit,
 * as the default LittleFS configuration does. */
static void test_littlefs_in_place_runs_its_target_with_no_key_limit(void)
{
    const struct comparison_library_entry *entry = comparison_libraries_find("littlefs_in_place");

    TEST_ASSERT_NOT_NULL(entry);
    TEST_ASSERT_EQUAL_PTR(littlefs_in_place_scan_target(), entry->target());
    TEST_ASSERT_EQUAL_UINT32(0U, comparison_libraries_key_limit(entry));
}

/* flashkv's scan target declares the key limit of its engine, which is 32 keys. The comparison
 * reads the limit from that target and does not hold a copy of it. */
static void test_flashkv_declares_the_key_limit_of_its_engine(void)
{
    const struct comparison_library_entry *entry = comparison_libraries_find("flashkv");

    TEST_ASSERT_NOT_NULL(entry);
    TEST_ASSERT_EQUAL_UINT32(32U, flashkv_scan_target()->key_limit);
    TEST_ASSERT_EQUAL_UINT32(flashkv_scan_target()->key_limit,
                             comparison_libraries_key_limit(entry));
}

/* Names that are not libraries of the comparison find no entry: a prefix, another case, a name of
 * a scan target that is not compared, and the empty name. */
static void test_names_that_are_not_comparison_libraries_find_no_entry(void)
{
    TEST_ASSERT_NULL(comparison_libraries_find(""));
    TEST_ASSERT_NULL(comparison_libraries_find("spiffs_"));
    TEST_ASSERT_NULL(comparison_libraries_find("SPIFFS"));
    TEST_ASSERT_NULL(comparison_libraries_find("scan"));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_every_comparison_library_is_listed_under_its_name);
    RUN_TEST(test_spiffs_check_runs_its_target_with_no_key_limit);
    RUN_TEST(test_default_spiffs_keeps_its_own_target);
    RUN_TEST(test_littlefs_in_place_runs_its_target_with_no_key_limit);
    RUN_TEST(test_flashkv_declares_the_key_limit_of_its_engine);
    RUN_TEST(test_names_that_are_not_comparison_libraries_find_no_entry);
    return UNITY_END();
}
