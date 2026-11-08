#include <stddef.h>

#include <stack_margin.h>
#include <unity.h>

/* The margin rule of the FreeRTOS programs: a task keeps its margin when a quarter of its stack,
 * rounded down, stays free. The expected values are literal. */

void setUp(void)
{
}

void tearDown(void)
{
}

/* A stack of 16384 bytes keeps its margin with 4096 bytes free, a quarter of it. */
static void test_stack_margin_holds_at_exactly_a_quarter_of_the_stack(void)
{
    TEST_ASSERT_TRUE(stack_margin_holds(4096U, 16384U));
}

/* One byte less than a quarter of a 16384-byte stack fails the margin. */
static void test_stack_margin_fails_one_byte_below_a_quarter_of_the_stack(void)
{
    TEST_ASSERT_FALSE(stack_margin_holds(4095U, 16384U));
}

/* A stack that is entirely free keeps its margin. */
static void test_stack_margin_holds_when_the_whole_stack_is_free(void)
{
    TEST_ASSERT_TRUE(stack_margin_holds(16384U, 16384U));
}

/* A stack with no free byte fails the margin. */
static void test_stack_margin_fails_when_no_stack_is_free(void)
{
    TEST_ASSERT_FALSE(stack_margin_holds(0U, 16384U));
}

/* The quarter of a seven-byte stack rounds down to one byte. */
static void test_stack_margin_rounds_the_quarter_of_a_stack_down(void)
{
    TEST_ASSERT_TRUE(stack_margin_holds(1U, 7U));
    TEST_ASSERT_FALSE(stack_margin_holds(0U, 7U));
}

/* The store task's 16384-byte stack peaks at 2232 bytes on the ESP32 board, which leaves 14152
 * bytes free. */
static void test_stack_margin_holds_at_the_measured_peak_of_the_store_task(void)
{
    TEST_ASSERT_TRUE(stack_margin_holds(14152U, 16384U));
}

/* A 2560-byte stack that peaks at 2232 bytes leaves 328 bytes free, under its quarter of 640. */
static void test_stack_margin_fails_for_a_2560_byte_stack_at_the_measured_peak(void)
{
    TEST_ASSERT_FALSE(stack_margin_holds(328U, 2560U));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_stack_margin_holds_at_exactly_a_quarter_of_the_stack);
    RUN_TEST(test_stack_margin_fails_one_byte_below_a_quarter_of_the_stack);
    RUN_TEST(test_stack_margin_holds_when_the_whole_stack_is_free);
    RUN_TEST(test_stack_margin_fails_when_no_stack_is_free);
    RUN_TEST(test_stack_margin_rounds_the_quarter_of_a_stack_down);
    RUN_TEST(test_stack_margin_holds_at_the_measured_peak_of_the_store_task);
    RUN_TEST(test_stack_margin_fails_for_a_2560_byte_stack_at_the_measured_peak);
    return UNITY_END();
}
