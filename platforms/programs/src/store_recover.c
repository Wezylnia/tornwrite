#include "store_recover.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>

/* The steps of the store-and-recover program. Each phase returns the name of its first step that
 * failed, or NULL when every step passed. */

#define KEY_COUNT 8U

/* The value of a key in a round: each byte depends on the key and on the round, so a value read
 * from the wrong record does not match. */
static void fill_value(uint8_t *value, uint8_t key, uint8_t round)
{
    for (size_t index = 0U; index < STORE_RECOVER_VALUE_BYTES; ++index) {
        value[index] = (uint8_t)(key + round + index);
    }
}

static bool value_matches(const uint8_t *read, const uint8_t *expected)
{
    for (size_t index = 0U; index < STORE_RECOVER_VALUE_BYTES; ++index) {
        if (read[index] != expected[index]) {
            return false;
        }
    }
    return true;
}

static bool holds_value(struct store_recover *program, const struct fkv_store *target, uint8_t key,
                        uint8_t round)
{
    size_t length = 0U;

    fill_value(program->value, key, round);
    return fkv_get(target, &key, 1U, program->read_value, sizeof(program->read_value), &length) ==
               FKV_OK &&
           length == STORE_RECOVER_VALUE_BYTES &&
           value_matches(program->read_value, program->value);
}

static bool lacks_key(struct store_recover *program, const struct fkv_store *target, uint8_t key)
{
    size_t length = 0U;

    return fkv_get(target, &key, 1U, program->read_value, sizeof(program->read_value), &length) ==
           FKV_NOT_FOUND;
}

/* Counts an acknowledged operation of the workload and passes the count to the acknowledge function
 * of the program, when it has one. */
static void acknowledge_operation(struct store_recover *program)
{
    program->operations_acknowledged += 1U;
    if (program->acknowledge != NULL) {
        program->acknowledge(program->operations_acknowledged);
    }
}

static bool put_value(struct store_recover *program, uint8_t key, uint8_t round)
{
    fill_value(program->value, key, round);
    if (fkv_put(&program->store, &key, 1U, program->value, STORE_RECOVER_VALUE_BYTES) != FKV_OK) {
        return false;
    }
    acknowledge_operation(program);
    return true;
}

static bool delete_key(struct store_recover *program, uint8_t key)
{
    if (fkv_delete(&program->store, &key, 1U) != FKV_OK) {
        return false;
    }
    acknowledge_operation(program);
    return true;
}

static bool reopen(struct store_recover *program, const struct fkv_flash_port *port)
{
    return fkv_close(&program->store) == FKV_OK && fkv_open(&program->store, port) == FKV_OK;
}

/* Erases the flash, formats it, writes the eight keys "a" to "h", reopens and reads them. */
static const char *write_and_reopen(struct store_recover *program,
                                    const struct fkv_flash_port *port)
{
    for (size_t sector = 0U; sector < port->sector_count; ++sector) {
        if (port->erase(port->context, sector) != FKV_PORT_OK) {
            return "erase";
        }
    }
    if (fkv_format(&program->store, port) != FKV_OK) {
        return "format";
    }
    for (uint8_t index = 0U; index < KEY_COUNT; ++index) {
        if (!put_value(program, (uint8_t)('a' + index), 1U)) {
            return "put";
        }
    }
    if (!reopen(program, port)) {
        return "reopen";
    }
    for (uint8_t index = 0U; index < KEY_COUNT; ++index) {
        if (!holds_value(program, &program->store, (uint8_t)('a' + index), 1U)) {
            return "read after reopen";
        }
    }
    return NULL;
}

/* Deletes "c", puts "i", reopens and checks both and an older key. */
static const char *delete_and_reopen(struct store_recover *program,
                                     const struct fkv_flash_port *port)
{
    if (!delete_key(program, (uint8_t)'c')) {
        return "delete";
    }
    if (!put_value(program, (uint8_t)'i', 2U)) {
        return "put after delete";
    }
    if (!reopen(program, port)) {
        return "second reopen";
    }
    if (!lacks_key(program, &program->store, (uint8_t)'c')) {
        return "deleted key after reopen";
    }
    if (!holds_value(program, &program->store, (uint8_t)'i', 2U)) {
        return "read of the new key after reopen";
    }
    if (!holds_value(program, &program->store, (uint8_t)'a', 1U)) {
        return "read of an older key after reopen";
    }
    return NULL;
}

/* Puts "z" and deletes "b" without closing the store, opens the flash with the second store, checks
 * the result and closes the second store. */
static const char *open_without_close(struct store_recover *program,
                                      const struct fkv_flash_port *port)
{
    const struct fkv_store *unsealed = &program->unsealed_store;

    if (!put_value(program, (uint8_t)'z', 3U)) {
        return "put before open without close";
    }
    if (!delete_key(program, (uint8_t)'b')) {
        return "delete before open without close";
    }
    if (fkv_open(&program->unsealed_store, port) != FKV_OK) {
        return "open without close";
    }
    if (!lacks_key(program, unsealed, (uint8_t)'b') ||
        !lacks_key(program, unsealed, (uint8_t)'c')) {
        return "deleted key after open without close";
    }
    if (!holds_value(program, unsealed, (uint8_t)'z', 3U)) {
        return "read of the put without close";
    }
    if (!holds_value(program, unsealed, (uint8_t)'i', 2U)) {
        return "read of a key put before the last close";
    }
    if (!holds_value(program, unsealed, (uint8_t)'a', 1U)) {
        return "read of an older key after open without close";
    }
    return fkv_close(&program->unsealed_store) == FKV_OK ? NULL : "close";
}

