/* Tests of scripts/footprint/heap_wrap.c: the counters that the link-time allocation wrappers keep,
 * read through footprint_heap_peak_bytes and footprint_heap_peak_allocations, and the attributed
 * counters of the heap scopes, read through footprint_heap_attributed_peak_bytes and
 * footprint_heap_attributed_peak_allocations. The test program
 * supplies the functions that the wrappers forward to, so the wrappers run on the host without the
 * linker's --wrap option.
 *
 * Not reached: an allocation that the real allocator refuses. The wrapper then returns NULL and
 * leaves the counters unchanged, but the host allocator cannot be made to fail from this test. */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "heap_wrap.h"
#include "unity.h"

/* The linker's --wrap option names the wrappers and their forwards, so these names are fixed. */
// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
void *__real_malloc(size_t size)
{
    return malloc(size);
}

void *__real_calloc(size_t count, size_t size)
{
    return calloc(count, size);
}

void __real_free(void *pointer)
{
    free(pointer);
}

// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)

void setUp(void)
{
    footprint_heap_reset();
}

void tearDown(void)
{
}

static void test_malloc_peak_is_the_sum_of_the_live_requests(void)
{
    void *first = __wrap_malloc(10U);
    void *second = __wrap_malloc(8U);

    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_NOT_NULL(second);
    TEST_ASSERT_EQUAL_UINT64(18U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(2U, footprint_heap_peak_allocations());

    __wrap_free(first);
    __wrap_free(second);
}

static void test_peak_keeps_its_value_after_a_free(void)
{
    void *block = __wrap_malloc(12U);
    void *smaller;

    __wrap_free(block);
    smaller = __wrap_malloc(4U);

    TEST_ASSERT_EQUAL_UINT64(12U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_peak_allocations());

    __wrap_free(smaller);
}

static void test_zero_length_malloc_returns_a_block_and_counts_no_bytes(void)
{
    void *block = __wrap_malloc(0U);

    TEST_ASSERT_NOT_NULL(block);
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_peak_allocations());

    __wrap_free(block);
}

static void test_malloc_refuses_a_size_whose_header_overflows(void)
{
    TEST_ASSERT_NULL(__wrap_malloc(SIZE_MAX));
    TEST_ASSERT_NULL(__wrap_malloc(SIZE_MAX - 15U));

    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_allocations());
}

static void test_calloc_zeroes_count_times_size_bytes(void)
{
    static const unsigned char zeros[12] = {0};
    unsigned char *block = __wrap_calloc(3U, 4U);

    TEST_ASSERT_NOT_NULL(block);
    TEST_ASSERT_EQUAL_MEMORY(zeros, block, 12U);
    TEST_ASSERT_EQUAL_UINT64(12U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_peak_allocations());

    __wrap_free(block);
}

static void test_calloc_refuses_a_product_that_overflows(void)
{
    TEST_ASSERT_NULL(__wrap_calloc(SIZE_MAX, 2U));
    TEST_ASSERT_NULL(__wrap_calloc((SIZE_MAX / 2U) + 1U, 2U));

    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_allocations());
}

static void test_realloc_of_null_allocates_the_new_size(void)
{
    unsigned char *block = __wrap_realloc(NULL, 6U);

    TEST_ASSERT_NOT_NULL(block);
    TEST_ASSERT_EQUAL_UINT64(6U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_peak_allocations());

    __wrap_free(block);
}

static void test_realloc_to_zero_frees_the_block(void)
{
    void *block = __wrap_malloc(6U);
    void *next;

    TEST_ASSERT_NULL(__wrap_realloc(block, 0U));
    next = __wrap_malloc(2U);

    TEST_ASSERT_EQUAL_UINT64(6U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_peak_allocations());

    __wrap_free(next);
}

