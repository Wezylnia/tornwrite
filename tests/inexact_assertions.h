#ifndef INEXACT_ASSERTIONS_H
#define INEXACT_ASSERTIONS_H

#include <stdint.h>

#include <unity.h>

/* The two inexact forms that a test may use: a class counter of a generated or seeded loop, above
 * zero, and a documented invariant checked on each case of such a loop. The assertions step of
 * scripts/check.sh does not count their uses. */

/* A class counter of a generated or seeded loop is above zero. */
#define ASSERT_CLASS_REACHED(count) TEST_ASSERT_GREATER_THAN_UINT64(0U, (uint64_t)(count))

/* A documented invariant, checked on each case of a loop over generated or enumerated cases. The
 * message names the seed or the case index of the case that failed. */
#define ASSERT_INVARIANT(condition, message) TEST_ASSERT_TRUE_MESSAGE((condition), (message))

#endif
