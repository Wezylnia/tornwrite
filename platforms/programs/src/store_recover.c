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

static bool put_value(struct store_recover *program, uint8_t key, uint8_t round)
{
    fill_value(program->value, key, round);
    return fkv_put(&program->store, &key, 1U, program->value, STORE_RECOVER_VALUE_BYTES) == FKV_OK;
}

static bool delete_key(struct store_recover *program, uint8_t key)
{
    return fkv_delete(&program->store, &key, 1U) == FKV_OK;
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

uint32_t store_recover_run(struct store_recover *program, const struct fkv_flash_port *port,
                           void (*print)(const char *text))
{
    const char *failed_step = write_and_reopen(program, port);

    if (failed_step == NULL) {
        failed_step = delete_and_reopen(program, port);
    }
    if (failed_step == NULL) {
        failed_step = open_without_close(program, port);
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
