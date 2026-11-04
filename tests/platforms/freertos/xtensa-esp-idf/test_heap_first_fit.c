#include <stddef.h>
#include <stdint.h>

#include <heap_first_fit.h>
#include <unity.h>

/* The first-fit heap of the ESP32 FreeRTOS build, on a region of 256 bytes. The header of a block
 * is 8 bytes and the alignment is 8 bytes, so a request of n bytes takes a block of the next
 * multiple of 8 above n + 8, and a block of 16 bytes is the smallest one. The expected values are
 * derived from that. */

#define REGION_BYTES 256U

static _Alignas(HEAP_FIRST_FIT_ALIGN_BYTES) uint8_t region[REGION_BYTES];
static struct heap_first_fit heap;

static void heap_over_region(void)
{
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_init(&heap, region, REGION_BYTES));
}

void setUp(void)
{
}

void tearDown(void)
{
}

/* The region is aligned at its start, so a start one byte past an aligned address keeps only 15 of
 * its 16 bytes. */
void test_heap_init_rejects_region_below_minimum_block_size(void)
{
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_REGION_TOO_SMALL,
                          heap_first_fit_init(&heap, region, HEAP_FIRST_FIT_MIN_BLOCK_BYTES - 1U));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_REGION_TOO_SMALL,
                          heap_first_fit_init(&heap, region + 1, HEAP_FIRST_FIT_MIN_BLOCK_BYTES));
}

void test_heap_init_accepts_region_of_exact_minimum_block_size(void)
{
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK,
                          heap_first_fit_init(&heap, region, HEAP_FIRST_FIT_MIN_BLOCK_BYTES));
    TEST_ASSERT_EQUAL_size_t(HEAP_FIRST_FIT_MIN_BLOCK_BYTES, heap_first_fit_free_bytes(&heap));
}

void test_heap_init_rejects_region_above_uint32_bytes(void)
{
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_REGION_TOO_LARGE,
                          heap_first_fit_init(&heap, region, SIZE_MAX));
}

void test_heap_allocate_zero_bytes_returns_null(void)
{
    heap_over_region();
    TEST_ASSERT_NULL(heap_first_fit_allocate(&heap, 0U));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
}

/* A request of 248 bytes takes the whole region, and a request of 249 bytes needs 264. */
void test_heap_allocate_exact_free_bytes_succeeds_and_one_more_fails(void)
{
    heap_over_region();
    TEST_ASSERT_NULL(heap_first_fit_allocate(&heap, 249U));
    TEST_ASSERT_EQUAL_PTR(region + 8U, heap_first_fit_allocate(&heap, 248U));
    TEST_ASSERT_EQUAL_size_t(0U, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_NULL(heap_first_fit_allocate(&heap, 1U));
}

/* A request of 1 byte takes a block of 16 bytes at the start of the region, and the rest of the
 * region stays free. A request of 9 bytes takes a block of 24. */
void test_heap_allocate_returns_pointer_after_header_of_first_block(void)
{
    heap_over_region();
    TEST_ASSERT_EQUAL_PTR(region + 8U, heap_first_fit_allocate(&heap, 1U));
    TEST_ASSERT_EQUAL_size_t(240U, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_PTR(region + 16U + 8U, heap_first_fit_allocate(&heap, 9U));
    TEST_ASSERT_EQUAL_size_t(216U, heap_first_fit_free_bytes(&heap));
}

/* Three blocks of 16 bytes are at offsets 0, 16 and 32. Freeing the middle one, then the first one
 * and then the last one merges them with each other and with the rest of the region. */
void test_heap_free_merges_neighbours_into_whole_region(void)
{
    void *first;
    void *second;
    void *third;

    heap_over_region();
    first = heap_first_fit_allocate(&heap, 8U);
    second = heap_first_fit_allocate(&heap, 8U);
    third = heap_first_fit_allocate(&heap, 8U);
    TEST_ASSERT_EQUAL_PTR(region + 8U, first);
    TEST_ASSERT_EQUAL_PTR(region + 24U, second);
    TEST_ASSERT_EQUAL_PTR(region + 40U, third);
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, second));
    TEST_ASSERT_EQUAL_size_t(224U, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, first));
    TEST_ASSERT_EQUAL_size_t(240U, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, third));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_PTR(region + 8U, heap_first_fit_allocate(&heap, REGION_BYTES - 8U));
}

/* The lowest free count of the three allocations is 208, after the third one; freeing the blocks
 * does not raise the record. */
void test_heap_minimum_free_bytes_keeps_lowest_free_count(void)
{
    heap_over_region();
    (void)heap_first_fit_allocate(&heap, 8U);
    (void)heap_first_fit_allocate(&heap, 8U);
    (void)heap_first_fit_allocate(&heap, 8U);
    TEST_ASSERT_EQUAL_size_t(208U, heap_first_fit_minimum_free_bytes(&heap));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, region + 8U));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, region + 24U));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, region + 40U));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
    TEST_ASSERT_EQUAL_size_t(208U, heap_first_fit_minimum_free_bytes(&heap));
}

void test_heap_free_null_is_noop(void)
{
    heap_over_region();
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, NULL));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
}

/* The region starts at region + 0 and ends at region + 256. The first block's header is at region +
 * 0, so a pointer to it, which is region + 0, is outside the payloads. */
void test_heap_free_rejects_pointer_outside_region(void)
{
    heap_over_region();
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER, heap_first_fit_free(&heap, region));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER,
                          heap_first_fit_free(&heap, region + REGION_BYTES));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
}

void test_heap_free_rejects_misaligned_pointer(void)
{
    heap_over_region();
    TEST_ASSERT_NOT_NULL(heap_first_fit_allocate(&heap, 8U));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER,
                          heap_first_fit_free(&heap, region + 9U));
    TEST_ASSERT_EQUAL_size_t(240U, heap_first_fit_free_bytes(&heap));
}

/* A block that is free, such as the one left after a free, is refused, so a second free of the same
 * pointer changes nothing. */
void test_heap_free_rejects_pointer_to_block_that_is_not_allocated(void)
{
    void *pointer;

    heap_over_region();
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER,
                          heap_first_fit_free(&heap, region + 8U));
    pointer = heap_first_fit_allocate(&heap, 8U);
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_OK, heap_first_fit_free(&heap, pointer));
    TEST_ASSERT_EQUAL_INT(HEAP_FIRST_FIT_ERROR_BAD_POINTER, heap_first_fit_free(&heap, pointer));
    TEST_ASSERT_EQUAL_size_t(REGION_BYTES, heap_first_fit_free_bytes(&heap));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_heap_init_rejects_region_below_minimum_block_size);
    RUN_TEST(test_heap_init_accepts_region_of_exact_minimum_block_size);
    RUN_TEST(test_heap_init_rejects_region_above_uint32_bytes);
    RUN_TEST(test_heap_allocate_zero_bytes_returns_null);
    RUN_TEST(test_heap_allocate_exact_free_bytes_succeeds_and_one_more_fails);
    RUN_TEST(test_heap_allocate_returns_pointer_after_header_of_first_block);
    RUN_TEST(test_heap_free_merges_neighbours_into_whole_region);
    RUN_TEST(test_heap_minimum_free_bytes_keeps_lowest_free_count);
    RUN_TEST(test_heap_free_null_is_noop);
    RUN_TEST(test_heap_free_rejects_pointer_outside_region);
    RUN_TEST(test_heap_free_rejects_misaligned_pointer);
    RUN_TEST(test_heap_free_rejects_pointer_to_block_that_is_not_allocated);
    return UNITY_END();
}
