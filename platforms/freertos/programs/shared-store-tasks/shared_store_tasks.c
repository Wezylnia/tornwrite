#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <FreeRTOS.h>
#include <flashkv/flashkv.h>
#include <flashkv/lock_port.h>
#include <task.h>

#include "board.h"

/* The shared-store program: three tasks share one store, opened with fkv_open_shared and the mutex
 * of freertos_lock_create.
 *
 * - The sensor task, at the lowest priority, is the writer. It puts RECORD_COUNT records under the
 *   keys "r0" to "r7" in turn, record i under key i mod 8, and after every fourth record it commits
 * a transaction that sets "setting-a" and "setting-b" to the same version.
 * - The settings task takes a snapshot every two ticks.
 * - The control task, at the highest priority, gets the newest record every tick.
 *
 * Every value that a reader sees is checked against the progress counters of the writer. A record
 * carries its sequence number and a check word, sits under the key of its sequence, is no older
 * than the newest record acknowledged before the read, and was started before the read ended. A
 * snapshot holds one state of the store: the two settings hold one version, each key holds the last
 * record of its key up to the newest record of the snapshot, and the version is the one of that
 * record. A snapshot also holds the newest record acknowledged before it was taken, or a newer one.
 * When the writer is done, the readers stop; the program closes the store, opens it again with
 * fkv_open and checks the last record of each key and both settings. It checks that the reads
 * include reads made while a write was in progress, and prints the pass line. Its counts are
 * bounds, not exact values: run-freertos-store.sh runs QEMU without icount, so the interleaving of
 * the tasks is not fixed. */

#define RECORD_COUNT       6000U
#define RECORD_KEY_COUNT   8U
#define RECORD_KEY_BYTES   2U
#define RECORD_VALUE_BYTES 8U
/* The check word of record i is i times this odd constant, modulo 2 to the 32. */
#define RECORD_CHECK_MULTIPLIER 2654435761U
#define RECORDS_PER_VERSION     4U
#define SETTING_KEY_BYTES       9U
#define SETTING_VALUE_BYTES     4U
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
#define BITS_PER_BYTE           8U

static struct fkv_store store;
static struct fkv_store reopened_store;
static struct fkv_flash_port port;
static struct fkv_lock_port lock;
static struct fkv_snapshot snapshot;

/* The progress of the writer. Each counter is written by the sensor task alone, in one aligned
 * 32-bit store, and read by the readers. */
static volatile uint32_t records_started;
static volatile uint32_t records_acknowledged;
static volatile uint32_t versions_started;
static volatile uint32_t versions_acknowledged;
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

static const uint8_t record_prefix = (uint8_t)'r';

static const uint8_t *setting_a(void)
{
    return (const uint8_t *)"setting-a";
}

static const uint8_t *setting_b(void)
{
    return (const uint8_t *)"setting-b";
}

static void fail(const char *step)
{
    console_put_string("shared-store-tasks: FAIL ");
    console_put_string(step);
    console_put_string("\n");
    semihosting_exit(1U);
}

static void store_u32(uint8_t *bytes, uint32_t value)
{
    for (size_t index = 0U; index < sizeof(value); ++index) {
        bytes[index] = (uint8_t)(value >> (BITS_PER_BYTE * index));
    }
}

static uint32_t load_u32(const uint8_t *bytes)
{
    uint32_t value = 0U;

    for (size_t index = 0U; index < sizeof(value); ++index) {
        value |= (uint32_t)bytes[index] << (BITS_PER_BYTE * index);
    }
    return value;
}

/* The key of record sequence: "r" and the digit of sequence mod 8. */
static void record_key(uint32_t sequence, uint8_t *key)
{
    key[0] = record_prefix;
    key[1] = (uint8_t)('0' + (sequence % RECORD_KEY_COUNT));
}

/* The newest record up to newest that sits under key key_index, which newest must reach. */
static uint32_t last_record_of_key(uint32_t newest, uint32_t key_index)
{
    return newest - ((newest - key_index) % RECORD_KEY_COUNT);
}

/* The settings version after the records up to newest, before (false) or after (true) the
 * settings commit that may follow record newest. */
static uint32_t version_after(uint32_t newest, bool after_its_commit)
{
    const uint32_t written = newest + 1U;

    if (written % RECORDS_PER_VERSION == 0U && !after_its_commit) {
        return (written / RECORDS_PER_VERSION) - 1U;
    }
    return written / RECORDS_PER_VERSION;
}

