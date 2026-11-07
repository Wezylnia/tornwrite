#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>
#include <flashkv/flashkv.h>
#include <flashkv/lock_port.h>
#include <shared_store_checks.h>
#include <task.h>

#include "board.h"

/* The shared-store program: three tasks share one store, opened with fkv_open_shared and the mutex
 * of freertos_lock_create.
 *
 * - The sensor task, at the lowest priority, is the writer. It puts SHARED_STORE_RECORD_COUNT
 *   records under the keys "r0" to "r7" in turn, record i under key i mod 8, and after every fourth
 *   record it commits a transaction that sets "setting-a" and "setting-b" to the same version.
 * - The settings task takes a snapshot every two ticks.
 * - The control task, at the highest priority, gets the newest record every tick.
 *
 * The checks of the values and snapshots that the readers see are in platforms/programs, in
 * shared_store_checks.c. When the writer is done, the readers stop; the program closes the store,
 * opens it again and checks it. It checks that the reads include reads made while a write was in
 * progress, and prints the pass line. Its counts are bounds, not exact values:
 * run-freertos-store.sh runs QEMU without icount, so the interleaving of the tasks is not fixed. */

#define SENSOR_TASK_STACK_WORDS 2048U
#define READER_TASK_STACK_WORDS 512U
#define SENSOR_TASK_PRIORITY    1U
#define SETTINGS_TASK_PRIORITY  2U
#define CONTROL_TASK_PRIORITY   3U
#define CONTROL_PERIOD_TICKS    1U
#define SETTINGS_PERIOD_TICKS   2U
#define WAIT_TICKS              1U
#define DECIMAL_DIGITS          10U
#define DECIMAL_BASE            10U

static struct fkv_store store;
static struct fkv_store reopened_store;
static struct fkv_flash_port port;
static struct fkv_lock_port lock;
static struct fkv_snapshot snapshot;
static struct shared_store_progress progress;

static volatile bool writing;
static volatile bool store_ready;
static volatile bool writer_done;
static volatile bool control_stopped;
static volatile bool settings_stopped;

/* The counts of the readers. */
static uint32_t control_reads;
static uint32_t control_reads_during_writes;
static uint32_t settings_snapshots;
static uint32_t settings_snapshots_during_writes;

static void fail(const char *step)
{
    console_put_string("shared-store-tasks: FAIL ");
    console_put_string(step);
    console_put_string("\n");
    semihosting_exit(1U);
}

/* Ends the run with the failed step, when the check of a reader or of the writer failed. */
static void check_step(const char *failed_step)
{
    if (failed_step != NULL) {
        fail(failed_step);
    }
}

static void put_record(uint32_t sequence)
{
    uint8_t key[SHARED_STORE_RECORD_KEY_BYTES];
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];

    shared_store_record_key(sequence, key);
    shared_store_record_value(sequence, value);
    progress.records_started = sequence + 1U;
    writing = true;
    if (fkv_put(&store, key, sizeof(key), value, sizeof(value)) != FKV_OK) {
        fail("put of a record");
    }
    writing = false;
    progress.records_acknowledged = sequence + 1U;
}

static void commit_settings(uint32_t version)
{
    uint8_t value[SHARED_STORE_SETTING_VALUE_BYTES];

    shared_store_setting_value(version, value);
    progress.versions_started = version;
    writing = true;
    if (fkv_transaction_begin(&store) != FKV_OK ||
        fkv_transaction_put(&store, (const uint8_t *)SHARED_STORE_SETTING_A_KEY,
                            SHARED_STORE_SETTING_KEY_BYTES, value, sizeof(value)) != FKV_OK ||
        fkv_transaction_put(&store, (const uint8_t *)SHARED_STORE_SETTING_B_KEY,
                            SHARED_STORE_SETTING_KEY_BYTES, value, sizeof(value)) != FKV_OK ||
        fkv_transaction_commit(&store) != FKV_OK) {
        fail("commit of the settings");
    }
    writing = false;
    progress.versions_acknowledged = version;
}

/* Erases the flash, formats the store with version 0 of the settings, and opens it for the readers.
 */