/* Returns "stack margin" when the program's margin check fails, and NULL when it passes or the
 * program has no check. */
static const char *check_stack_margin(const struct store_recover *program)
{
    if (program->has_stack_margin != NULL && !program->has_stack_margin()) {
        return "stack margin";
    }
    return NULL;
}

uint32_t store_recover_run(struct store_recover *program, const struct fkv_flash_port *port,
                           void (*print)(const char *text))
{
    const char *failed_step;

    program->operations_acknowledged = 0U;
    failed_step = write_and_reopen(program, port);

    if (failed_step == NULL) {
        failed_step = delete_and_reopen(program, port);
    }
    if (failed_step == NULL) {
        failed_step = open_without_close(program, port);
    }
    if (failed_step == NULL) {
        failed_step = check_stack_margin(program);
    }
    if (failed_step != NULL) {
        print("store-and-recover: FAIL ");
        print(failed_step);
        print("\n");
        return 1U;
    }
    print("store-and-recover: PASS\n");
    return 0U;
}

/* The keys of the workload by their index, and the key byte of each index. Keys "a" to "i" are the
 * indices 0 to 8, and "z" is the index 9. */
#define RECOVERY_KEY_COUNT 10U
static const uint8_t recovery_keys[RECOVERY_KEY_COUNT] = {'a', 'b', 'c', 'd', 'e',
                                                          'f', 'g', 'h', 'i', 'z'};

/* The logical operations of the workload, in the order that store_recover_run performs them. A put
 * stores the value of its round, and a delete removes the key. */
struct workload_step {
    bool is_put;
    uint8_t key_index;
    uint8_t round;
};

static const struct workload_step workload[STORE_RECOVER_OPERATION_COUNT] = {
    {true, 0U, 1U},  {true, 1U, 1U}, {true, 2U, 1U}, {true, 3U, 1U},
    {true, 4U, 1U},  {true, 5U, 1U}, {true, 6U, 1U}, {true, 7U, 1U},
    {false, 2U, 0U}, {true, 8U, 2U}, {true, 9U, 3U}, {false, 1U, 0U},
};

/* Returns true when the store holds the key with the index as the state says: the key with its
 * round when the state has it, and no key otherwise. */
static bool key_matches_state(struct store_recover *program, const struct fkv_store *target,
                              size_t index, bool present, uint8_t round)
{
    if (present) {
        return holds_value(program, target, recovery_keys[index], round);
    }
    return lacks_key(program, target, recovery_keys[index]);
}

/* Returns true when key is one of the keys of the workload and the state holds it. */
static bool is_present_state_key(const uint8_t *key, size_t key_length,
                                 const bool present[RECOVERY_KEY_COUNT])
{
    if (key_length != 1U) {
        return false;
    }
    for (size_t index = 0U; index < RECOVERY_KEY_COUNT; ++index) {
        if ((recovery_keys[index] == key[0]) && present[index]) {
            return true;
        }
    }
    return false;
}

/* Walks the live keys of the store and returns true when each of them is a key that the state
 * holds. A key of another name, or a key of the workload that the state does not hold, fails the
 * walk. */
static bool holds_only_state_keys(struct store_recover *program, const struct fkv_store *target,
                                  const bool present[RECOVERY_KEY_COUNT])
{
    struct fkv_iterator iterator;
    uint8_t key[FKV_MAX_KEY_BYTES] = {0U};
    size_t key_length = 0U;
    size_t value_length = 0U;

    if (fkv_iterator_begin_prefix(target, key, 0U, &iterator) != FKV_OK) {
        return false;
    }
    for (;;) {
        const enum fkv_status status =
            fkv_iterator_next(&iterator, key, sizeof(key), &key_length, program->read_value,
                              sizeof(program->read_value), &value_length);
        if (status == FKV_NOT_FOUND) {
            return true;
        }
        if ((status != FKV_OK) || !is_present_state_key(key, key_length, present)) {
            return false;
        }
    }
}

/* Returns true when the store holds exactly the state after the first operations of the workload.
 */
static bool holds_prefix(struct store_recover *program, const struct fkv_store *target,
                         uint32_t operations)
{
    bool present[RECOVERY_KEY_COUNT] = {false};
    uint8_t round_of[RECOVERY_KEY_COUNT] = {0U};

    for (uint32_t step = 0U; step < operations; ++step) {
        present[workload[step].key_index] = workload[step].is_put;
        round_of[workload[step].key_index] = workload[step].round;
    }
    for (size_t index = 0U; index < RECOVERY_KEY_COUNT; ++index) {
        if (!key_matches_state(program, target, index, present[index], round_of[index])) {
            return false;
        }
    }
    return holds_only_state_keys(program, target, present);
}

/* Writes the count only when the check passes and its close succeeds, so a failed check writes
 * nothing. */
uint32_t store_recover_check_prefix(struct store_recover *program,
                                    const struct fkv_flash_port *port, uint32_t *matched_operations)
{
    uint32_t status = 1U;
    uint32_t matched = 0U;

    if (fkv_open(&program->store, port) != FKV_OK) {
        return 1U;
    }
    for (uint32_t operations = 0U; operations <= STORE_RECOVER_OPERATION_COUNT; ++operations) {
        if (holds_prefix(program, &program->store, operations)) {
            matched = operations;
            status = 0U;
            break;
        }
    }
    if (fkv_close(&program->store) != FKV_OK) {
        return 1U;
    }
    if (status == 0U) {
        *matched_operations = matched;
    }
    return status;
}
