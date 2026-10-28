#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <scan/scan.h>
#include <unity.h>

#include "residency.h"

void setUp(void)
{
}

void tearDown(void)
{
}

/* A new residency marks no sector of its four sectors. */
static void test_new_residency_marks_no_sector(void)
{
    struct scan_residency residency = {NULL, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_create(4U, &residency));
    for (size_t sector = 0U; sector < 4U; ++sector) {
        TEST_ASSERT_FALSE(scan_residency_is_marked(&residency, sector));
    }
    scan_residency_destroy(&residency);
}

/* Marking sector 2 of four sectors marks that sector and no other. */
static void test_mark_sets_only_the_given_sector(void)
{
    struct scan_residency residency = {NULL, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_create(4U, &residency));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_mark(&residency, 2U));
    TEST_ASSERT_FALSE(scan_residency_is_marked(&residency, 0U));
    TEST_ASSERT_FALSE(scan_residency_is_marked(&residency, 1U));
    TEST_ASSERT_TRUE(scan_residency_is_marked(&residency, 2U));
    TEST_ASSERT_FALSE(scan_residency_is_marked(&residency, 3U));
    scan_residency_destroy(&residency);
}

/* A sector index past the last sector is refused, and it is never marked. */
static void test_mark_refuses_a_sector_past_the_last_one(void)
{
    struct scan_residency residency = {NULL, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_create(4U, &residency));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_residency_mark(&residency, 4U));
    TEST_ASSERT_FALSE(scan_residency_is_marked(&residency, 4U));
    scan_residency_destroy(&residency);
}

/* Erasing sector 1 clears its mark and leaves the mark of sector 2. */
static void test_erase_clears_only_the_erased_sector(void)
{
    struct scan_residency residency = {NULL, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_create(4U, &residency));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_mark(&residency, 1U));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_mark(&residency, 2U));
    scan_residency_clear(&residency, 1U);
    TEST_ASSERT_FALSE(scan_residency_is_marked(&residency, 1U));
    TEST_ASSERT_TRUE(scan_residency_is_marked(&residency, 2U));
    scan_residency_destroy(&residency);
}

/* Erasing an unmarked sector changes no mark. */
static void test_erase_of_an_unmarked_sector_changes_nothing(void)
{
    struct scan_residency residency = {NULL, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_create(4U, &residency));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_mark(&residency, 2U));
    scan_residency_clear(&residency, 0U);
    TEST_ASSERT_TRUE(scan_residency_is_marked(&residency, 2U));
    scan_residency_destroy(&residency);
}

/* A marked sector that is erased needs a resident at its next filler put, and after that
 * resident is put it is marked again. */
static void test_erased_sector_takes_a_new_resident_at_its_next_filler(void)
{
    struct scan_residency residency = {NULL, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_create(4U, &residency));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_mark(&residency, 3U));
    TEST_ASSERT_FALSE(scan_residency_needs_resident(&residency, 3U));
    scan_residency_clear(&residency, 3U);
    TEST_ASSERT_TRUE(scan_residency_needs_resident(&residency, 3U));
    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_OK, scan_residency_mark(&residency, 3U));
    TEST_ASSERT_FALSE(scan_residency_needs_resident(&residency, 3U));
    scan_residency_destroy(&residency);
}

/* A residency of zero sectors is refused. */
static void test_create_refuses_zero_sectors(void)
{
    struct scan_residency residency = {NULL, 0U};

    TEST_ASSERT_EQUAL_INT(SCAN_STATUS_INVALID_ARGUMENT, scan_residency_create(0U, &residency));
}

/* Destroying a residency that was never created is allowed. */
static void test_destroy_accepts_an_empty_residency(void)
{
    struct scan_residency residency = {NULL, 0U};

    scan_residency_destroy(&residency);
    TEST_ASSERT_NULL(residency.marked);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_new_residency_marks_no_sector);
    RUN_TEST(test_mark_sets_only_the_given_sector);
    RUN_TEST(test_mark_refuses_a_sector_past_the_last_one);
    RUN_TEST(test_erase_clears_only_the_erased_sector);
    RUN_TEST(test_erase_of_an_unmarked_sector_changes_nothing);
    RUN_TEST(test_erased_sector_takes_a_new_resident_at_its_next_filler);
    RUN_TEST(test_create_refuses_zero_sectors);
    RUN_TEST(test_destroy_accepts_an_empty_residency);
    return UNITY_END();
}
