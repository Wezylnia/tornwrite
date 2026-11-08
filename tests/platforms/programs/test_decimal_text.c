#include <stdint.h>
#include <string.h>

#include <decimal_text.h>
#include <unity.h>

/* The decimal text of a uint32_t: its digits with no leading zero, and a terminating zero. The
 * expected texts are literal. */

void setUp(void)
{
}

void tearDown(void)
{
}

/* Formats value into a buffer that is filled with a letter first, so that every byte that the call
 * writes is seen. Returns the first character of the text. */
static const char *format_over_letters(uint32_t value, char text[DECIMAL_TEXT_BYTES])
{
    memset(text, 'x', DECIMAL_TEXT_BYTES);
    return decimal_text_format(value, text);
}

/* Zero is one digit, the smallest value of the text. */
static void test_decimal_text_format_writes_zero_as_one_digit(void)
{
    char text[DECIMAL_TEXT_BYTES];

    TEST_ASSERT_EQUAL_STRING("0", format_over_letters(0U, text));
}

/* Nine is the largest one-digit value and ten the smallest two-digit one. */
static void test_decimal_text_format_writes_nine_and_ten_with_their_digit_counts(void)
{
    char text[DECIMAL_TEXT_BYTES];

    TEST_ASSERT_EQUAL_STRING("9", format_over_letters(9U, text));
    TEST_ASSERT_EQUAL_STRING("10", format_over_letters(10U, text));
}

/* Ninety-nine is the largest two-digit value and one hundred the smallest three-digit one. */
static void test_decimal_text_format_writes_ninety_nine_and_one_hundred(void)
{
    char text[DECIMAL_TEXT_BYTES];

    TEST_ASSERT_EQUAL_STRING("99", format_over_letters(99U, text));
    TEST_ASSERT_EQUAL_STRING("100", format_over_letters(100U, text));
}

/* Nine hundred ninety-nine million nine hundred ninety-nine thousand nine hundred ninety-nine is
 * the largest nine-digit value, and one billion the smallest ten-digit one. */
static void test_decimal_text_format_writes_the_nine_and_ten_digit_boundary(void)
{
    char text[DECIMAL_TEXT_BYTES];

    TEST_ASSERT_EQUAL_STRING("999999999", format_over_letters(999999999U, text));
    TEST_ASSERT_EQUAL_STRING("1000000000", format_over_letters(1000000000U, text));
}

/* The largest uint32_t value has ten digits, the most that the buffer holds. */
static void test_decimal_text_format_writes_the_largest_uint32_value(void)
{
    char text[DECIMAL_TEXT_BYTES];

    TEST_ASSERT_EQUAL_STRING("4294967295", format_over_letters(UINT32_MAX, text));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_decimal_text_format_writes_zero_as_one_digit);
    RUN_TEST(test_decimal_text_format_writes_nine_and_ten_with_their_digit_counts);
    RUN_TEST(test_decimal_text_format_writes_ninety_nine_and_one_hundred);
    RUN_TEST(test_decimal_text_format_writes_the_nine_and_ten_digit_boundary);
    RUN_TEST(test_decimal_text_format_writes_the_largest_uint32_value);
    return UNITY_END();
}
