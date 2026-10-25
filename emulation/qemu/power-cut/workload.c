/* The power-cut workload. It formats the store on the file flash, then applies a fixed sequence of
 * puts and deletes, and closes and opens the store again after every REOPEN_INTERVAL operations.
 * Before each operation it logs the state that the operation leads to, and after the operation it
 * logs the acknowledgement, to log.txt. A power cut stops the program at an instruction; the log
 * then holds the states that the recovery program may find, which check_recovered.py checks. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>

#include "board.h"
#include "file_flash.h"
#include "model.h"

#define LOG_LINE_BYTES  (MODEL_TEXT_BYTES + 32U)
#define OPERATION_COUNT 300U
#define REOPEN_INTERVAL 100U
/* Operation number index works on the key 'a' plus index times KEY_STRIDE, modulo MODEL_KEY_COUNT,
 * so that every key is used. It deletes its key when index + 1 is a multiple of DELETE_PERIOD and
 * the key is present; otherwise it puts the key. */
#define KEY_STRIDE    5U
#define DELETE_PERIOD 7U

static struct fkv_store store;
static struct fkv_flash_port port;
static struct model state;
static uint32_t log_handle;

static void write_log(const char *line, size_t length)
{
    (void)host_file_write(log_handle, (const uint8_t *)line, length);
}

/* Writes "state <count> <model>", the state after count operations. */
static void write_state(uint32_t count)
{
    char line[LOG_LINE_BYTES];
    size_t length = 0U;

    length = model_append_text(line, length, "state ");
    length = model_append_decimal(line, length, count);
    line[length] = ' ';
    length++;
    length += model_format(&state, &line[length]);
    line[length] = '\n';
    length++;
    write_log(line, length);
}

/* Writes "ack <count>", the acknowledgement of operation count. */
static void write_ack(uint32_t count)
{
    char line[32];
    size_t length = 0U;

    length = model_append_text(line, length, "ack ");
    length = model_append_decimal(line, length, count);
    line[length] = '\n';
    length++;
    write_log(line, length);
}

/* Writes "error <step>" and ends the run as a failure. */
static void fail(const char *step)
{
    char line[64];
    size_t length = 0U;

    length = model_append_text(line, length, "error ");
    length = model_append_text(line, length, step);
    line[length] = '\n';
    length++;
    write_log(line, length);
    semihosting_exit(1U);
}

/* Closes the store and opens it again, so that the operations after it run on a reopened store.
 * Ends the run as a failure when either call fails. */
static void reopen_store(void)
{
    if (fkv_close(&store) != FKV_OK || fkv_open(&store, &port) != FKV_OK) {
        fail("reopen");
    }
}

/* Applies operation number index to the state and the store. It logs the state that the operation
 * leads to before the store call, and the acknowledgement after it. */
static void apply_operation(uint32_t index)
{
    uint8_t key = (uint8_t)('a' + ((index * KEY_STRIDE) % MODEL_KEY_COUNT));
    uint8_t round = (uint8_t)(index / MODEL_KEY_COUNT);
    size_t slot = (size_t)(key - (uint8_t)'a');
    bool is_delete = state.present[slot] && (((index + 1U) % DELETE_PERIOD) == 0U);

    if (is_delete) {
        model_delete(&state, key);
        write_state(index + 1U);
        if (fkv_delete(&store, &key, 1U) != FKV_OK) {
            fail("delete");
        }
    } else {
        model_put(&state, key, round);
        write_state(index + 1U);
        if (fkv_put(&store, &key, 1U, state.value[slot], MODEL_VALUE_BYTES) != FKV_OK) {
            fail("put");
        }
    }
    write_ack(index + 1U);
}

int main(void)
{
    uint32_t index = 0U;

    if (file_flash_open() != 0 || host_file_create("log.txt", &log_handle) != 0) {
        semihosting_exit(1U);
    }
    port = file_flash_port();
    model_clear(&state);
    if (fkv_format(&store, &port) != FKV_OK) {
        fail("format");
    }
    write_state(0U);
    for (index = 0U; index < OPERATION_COUNT; index++) {
        apply_operation(index);
        if ((index + 1U) % REOPEN_INTERVAL == 0U) {
            reopen_store();
        }
    }
    if (fkv_close(&store) != FKV_OK) {
        fail("close");
    }
    semihosting_exit(0U);
}
