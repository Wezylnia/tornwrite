#ifndef FLASHKV_TESTS_ENGINE_FAILING_PORT_H
#define FLASHKV_TESTS_ENGINE_FAILING_PORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>

/* A test port that forwards every call to an inner port. It counts the calls of reads, programs and
 * erases together, and fails the call whose number, counted from one since the last reset, equals
 * fail_call_number. A failed call is not forwarded, so the flash keeps the effect of the calls
 * before it. Zero fails no call. Tests read `calls` to learn how many calls an operation makes. */
struct failing_port_state {
    struct fkv_flash_port inner;
    size_t calls;
    size_t fail_call_number;
};

/* Counts one call and tells whether that call is the failing one. */
static inline bool failing_port_call_fails(struct failing_port_state *state)
{
    ++state->calls;
    return state->calls == state->fail_call_number;
}

static inline enum fkv_port_status failing_port_read(void *context, size_t address_bytes,
                                                     uint8_t *buffer, size_t length_bytes)
{
    struct failing_port_state *state = context;
    if (failing_port_call_fails(state)) {
        return FKV_PORT_ERROR;
    }
    return state->inner.read(state->inner.context, address_bytes, buffer, length_bytes);
}

static inline enum fkv_port_status failing_port_program(void *context, size_t address_bytes,
                                                        const uint8_t *buffer, size_t length_bytes)
{
    struct failing_port_state *state = context;
    if (failing_port_call_fails(state)) {
        return FKV_PORT_ERROR;
    }
    return state->inner.program(state->inner.context, address_bytes, buffer, length_bytes);
}

static inline enum fkv_port_status failing_port_erase(void *context, size_t sector_index)
{
    struct failing_port_state *state = context;
    if (failing_port_call_fails(state)) {
        return FKV_PORT_ERROR;
    }
    return state->inner.erase(state->inner.context, sector_index);
}

/* Stores a copy of `inner` in `state`, clears the call count, and returns a port that forwards to
 * it through the counting functions. `state` must outlive the store that the port is given to. */
static inline struct fkv_flash_port failing_port_wrap(struct failing_port_state *state,
                                                      const struct fkv_flash_port *inner)
{
    state->inner = *inner;
    state->calls = 0U;
    state->fail_call_number = 0U;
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
