#ifndef FLASHKV_TESTS_ENGINE_FAILING_PORT_H
#define FLASHKV_TESTS_ENGINE_FAILING_PORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>

/* A test port that forwards every call to an inner port. It counts the calls of reads, programs and
 * erases together in `calls`, and each kind of call with the bytes it asks for in `cost`, failed
 * calls included. It fails the call whose number, counted from one since the last reset, equals
 * fail_call_number, every call from fail_from_call_number on, every erase or program of
 * failing_sector, and every program of a sector whose index is below programs_fail_below_sector. A
 * failed call is not forwarded, so the flash keeps the effect of the calls before it. Zero numbers
 * and FAILING_PORT_NO_SECTOR fail no call. Tests read `calls` and `cost` to learn how much flash
 * work an operation does. */
#define FAILING_PORT_NO_SECTOR SIZE_MAX

struct failing_port_state {
    struct fkv_flash_port inner;
    size_t calls;
    struct fkv_operation_cost cost;
    size_t fail_call_number;
    size_t fail_from_call_number;
    size_t failing_sector;
    size_t programs_fail_below_sector;
};

/* Counts one call and tells whether that call fails by its number. */
static inline bool failing_port_call_fails(struct failing_port_state *state)
{
    ++state->calls;
    return state->calls == state->fail_call_number ||
           (state->fail_from_call_number != 0U && state->calls >= state->fail_from_call_number);
}

static inline enum fkv_port_status failing_port_read(void *context, size_t address_bytes,
                                                     uint8_t *buffer, size_t length_bytes)
{
    struct failing_port_state *state = context;
    state->cost.read_count += 1U;
    state->cost.read_bytes += length_bytes;
    if (failing_port_call_fails(state)) {
        return FKV_PORT_ERROR;
    }
    return state->inner.read(state->inner.context, address_bytes, buffer, length_bytes);
}

static inline enum fkv_port_status failing_port_program(void *context, size_t address_bytes,
                                                        const uint8_t *buffer, size_t length_bytes)
{
    struct failing_port_state *state = context;
    state->cost.program_count += 1U;
    state->cost.program_bytes += length_bytes;
    const bool fails = failing_port_call_fails(state);
    const size_t sector = address_bytes / state->inner.sector_size_bytes;
    if (fails || sector == state->failing_sector || sector < state->programs_fail_below_sector) {
        return FKV_PORT_ERROR;
    }
    return state->inner.program(state->inner.context, address_bytes, buffer, length_bytes);
}

static inline enum fkv_port_status failing_port_erase(void *context, size_t sector_index)
{
    struct failing_port_state *state = context;
    state->cost.erase_count += 1U;
    const bool fails = failing_port_call_fails(state);
    if (fails || sector_index == state->failing_sector) {
        return FKV_PORT_ERROR;
    }
    return state->inner.erase(state->inner.context, sector_index);
}

/* Clears the call count and the cost. */
static inline void failing_port_clear_counts(struct failing_port_state *state)
{
    static const struct fkv_operation_cost no_cost = {0U, 0U, 0U, 0U, 0U};

    state->calls = 0U;
    state->cost = no_cost;
}

/* Stores a copy of `inner` in `state`, clears the counts and every failure, and returns a port that
 * forwards to it through the counting functions. `state` must outlive the store that the port is
 * given to. */
static inline struct fkv_flash_port failing_port_wrap(struct failing_port_state *state,
                                                      const struct fkv_flash_port *inner)
{
    state->inner = *inner;
    failing_port_clear_counts(state);
    state->fail_call_number = 0U;
    state->fail_from_call_number = 0U;
    state->failing_sector = FAILING_PORT_NO_SECTOR;
    state->programs_fail_below_sector = 0U;
    const struct fkv_flash_port port = {.context = state,
                                        .sector_size_bytes = inner->sector_size_bytes,
                                        .sector_count = inner->sector_count,
                                        .program_unit_bytes = inner->program_unit_bytes,
                                        .read = failing_port_read,
                                        .program = failing_port_program,
                                        .erase = failing_port_erase};
    return port;
}

#endif