static void test_realloc_keeps_the_bytes_and_counts_both_blocks_while_moving(void)
{
    static const unsigned char prefix[4] = {'a', 'b', 'c', 'd'};
    unsigned char *block = __wrap_malloc(4U);
    unsigned char *grown;

    TEST_ASSERT_NOT_NULL(block);
    memcpy(block, prefix, 4U);
    grown = __wrap_realloc(block, 12U);

    TEST_ASSERT_NOT_NULL(grown);
    TEST_ASSERT_EQUAL_MEMORY(prefix, grown, 4U);
    TEST_ASSERT_EQUAL_UINT64(16U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(2U, footprint_heap_peak_allocations());

    __wrap_free(grown);
}

static void test_free_of_null_changes_no_counter(void)
{
    void *block = __wrap_malloc(3U);
    void *next;

    __wrap_free(NULL);
    next = __wrap_malloc(2U);

    TEST_ASSERT_EQUAL_UINT64(5U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(2U, footprint_heap_peak_allocations());

    __wrap_free(next);
    __wrap_free(block);
}

static void test_operator_new_and_delete_count_like_malloc_and_free(void)
{
    void *object = __wrap__Znwm(5U);

    TEST_ASSERT_NOT_NULL(object);
    TEST_ASSERT_EQUAL_UINT64(5U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_peak_allocations());

    __wrap__ZdlPv(object);
    footprint_heap_reset();
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_allocations());
}

static void test_array_operator_new_and_delete_count_like_malloc_and_free(void)
{
    void *array = __wrap__Znam(7U);

    TEST_ASSERT_NOT_NULL(array);
    TEST_ASSERT_EQUAL_UINT64(7U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_peak_allocations());

    __wrap__ZdaPv(array);
    footprint_heap_reset();
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_allocations());
}

static void test_nothrow_operator_new_and_sized_delete_count_like_malloc_and_free(void)
{
    const int nothrow_tag = 0; /* stands for std::nothrow, which the wrapper does not read */
    void *object = __wrap__ZnwmRKSt9nothrow_t(6U, &nothrow_tag);

    TEST_ASSERT_NOT_NULL(object);
    TEST_ASSERT_EQUAL_UINT64(6U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_peak_allocations());

    __wrap__ZdlPvm(object, 6U);
    footprint_heap_reset();
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_allocations());
}

static void test_nothrow_array_operator_new_and_sized_array_delete_count_like_malloc_and_free(void)
{
    const int nothrow_tag = 0; /* stands for std::nothrow, which the wrapper does not read */
    void *array = __wrap__ZnamRKSt9nothrow_t(11U, &nothrow_tag);

    TEST_ASSERT_NOT_NULL(array);
    TEST_ASSERT_EQUAL_UINT64(11U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_peak_allocations());

    __wrap__ZdaPvm(array, 11U);
    footprint_heap_reset();
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_allocations());
}

static void test_reset_starts_the_peak_at_the_live_bytes(void)
{
    void *block = __wrap_malloc(9U);

    footprint_heap_reset();

    TEST_ASSERT_EQUAL_UINT64(9U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_peak_allocations());

    __wrap_free(block);
    footprint_heap_reset();

    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_peak_allocations());
}

static void test_allocations_outside_a_scope_are_not_attributed(void)
{
    void *outside = __wrap_malloc(10U);
    void *inside;

    footprint_heap_enter();
    inside = __wrap_malloc(4U);
    footprint_heap_leave();

    TEST_ASSERT_EQUAL_UINT64(4U, footprint_heap_attributed_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_attributed_peak_allocations());
    TEST_ASSERT_EQUAL_UINT64(14U, footprint_heap_peak_bytes());

    __wrap_free(inside);
    __wrap_free(outside);
}

static void test_attributed_peak_follows_the_live_attributed_blocks(void)
{
    void *first;
    void *second;

    footprint_heap_enter();
    first = __wrap_malloc(8U);
    footprint_heap_leave();
    second = __wrap_malloc(3U);
    __wrap_free(first);
    footprint_heap_enter();
    first = __wrap_malloc(5U);
    footprint_heap_leave();

    TEST_ASSERT_EQUAL_UINT64(8U, footprint_heap_attributed_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_attributed_peak_allocations());

    __wrap_free(first);
    __wrap_free(second);
}

