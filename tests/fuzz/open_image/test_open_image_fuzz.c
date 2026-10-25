#include <stddef.h>
#include <stdint.h>

#include <unity.h>

#include "open_image_fuzz.h"
#include "open_image_run.h"

/* The entry point returns 0 for every input. Its abort on a lost put is reached only by an engine
 * that loses an acknowledged put, which the images that the tests can build do not produce; the
 * predicate that decides it is tested through open_image_put_is_lost. */

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_entry_returns_zero_for_each_seed_image(void)
{
    struct open_image_flash flash;

    for (size_t index = 0U; index < OPEN_IMAGE_SEED_COUNT; ++index) {
        const size_t length = open_image_build_seed(index, &flash);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, LLVMFuzzerTestOneInput(flash.bytes, length), "seed");
    }
}

static void test_entry_returns_zero_for_an_empty_input(void)
{
    const uint8_t unused = 0U;

    TEST_ASSERT_EQUAL_INT(0, LLVMFuzzerTestOneInput(&unused, 0U));
    TEST_ASSERT_EQUAL_INT(0, LLVMFuzzerTestOneInput(NULL, 0U));
}

static void test_entry_returns_zero_for_an_input_longer_than_the_image(void)
{
    static uint8_t bytes[OPEN_IMAGE_BYTES + 100U];

    TEST_ASSERT_EQUAL_INT(0, LLVMFuzzerTestOneInput(bytes, sizeof(bytes)));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_entry_returns_zero_for_each_seed_image);
    RUN_TEST(test_entry_returns_zero_for_an_empty_input);
    RUN_TEST(test_entry_returns_zero_for_an_input_longer_than_the_image);
    return UNITY_END();
}