static void put_record(uint32_t sequence)
{
    uint8_t key[RECORD_KEY_BYTES];
    uint8_t value[RECORD_VALUE_BYTES];

    record_key(sequence, key);
    store_u32(value, sequence);
    store_u32(&value[sizeof(uint32_t)], sequence * RECORD_CHECK_MULTIPLIER);
    records_started = sequence + 1U;
    writing = true;
    if (fkv_put(&store, key, sizeof(key), value, sizeof(value)) != FKV_OK) {
        fail("put of a record");
    }
    writing = false;
    records_acknowledged = sequence + 1U;
}

static void commit_settings(uint32_t version)
{
    uint8_t value[SETTING_VALUE_BYTES];

    store_u32(value, version);
    versions_started = version;
    writing = true;
    if (fkv_transaction_begin(&store) != FKV_OK ||
        fkv_transaction_put(&store, setting_a(), SETTING_KEY_BYTES, value, sizeof(value)) !=
            FKV_OK ||
        fkv_transaction_put(&store, setting_b(), SETTING_KEY_BYTES, value, sizeof(value)) !=
            FKV_OK ||
        fkv_transaction_commit(&store) != FKV_OK) {
        fail("commit of the settings");
    }
    writing = false;
    versions_acknowledged = version;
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

/* Reports whether a record value, read from key key_index, carries a sequence that sits under that
 * key, a matching check word, and lies in oldest to started - 1. */
static bool record_is_valid(const uint8_t *value, size_t length, uint32_t key_index,
                            uint32_t oldest, uint32_t started)
{
    uint32_t sequence = 0U;

    if (length != RECORD_VALUE_BYTES) {
        return false;
    }
    sequence = load_u32(value);
    return load_u32(&value[sizeof(uint32_t)]) == sequence * RECORD_CHECK_MULTIPLIER &&
           sequence % RECORD_KEY_COUNT == key_index && sequence >= oldest && sequence < started;
}

/* Gets the key of record newest, which is acknowledged, and checks the value. */
static void read_newest_record(uint32_t newest)
{
    uint8_t key[RECORD_KEY_BYTES];
    uint8_t value[RECORD_VALUE_BYTES];
    size_t length = 0U;

    record_key(newest, key);
    if (fkv_get(&store, key, sizeof(key), value, sizeof(value), &length) != FKV_OK ||
        !record_is_valid(value, length, newest % RECORD_KEY_COUNT, newest, records_started)) {
        fail("record read by the control task");
    }
}

static void control_task(void *parameters)
{
    (void)parameters;
    while (!store_ready) {
        vTaskDelay(WAIT_TICKS);
    }
    while (!writer_done) {
        const uint32_t acknowledged = records_acknowledged;
        const bool during_write = writing;

        if (acknowledged > 0U) {
            read_newest_record(acknowledged - 1U);
            control_reads += 1U;
            control_reads_during_writes += during_write ? 1U : 0U;
        }
        vTaskDelay(CONTROL_PERIOD_TICKS);
    }
    control_stopped = true;
    vTaskDelete(NULL);
}

/* Reads the version of one setting from the snapshot. */
static uint32_t snapshot_version(const uint8_t *key)
{
    uint8_t value[SETTING_VALUE_BYTES];
    size_t length = 0U;

    if (fkv_snapshot_get(&snapshot, key, SETTING_KEY_BYTES, value, sizeof(value), &length) !=
            FKV_OK ||
        length != SETTING_VALUE_BYTES) {
        fail("setting read from a snapshot");
    }
    return load_u32(value);
}

/* The records of a snapshot: the sequence under each key, and the newest one. */
struct snapshot_records {
    bool present[RECORD_KEY_COUNT];
    uint32_t sequence[RECORD_KEY_COUNT];
    bool any;
    uint32_t newest;
};

/* Adds the record with sequence under key key_index, which is below RECORD_KEY_COUNT. */
static void add_record(struct snapshot_records *records, uint32_t key_index, uint32_t sequence)
{
    records->present[key_index] = true;
    records->sequence[key_index] = sequence;
    if (!records->any || sequence > records->newest) {
        records->newest = sequence;
    }
    records->any = true;
}

/* Walks the keys of the snapshot that begin with "r", checks each record, and collects them. */
static void collect_records(uint32_t started, struct snapshot_records *records)
{
    struct fkv_iterator iterator;
    uint8_t key[RECORD_KEY_BYTES];
    uint8_t value[RECORD_VALUE_BYTES];
    size_t key_length = 0U;
    size_t value_length = 0U;

    if (fkv_snapshot_iterator_begin_prefix(&snapshot, &record_prefix, 1U, &iterator) != FKV_OK) {
        fail("iteration of a snapshot");
    }
    for (;;) {
        const enum fkv_status status = fkv_iterator_next(&iterator, key, sizeof(key), &key_length,
                                                         value, sizeof(value), &value_length);

        if (status == FKV_NOT_FOUND) {
            break;
        }
        if (status != FKV_OK || key_length != RECORD_KEY_BYTES) {
            fail("iteration of a snapshot");
        }
        const uint32_t key_index = (uint32_t)(key[1] - (uint8_t)'0');

        if (key_index >= RECORD_KEY_COUNT ||
            !record_is_valid(value, value_length, key_index, 0U, started)) {
            fail("record read from a snapshot");
        } else {
            add_record(records, key_index, load_u32(value));
        }
    }
}

/* Checks that the records and the version of the snapshot are one state of the store: each key
 * holds the last record of its key up to the newest record, and the version is the one of that
 * record. */
static void check_one_state(const struct snapshot_records *records, uint32_t version)
{
    for (uint32_t key_index = 0U; key_index < RECORD_KEY_COUNT; ++key_index) {
        const bool expected = records->any && key_index <= records->newest;

        if (records->present[key_index] != expected ||
            (expected &&
             records->sequence[key_index] != last_record_of_key(records->newest, key_index))) {
            fail("records of a snapshot");
        }
    }
    const bool version_matches = records->any ? version == version_after(records->newest, false) ||
                                                    version == version_after(records->newest, true)
                                              : version == 0U;

    if (!version_matches) {
        fail("version of a snapshot");
    }
}

/* Takes a snapshot and checks it: one version in both settings, no older than the version
 * acknowledged before the take and no newer than the one started after it, the newest record
 * acknowledged before the take or a newer one, and one state. */
static void read_snapshot(void)
{
    const uint32_t acknowledged = versions_acknowledged;
    const uint32_t records_before = records_acknowledged;
    struct snapshot_records records = {0};
    uint32_t version = 0U;

    if (fkv_snapshot_take(&store, &snapshot) != FKV_OK) {
        fail("snapshot");
    }
    version = snapshot_version(setting_a());
    if (snapshot_version(setting_b()) != version || version < acknowledged ||
        version > versions_started) {
        fail("settings of a snapshot");
    }
    collect_records(records_started, &records);
    if (records_before > 0U && (!records.any || records.newest + 1U < records_before)) {
        fail("record of a snapshot older than the acknowledged one");
    }
    check_one_state(&records, version);
}

static void settings_task(void *parameters)
{
    (void)parameters;
    while (!store_ready) {
        vTaskDelay(WAIT_TICKS);
    }
    while (!writer_done) {
        const bool during_write = writing;

        read_snapshot();
        settings_snapshots += 1U;
        settings_snapshots_during_writes += during_write ? 1U : 0U;
        vTaskDelay(SETTINGS_PERIOD_TICKS);
    }
    settings_stopped = true;
    vTaskDelete(NULL);
}

/* Gets the setting under key after the reopen and checks that it holds the last version. */
static void check_setting_after_reopen(const uint8_t *key)
{
    uint8_t value[SETTING_VALUE_BYTES];
    size_t length = 0U;

    if (fkv_get(&reopened_store, key, SETTING_KEY_BYTES, value, sizeof(value), &length) != FKV_OK ||
        length != SETTING_VALUE_BYTES || load_u32(value) != RECORD_COUNT / RECORDS_PER_VERSION) {
        fail("version after reopen");
    }
}

/* Opens the closed store with fkv_open and checks the last record of each key and both settings. */
static void check_reopened_store(void)
{
    const uint32_t newest = RECORD_COUNT - 1U;
    uint8_t key[RECORD_KEY_BYTES];
    uint8_t value[RECORD_VALUE_BYTES];
    size_t length = 0U;

    if (fkv_open(&reopened_store, &port) != FKV_OK) {
        fail("reopen");
    }
    for (uint32_t key_index = 0U; key_index < RECORD_KEY_COUNT; ++key_index) {
        const uint32_t last = last_record_of_key(newest, key_index);

        record_key(last, key);
        if (fkv_get(&reopened_store, key, sizeof(key), value, sizeof(value), &length) != FKV_OK ||
            !record_is_valid(value, length, key_index, last, last + 1U)) {
            fail("record after reopen");
        }
    }
    check_setting_after_reopen(setting_a());
    check_setting_after_reopen(setting_b());
    if (fkv_close(&reopened_store) != FKV_OK) {
        fail("close after reopen");
    }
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
    for (uint32_t sequence = 0U; sequence < RECORD_COUNT; ++sequence) {
        put_record(sequence);
        if ((sequence + 1U) % RECORDS_PER_VERSION == 0U) {
            commit_settings((sequence + 1U) / RECORDS_PER_VERSION);
        }
    }
    writer_done = true;
    while (!control_stopped || !settings_stopped) {
        vTaskDelay(WAIT_TICKS);
    }
    if (fkv_close(&store) != FKV_OK) {
        fail("close");
    }
    check_reopened_store();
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
