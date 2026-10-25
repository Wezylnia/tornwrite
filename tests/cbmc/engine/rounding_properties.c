/* CBMC properties of the rounding of the engine's slots to the program unit (engine/src/format.c,
 * fkv_round_up). The reference is the definition of rounding up: the smallest multiple of the unit
 * that is not below the size, and SIZE_MAX when that multiple does not fit in size_t. The reference
 * is stated on the quotient and the remainder of the size, not on the code's own padding, so a
 * wrong padding or overflow test would not match it.
 *
 * Each property runs once for every program unit that the engine accepts (program_unit_is_supported
 * in engine/src/store.c). With a constant unit, the divisions of the reference and of the code are
 * shifts and masks, which the solver decides quickly. The size stays a symbolic 64-bit value. */
#include <stddef.h>
#include <stdint.h>

#include "../cbmc_intrinsics.h"
#include "format.h"

size_t nondet_size_t(void);

static void check_is_the_smallest_multiple_not_below(size_t unit)
{
    const size_t size = nondet_size_t();
    size_t expected = SIZE_MAX;

    __CPROVER_assume(unit >= 1U);
    /* The assumption above gives unit >= 1; the static analyzer does not read it. */
    /* NOLINTNEXTLINE(clang-analyzer-core.DivideZero) */
    const size_t quotient = size / unit;
    /* NOLINTNEXTLINE(clang-analyzer-core.DivideZero) */
    const size_t remainder = size % unit;
    if (remainder == 0U) {
        expected = size;
    } else if (quotient < SIZE_MAX / unit) {
        expected = (quotient + 1U) * unit;
    }
    __CPROVER_assert(fkv_round_up(size, unit) == expected,
                     "the rounding is the smallest multiple not below the size");
}

/* A size that is a multiple of the unit, and fits in size_t, is its own rounding. */
static void check_a_multiple_is_its_own_rounding(size_t unit)
{
    const size_t multiplier = nondet_size_t();

    __CPROVER_assume(unit >= 1U);
    /* The assumption above gives unit >= 1; the static analyzer does not read it. */
    /* NOLINTNEXTLINE(clang-analyzer-core.DivideZero) */
    __CPROVER_assume(multiplier <= SIZE_MAX / unit);
    __CPROVER_assert(fkv_round_up(multiplier * unit, unit) == multiplier * unit,
                     "a multiple of the unit is unchanged");
}

void rounding_properties_is_the_smallest_multiple_not_below_unit_1(void)
{
    check_is_the_smallest_multiple_not_below(1U);
}

void rounding_properties_is_the_smallest_multiple_not_below_unit_2(void)
{
    check_is_the_smallest_multiple_not_below(2U);
}

void rounding_properties_is_the_smallest_multiple_not_below_unit_4(void)
{
    check_is_the_smallest_multiple_not_below(4U);
}

void rounding_properties_is_the_smallest_multiple_not_below_unit_8(void)
{
    check_is_the_smallest_multiple_not_below(8U);
}

void rounding_properties_is_the_smallest_multiple_not_below_unit_16(void)
{
    check_is_the_smallest_multiple_not_below(16U);
}

void rounding_properties_is_the_smallest_multiple_not_below_unit_32(void)
{
    check_is_the_smallest_multiple_not_below(32U);
}

void rounding_properties_a_multiple_is_its_own_rounding_unit_1(void)
{
    check_a_multiple_is_its_own_rounding(1U);
}

void rounding_properties_a_multiple_is_its_own_rounding_unit_2(void)
{
    check_a_multiple_is_its_own_rounding(2U);
}

void rounding_properties_a_multiple_is_its_own_rounding_unit_4(void)
{
    check_a_multiple_is_its_own_rounding(4U);
}

void rounding_properties_a_multiple_is_its_own_rounding_unit_8(void)
{
    check_a_multiple_is_its_own_rounding(8U);
}

void rounding_properties_a_multiple_is_its_own_rounding_unit_16(void)
{
    check_a_multiple_is_its_own_rounding(16U);
}

void rounding_properties_a_multiple_is_its_own_rounding_unit_32(void)
{
    check_a_multiple_is_its_own_rounding(32U);
}
