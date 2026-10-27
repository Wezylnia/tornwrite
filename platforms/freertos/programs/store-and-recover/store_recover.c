#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>
#include <flashkv/flashkv.h>
#include <task.h>

#include "board.h"

/* The store-and-recover program: it writes eight keys, closes the store, opens it again and checks
 * every value, then deletes one key, adds one, closes, opens again and checks the result. Then it
 * deletes one key and adds one more without closing the store, and opens the flash with a second
 * store, so the log of the flash is not sealed. The second store checks the result. It runs in a
 * task of the FreeRTOS scheduler, and it ends the run with the pass line and status 0, or with the
 * name of the failed step and another status. */

#define KEY_COUNT   8U
#define VALUE_BYTES 64U
/* The stack of the store task, in words, and its priority. */
#define STORE_TASK_STACK_WORDS 2048U
#define STORE_TASK_PRIORITY    2U

static struct fkv_store store;
static struct fkv_store unsealed_store;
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
    console_put_string("store-and-recover: FAIL ");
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

static void expect_value(const struct fkv_store *target, uint8_t key, uint8_t round,
                         const char *step)
{
    size_t length = 0U;

    fill_value(key, round);
    if (fkv_get(target, &key, 1U, read_value, sizeof(read_value), &length) != FKV_OK ||
        length != VALUE_BYTES || !value_matches(read_value, value)) {
        fail(step);
    }
}

static void expect_absent(const struct fkv_store *target, uint8_t key, const char *step)
{
    size_t length = 0U;

    if (fkv_get(target, &key, 1U, read_value, sizeof(read_value), &length) != FKV_NOT_FOUND) {
        fail(step);
    }
}

static void put_value(struct fkv_store *target, uint8_t key, uint8_t round, const char *step)
{
    fill_value(key, round);
    if (fkv_put(target, &key, 1U, value, VALUE_BYTES) != FKV_OK) {
        fail(step);
    }
}

/* Erases every sector of the port, so the store is formatted on an erased flash. */
static void erase_flash(void)
{
    for (size_t sector = 0U; sector < port.sector_count; ++sector) {
        if (port.erase(port.context, sector) != FKV_PORT_OK) {
            fail("erase");
        }
    }
}

static void run_store_and_recover(void)
{
    uint8_t key = 0U;

    port = board_flash_port();
    erase_flash();
    if (fkv_format(&store, &port) != FKV_OK) {
        fail("format");
    }
    for (uint8_t index = 0U; index < KEY_COUNT; ++index) {
        put_value(&store, (uint8_t)('a' + index), 1U, "put");
    }
    if (fkv_close(&store) != FKV_OK || fkv_open(&store, &port) != FKV_OK) {
        fail("reopen");
    }
    for (uint8_t index = 0U; index < KEY_COUNT; ++index) {
        expect_value(&store, (uint8_t)('a' + index), 1U, "read after reopen");
    }
    key = (uint8_t)'c';
    if (fkv_delete(&store, &key, 1U) != FKV_OK) {
        fail("delete");
    }
    put_value(&store, (uint8_t)'i', 2U, "put after delete");
    if (fkv_close(&store) != FKV_OK || fkv_open(&store, &port) != FKV_OK) {
        fail("second reopen");
    }
    expect_absent(&store, (uint8_t)'c', "deleted key after reopen");
    expect_value(&store, (uint8_t)'i', 2U, "read of the new key after reopen");
    expect_value(&store, (uint8_t)'a', 1U, "read of an older key after reopen");

    put_value(&store, (uint8_t)'z', 3U, "put before open without close");
    key = (uint8_t)'b';
    if (fkv_delete(&store, &key, 1U) != FKV_OK) {
        fail("delete before open without close");
    }
    if (fkv_open(&unsealed_store, &port) != FKV_OK) {
        fail("open without close");
    }
    expect_absent(&unsealed_store, (uint8_t)'b', "deleted key after open without close");
    expect_absent(&unsealed_store, (uint8_t)'c', "deleted key after open without close");
    expect_value(&unsealed_store, (uint8_t)'z', 3U, "read of the put without close");
    expect_value(&unsealed_store, (uint8_t)'i', 2U, "read of a key put before the last close");
    expect_value(&unsealed_store, (uint8_t)'a', 1U,
                 "read of an older key after open without close");
    if (fkv_close(&unsealed_store) != FKV_OK) {
        fail("close");
    }
    console_put_string("store-and-recover: PASS\n");
    semihosting_exit(0U);
}

static void store_task(void *parameters)
{
    (void)parameters;
    run_store_and_recover();
    for (;;) {
    }
}

/* Starts the console and the store task, then the scheduler. The scheduler does not return; if it
 * does, the run ends as a failure. */
int main(void)
{
    console_init();
    if (xTaskCreate(store_task, "store", STORE_TASK_STACK_WORDS, NULL, STORE_TASK_PRIORITY, NULL) !=
        pdPASS) {
        fail("task");
    }
    vTaskStartScheduler();
    fail("scheduler");
    return 0;
}
