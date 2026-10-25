#ifndef FLASH_DURABILITY_TEST_PARTITION_H
#define FLASH_DURABILITY_TEST_PARTITION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "unity.h"

/* One test of a Unity program: its function, its name and its line, as RUN_TEST records them. */
struct test_entry {
    UnityTestFunction function;
    const char *name;
    unsigned int line;
};

#define TEST_ENTRY(function) {function, #function, __LINE__}

/* Reports whether the test at index runs. With no arguments every test runs. With two arguments,
 * <part> and <parts>, the test runs when its index modulo <parts> is <part> - 1. The CTest entries
 * of a program each run one part, and together they run every test. */
static inline bool test_part_selected(int argc, char **argv, unsigned int index)
{
    unsigned long part = 0UL;
    unsigned long parts = 0UL;

    if (argc < 3) {
        return true;
    }
    part = strtoul(argv[1], NULL, 10);
    parts = strtoul(argv[2], NULL, 10);
    return part >= 1UL && parts > 0UL && (index % parts) == part - 1UL;
}

/* Runs the tests of the table that the arguments select, in table order. */
static inline void run_selected_tests(int argc, char **argv, const struct test_entry *tests,
                                      size_t count)
{
    for (size_t index = 0U; index < count; ++index) {
        if (test_part_selected(argc, argv, (unsigned int)index)) {
            UnityDefaultTestRun(tests[index].function, tests[index].name, (int)tests[index].line);
        }
    }
}

#endif /* FLASH_DURABILITY_TEST_PARTITION_H */