static void open_store(void)
{
    port = board_flash_port();
    for (size_t sector = 0U; sector < port.sector_count; ++sector) {
        if (port.erase(port.context, sector) != FKV_PORT_OK) {
            fail("erase");
        }
    }
    if (fkv_format(&store, &port) != FKV_OK) {
        fail("format");
    }
    commit_settings(0U);
    if (fkv_close(&store) != FKV_OK || fkv_open_shared(&store, &port, &lock) != FKV_OK) {
        fail("open for the readers");
    }
}

static void control_task(void *parameters)
{
    (void)parameters;
    while (!store_ready) {
        vTaskDelay(WAIT_TICKS);
    }
    while (!writer_done) {
        const uint32_t acknowledged = progress.records_acknowledged;
        const bool during_write = writing;

        if (acknowledged > 0U) {
            check_step(shared_store_read_newest_record(&store, acknowledged - 1U, &progress));
            control_reads += 1U;
            control_reads_during_writes += during_write ? 1U : 0U;
        }
        vTaskDelay(CONTROL_PERIOD_TICKS);
    }
    control_stopped = true;
    vTaskDelete(NULL);
}

static void settings_task(void *parameters)
{
    (void)parameters;
    while (!store_ready) {
        vTaskDelay(WAIT_TICKS);
    }
    while (!writer_done) {
        const bool during_write = writing;

        check_step(shared_store_read_snapshot(&store, &snapshot, &progress));
        settings_snapshots += 1U;
        settings_snapshots_during_writes += during_write ? 1U : 0U;
        vTaskDelay(SETTINGS_PERIOD_TICKS);
    }
    settings_stopped = true;
    vTaskDelete(NULL);
}

static void put_count(const char *label, uint32_t count)
{
    char digits[DECIMAL_DIGITS + 1U];
    size_t position = DECIMAL_DIGITS;
    uint32_t rest = count;

    digits[position] = '\0';
    do {
        position -= 1U;
        digits[position] = (char)('0' + (rest % DECIMAL_BASE));
        rest /= DECIMAL_BASE;
    } while (rest > 0U);
    console_put_string(label);
    console_put_string(&digits[position]);
}

static void report_and_exit(void)
{
    put_count("shared-store-tasks: control reads ", control_reads);
    put_count(", during writes ", control_reads_during_writes);
    put_count("; settings snapshots ", settings_snapshots);
    put_count(", during writes ", settings_snapshots_during_writes);
    console_put_string("\n");
    if (control_reads_during_writes == 0U || settings_snapshots_during_writes == 0U) {
        fail("no read during a write");
    }
    console_put_string("shared-store-tasks: PASS\n");
    semihosting_exit(0U);
}

static void sensor_task(void *parameters)
{
    (void)parameters;
    open_store();
    store_ready = true;
    for (uint32_t sequence = 0U; sequence < SHARED_STORE_RECORD_COUNT; ++sequence) {
        put_record(sequence);
        if ((sequence + 1U) % SHARED_STORE_RECORDS_PER_VERSION == 0U) {
            commit_settings((sequence + 1U) / SHARED_STORE_RECORDS_PER_VERSION);
        }
    }
    writer_done = true;
    while (!control_stopped || !settings_stopped) {
        vTaskDelay(WAIT_TICKS);
    }
    if (fkv_close(&store) != FKV_OK) {
        fail("close");
    }
    check_step(shared_store_check_reopened(&reopened_store, &port, SHARED_STORE_RECORD_COUNT));
    report_and_exit();
}

/* Creates the mutex of the store and the three tasks, then starts the scheduler. The scheduler does
 * not return; if it does, the run ends as a failure. */
int main(void)
{
    console_init();
    if (!freertos_lock_create(&lock)) {
        fail("mutex");
    }
    if (xTaskCreate(sensor_task, "sensor", SENSOR_TASK_STACK_WORDS, NULL, SENSOR_TASK_PRIORITY,
                    NULL) != pdPASS ||
        xTaskCreate(settings_task, "settings", READER_TASK_STACK_WORDS, NULL,
                    SETTINGS_TASK_PRIORITY, NULL) != pdPASS ||
        xTaskCreate(control_task, "control", READER_TASK_STACK_WORDS, NULL, CONTROL_TASK_PRIORITY,
                    NULL) != pdPASS) {
        fail("task");
    }
    vTaskStartScheduler();
    fail("scheduler");
    return 0;
}
