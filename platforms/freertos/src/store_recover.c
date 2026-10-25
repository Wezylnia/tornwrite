#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>
#include <flashkv/flashkv.h>
#include <task.h>

#include "board.h"

/* The store-and-recover program: it writes eight keys, closes the store, opens it again and checks
 * every value, then deletes one key, adds one, closes, opens again and checks the result. It runs
 * in a task of the FreeRTOS scheduler, and it ends the run with the pass line and status 0, or with
 * the name of the failed step and another status. */

#define KEY_COUNT   8U
#define VALUE_BYTES 64U

static struct fkv_store store;
static struct fkv_flash_port port;
static uint8_t value[VALUE_BYTES];
static uint8_t read_value[VALUE_BYTES];

/* The value of a key in a round: each byte depends on the key and on the round, so a value read
 * from the wrong record does not match. */
static void fill_value(uint8_t key, uint8_t round)
{
    for (size_t index = 0U; index < VALUE_BYTES; ++index) {
        value[index] = (uint8_t)(key + round + index);
    }
}

static void fail(const char *step)
{
    console_put_string("store and recover: FAIL ");
    console_put_string(step);
    console_put_string("\n");
    semihosting_exit(1U);
}

/* Returns whether the read value holds the same bytes as the expected value. */
static bool value_matches(const uint8_t *read, const uint8_t *expected)
{
    for (size_t index = 0U; index < VALUE_BYTES; ++index) {
        if (read[index] != expected[index]) {
            return false;
        }
    }
    return true;
}

static void expect_value(uint8_t key, uint8_t round, const char *step)
{
    size_t length = 0U;

    fill_value(key, round);
    if (fkv_get(&store, &key, 1U, read_value, sizeof(read_value), &length) != FKV_OK ||
        length != VALUE_BYTES || !value_matches(read_value, value)) {
        fail(step);
    }
}

static void expect_absent(uint8_t key, const char *step)
{
    size_t length = 0U;

    if (fkv_get(&store, &key, 1U, read_value, sizeof(read_value), &length) != FKV_NOT_FOUND) {
        fail(step);
    }
}

static void put_value(uint8_t key, uint8_t round, const char *step)
{
    fill_value(key, round);
    if (fkv_put(&store, &key, 1U, value, VALUE_BYTES) != FKV_OK) {
        fail(step);
    }
}

static void run_store_and_recover(void)
{
    uint8_t key = 0U;

    ram_nor_erase_all();
    port = ram_nor_port();
    if (fkv_format(&store, &port) != FKV_OK) {
        fail("format");
    }
    for (uint8_t index = 0U; index < KEY_COUNT; ++index) {
        put_value((uint8_t)('a' + index), 1U, "put");
    }
    if (fkv_close(&store) != FKV_OK || fkv_open(&store, &port) != FKV_OK) {
        fail("reopen");
    }
    for (uint8_t index = 0U; index < KEY_COUNT; ++index) {
        expect_value((uint8_t)('a' + index), 1U, "read after reopen");
    }
    key = (uint8_t)'c';
    if (fkv_delete(&store, &key, 1U) != FKV_OK) {
        fail("delete");
    }
    put_value((uint8_t)'i', 2U, "put after delete");
    if (fkv_close(&store) != FKV_OK || fkv_open(&store, &port) != FKV_OK) {
        fail("second reopen");
    }
    expect_absent((uint8_t)'c', "deleted key after reopen");
    expect_value((uint8_t)'i', 2U, "read of the new key after reopen");
    expect_value((uint8_t)'a', 1U, "read of an older key after reopen");
    if (fkv_close(&store) != FKV_OK) {
        fail("close");
    }
    console_put_string("store and recover: PASS\n");
    semihosting_exit(0U);
}

void store_task(void *parameters)
{
    (void)parameters;
    run_store_and_recover();
    for (;;) {
    }
}
