#ifndef INPUT_GENERATOR_H
#define INPUT_GENERATOR_H

#include <stdint.h>

/* A SplitMix64 generator for the inputs of generated-input tests. Its state is held by the caller,
 * so two generators with the same seed yield the same sequence on every run. The tests never draw
 * their inputs from the `choice` or `workload` modules. */
struct input_generator {
    uint64_t state;
};

/* Returns the next value of the sequence of `generator`. The state advances by the golden-ratio
 * increment and wraps at 2^64. */
static inline uint64_t input_generator_next(struct input_generator *generator)
{
    generator->state += UINT64_C(0x9E3779B97F4A7C15);
    uint64_t value = generator->state;
    value = (value ^ (value >> 30U)) * UINT64_C(0xBF58476D1CE4E5B9);
    value = (value ^ (value >> 27U)) * UINT64_C(0x94D049BB133111EB);
    return value ^ (value >> 31U);
}

/* Returns a value in [0, bound), drawn by rejection so that every value of the range is equally
 * likely. Returns 0 when `bound` is 0. */
static inline uint64_t input_generator_below(struct input_generator *generator, uint64_t bound)
{
    if (bound == 0U) {
        return 0U;
    }
    const uint64_t threshold = (UINT64_MAX - bound + 1U) % bound;
    for (;;) {
        const uint64_t value = input_generator_next(generator);
        if (value >= threshold) {
            return value % bound;
        }
    }
}

#endif
