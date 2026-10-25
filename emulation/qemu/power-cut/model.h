#ifndef POWER_CUT_MODEL_H
#define POWER_CUT_MODEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The keys 'a' to 'i' of the power-cut workload, and what the store must hold for each. */
#define MODEL_KEY_COUNT   9U
#define MODEL_VALUE_BYTES 4U
/* A model state written as text needs at most this many bytes. */
#define MODEL_TEXT_BYTES 128U

struct model {
    bool present[MODEL_KEY_COUNT];
    uint8_t value[MODEL_KEY_COUNT][MODEL_VALUE_BYTES];
};

/* Empties the state: no key is present. */
void model_clear(struct model *state);

/* Sets key to the value of its round: each byte is the key plus the round plus the byte index. */
void model_put(struct model *state, uint8_t key, uint8_t round);

/* Removes key from the state. */
void model_delete(struct model *state, uint8_t key);

/* Writes the state as "a=<hex> ... i=<hex>", a dash for an absent key, to text. Returns the
 * length; text must hold MODEL_TEXT_BYTES bytes. */
size_t model_format(const struct model *state, char *text);

/* Appends a string and an unsigned decimal number to text at length; each returns the new
 * length. */
size_t model_append_text(char *text, size_t length, const char *source);
size_t model_append_decimal(char *text, size_t length, uint32_t value);

#endif /* POWER_CUT_MODEL_H */