static void test_releasing_an_unattributed_block_inside_a_scope_keeps_the_attributed_count(void)
{
    void *outside = __wrap_malloc(6U);
    void *inside;

    footprint_heap_enter();
    __wrap_free(outside);
    inside = __wrap_malloc(2U);
    footprint_heap_leave();

    TEST_ASSERT_EQUAL_UINT64(2U, footprint_heap_attributed_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_attributed_peak_allocations());

    __wrap_free(inside);
}

static void test_nested_scopes_attribute_their_blocks_to_the_outer_scope(void)
{
    void *inner;
    void *outer;

    footprint_heap_enter();
    footprint_heap_enter();
    inner = __wrap_malloc(2U);
    footprint_heap_leave();
    outer = __wrap_malloc(3U);
    footprint_heap_leave();

    TEST_ASSERT_EQUAL_UINT64(5U, footprint_heap_attributed_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(2U, footprint_heap_attributed_peak_allocations());

    __wrap_free(outer);
    __wrap_free(inner);
}

static void test_attributed_realloc_counts_both_blocks_while_moving(void)
{
    void *block;
    void *grown;

    footprint_heap_enter();
    block = __wrap_malloc(4U);
    grown = __wrap_realloc(block, 12U);
    footprint_heap_leave();

    TEST_ASSERT_NOT_NULL(grown);
    TEST_ASSERT_EQUAL_UINT64(16U, footprint_heap_attributed_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(2U, footprint_heap_attributed_peak_allocations());

    __wrap_free(grown);
}

static void test_reset_starts_the_attributed_peak_at_the_attributed_live_bytes(void)
{
    void *block;

    footprint_heap_enter();
    block = __wrap_malloc(7U);
    footprint_heap_leave();
    footprint_heap_reset();

    TEST_ASSERT_EQUAL_UINT64(7U, footprint_heap_attributed_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(1U, footprint_heap_attributed_peak_allocations());

    __wrap_free(block);
    footprint_heap_reset();

    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_attributed_peak_bytes());
    TEST_ASSERT_EQUAL_UINT64(0U, footprint_heap_attributed_peak_allocations());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_malloc_peak_is_the_sum_of_the_live_requests);
    RUN_TEST(test_peak_keeps_its_value_after_a_free);
    RUN_TEST(test_zero_length_malloc_returns_a_block_and_counts_no_bytes);
    RUN_TEST(test_malloc_refuses_a_size_whose_header_overflows);
    RUN_TEST(test_calloc_zeroes_count_times_size_bytes);
    RUN_TEST(test_calloc_refuses_a_product_that_overflows);
    RUN_TEST(test_realloc_of_null_allocates_the_new_size);
    RUN_TEST(test_realloc_to_zero_frees_the_block);
    RUN_TEST(test_realloc_keeps_the_bytes_and_counts_both_blocks_while_moving);
    RUN_TEST(test_free_of_null_changes_no_counter);
    RUN_TEST(test_operator_new_and_delete_count_like_malloc_and_free);
    RUN_TEST(test_array_operator_new_and_delete_count_like_malloc_and_free);
    RUN_TEST(test_nothrow_operator_new_and_sized_delete_count_like_malloc_and_free);
    RUN_TEST(test_nothrow_array_operator_new_and_sized_array_delete_count_like_malloc_and_free);
    RUN_TEST(test_reset_starts_the_peak_at_the_live_bytes);
    RUN_TEST(test_allocations_outside_a_scope_are_not_attributed);
    RUN_TEST(test_attributed_peak_follows_the_live_attributed_blocks);
    RUN_TEST(test_releasing_an_unattributed_block_inside_a_scope_keeps_the_attributed_count);
    RUN_TEST(test_nested_scopes_attribute_their_blocks_to_the_outer_scope);
    RUN_TEST(test_attributed_realloc_counts_both_blocks_while_moving);
    RUN_TEST(test_reset_starts_the_attributed_peak_at_the_attributed_live_bytes);
    return UNITY_END();
}
