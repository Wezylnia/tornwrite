#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv/lock_port.h>
#include <flashkv_zephyr/flash_area_port.h>
#include <flashkv_zephyr/zephyr_lock.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/printk.h>

#include "posix_board_if.h"

/* The shared-store program on native_sim: a writer thread and a reader thread share one store,
 * opened with fkv_open_shared and the lock port of flashkv_zephyr_lock_port, which takes
 * store_mutex.
 *
 * - The writer puts RECORD_COUNT records under the keys "r0" to "r7" in turn, record i under key i
 * mod 8, and after every fourth record commits a transaction that sets "setting-a" and "setting-b"
 * to the same version.
 * - After the store is opened, each write gives the reader one turn. A turn reads the newest
 * record, when one is acknowledged, and takes a snapshot.
 *
 * A write holds store_mutex from before it starts until it is acknowledged. The writer gives the
 * reader its turn while it holds the mutex, so the reader's calls wait on the lock until the write
 * is acknowledged. A turn ends only after the write that it started in is acknowledged, and the
 * program checks that. Two semaphores alternate the turns with the writes, so the schedule does not
 * depend on the choices of the scheduler.
 *
 * Every value that the reader sees is checked against the progress counters of the writer, as the
 * shared-store-tasks program of platforms/freertos does. A record carries its sequence number and a
 * check word, sits under the key of its sequence, is no older than the newest record acknowledged
 * before the read, and was started before the read ended. A snapshot holds one state of the store,
 * and it holds the newest record acknowledged before it was taken, or a newer one. When the writer
 * is done, the reader stops. The writer closes the store, opens it again with fkv_open, and checks
 * the last record of each key and both settings. The program prints the counts of the reads and
 * ends the process with its status. */

#define RECORD_COUNT       6000U
#define RECORD_KEY_COUNT   8U
#define RECORD_KEY_BYTES   2U
#define RECORD_VALUE_BYTES 8U
/* The check word of record i is i times this odd constant, modulo 2 to the 32. */
#define RECORD_CHECK_MULTIPLIER 2654435761U
#define RECORDS_PER_VERSION     4U
#define SETTING_KEY_BYTES       9U
#define SETTING_VALUE_BYTES     4U
#define THREAD_STACK_BYTES      8192U
#define BITS_PER_BYTE           8U
/* The writes after the store is opened: RECORD_COUNT puts and one commit after every
 * RECORDS_PER_VERSION records. Each write gives the reader one turn, which takes one snapshot. The
 * first put has no acknowledged record, so its turn takes no record read, and every other turn
 * takes one. */
#define COMMIT_COUNT      (RECORD_COUNT / RECORDS_PER_VERSION)
#define TURN_COUNT        (RECORD_COUNT + COMMIT_COUNT)
#define RECORD_READ_COUNT (TURN_COUNT - 1U)

static struct fkv_store store;
static struct fkv_store reopened_store;
static struct fkv_snapshot snapshot;
static struct fkv_flash_port port;
static struct flashkv_zephyr_port port_state;
static struct fkv_lock_port lock;

static K_MUTEX_DEFINE(store_mutex);
static K_SEM_DEFINE(turn_start, 0, 1);
static K_SEM_DEFINE(turn_done, 0, 1);
K_THREAD_STACK_DEFINE(writer_stack, THREAD_STACK_BYTES);
K_THREAD_STACK_DEFINE(reader_stack, THREAD_STACK_BYTES);
static struct k_thread writer_thread;
static struct k_thread reader_thread;

/* The progress of the writer. Each counter is written by the writer alone and read by the reader.
 */
static volatile uint32_t records_started;
static volatile uint32_t records_acknowledged;
static volatile uint32_t versions_started;
static volatile uint32_t versions_acknowledged;
static volatile uint32_t writes_acknowledged;
static volatile bool writing;
static volatile bool writer_done;
static volatile bool reader_stopped;
/* Set by the writer once the store is opened. The writes before it run without a turn. */
static bool reader_turns;

/* The counts of the reader. */
static uint32_t record_reads;
static uint32_t snapshot_reads;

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
    printk("shared-store-threads: FAIL %s\n", step);
    posix_exit(1);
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

/* The settings version after the records up to newest, before (false) or after (true) the settings
 * commit that may follow record newest. */
static uint32_t version_after(uint32_t newest, bool after_its_commit)
{
    const uint32_t written = newest + 1U;

    if (written % RECORDS_PER_VERSION == 0U && !after_its_commit) {
        return (written / RECORDS_PER_VERSION) - 1U;
    }
    return written / RECORDS_PER_VERSION;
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

/* Takes store_mutex for a write, and when the reader has turns, gives the reader its turn and
 * yields, so that the reader runs while the write holds the mutex. */
static void begin_write(void)
{
    (void)k_mutex_lock(&store_mutex, K_FOREVER);
    writing = true;
    if (reader_turns) {
        k_sem_give(&turn_start);
        k_yield();
    }
}

/* Acknowledges a write and releases store_mutex. When the reader has turns, waits until the turn of
 * the write is over. */
static void end_write(void)
{
    writing = false;
    writes_acknowledged += 1U;
    (void)k_mutex_unlock(&store_mutex);
    if (reader_turns) {
        k_sem_take(&turn_done, K_FOREVER);
    }
}

/* Puts record sequence as one write. */
static void put_record(uint32_t sequence)
{
    uint8_t key[RECORD_KEY_BYTES];
    uint8_t value[RECORD_VALUE_BYTES];

    record_key(sequence, key);
    store_u32(value, sequence);
    store_u32(&value[sizeof(uint32_t)], sequence * RECORD_CHECK_MULTIPLIER);
    records_started = sequence + 1U;
    begin_write();
    if (fkv_put(&store, key, sizeof(key), value, sizeof(value)) != FKV_OK) {
        fail("put of a record");
    }
    records_acknowledged = sequence + 1U;
    end_write();
}

/* Commits a transaction that sets both settings to version, as one write. */
static void commit_settings(uint32_t version)
{
    uint8_t value[SETTING_VALUE_BYTES];

    store_u32(value, version);
    versions_started = version;
    begin_write();
    if (fkv_transaction_begin(&store) != FKV_OK ||
        fkv_transaction_put(&store, setting_a(), SETTING_KEY_BYTES, value, sizeof(value)) !=
            FKV_OK ||
        fkv_transaction_put(&store, setting_b(), SETTING_KEY_BYTES, value, sizeof(value)) !=
            FKV_OK ||
        fkv_transaction_commit(&store) != FKV_OK) {
        fail("commit of the settings");
    }
    versions_acknowledged = version;
    end_write();
}

/* Opens the flash area of the store and erases each of its sectors. */
static void erase_flash(void)
{
    const struct flash_area *area = NULL;

    if (flash_area_open(PARTITION_ID(flashkv_partition), &area) != 0 ||
        flashkv_zephyr_port_from_area(&port_state, area, &port) != FLASHKV_ZEPHYR_OK) {
        fail("flash area");
    }
    for (size_t sector = 0U; sector < port.sector_count; ++sector) {
        if (port.erase(port.context, sector) != FKV_PORT_OK) {
            fail("erase");
        }
    }
}

/* Formats the erased store, commits version 0 of the settings, and opens the store for the reader.
 */
static void open_store_for_reader(void)
{
    if (fkv_format(&store, &port) != FKV_OK) {
        fail("format");
    }
    commit_settings(0U);
    if (fkv_close(&store) != FKV_OK || fkv_open_shared(&store, &port, &lock) != FKV_OK) {
        fail("open for the reader");
    }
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
        fail("record read by the reader");
    }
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

/* Walks the keys of the snapshot that begin with "r", checks each record, and collects them. The
 * walk ends at NOT_FOUND; any other status other than OK is a failure. */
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

/* Prints the counts of the reads, and ends the process with the status of the checks. The counts
 * are exact: TURN_COUNT turns, each with one snapshot and RECORD_READ_COUNT of them with a record
 * read. */
static void report_and_exit(void)
{
    printk("shared-store-threads: record reads %u, snapshot reads %u\n", record_reads,
           snapshot_reads);
    if (record_reads != RECORD_READ_COUNT || snapshot_reads != TURN_COUNT) {
        fail("read counts");
    }
    printk("shared-store-threads: PASS\n");
    posix_exit(0);
}

/* One turn of the reader, within one write. The turn reads the newest acknowledged record when
 * there is one, and takes a snapshot. The turn must end after the write it started in is
 * acknowledged: a read that did not wait for the lock would end the turn during the write. */
static void reader_turn(void)
{
    const uint32_t writes_before = writes_acknowledged;
    const uint32_t acknowledged = records_acknowledged;

    if (acknowledged > 0U) {
        read_newest_record(acknowledged - 1U);
        record_reads += 1U;
    }
    read_snapshot();
    snapshot_reads += 1U;
    if (writes_acknowledged == writes_before) {
        fail("turn ended during a write");
    }
}

/* The entry of the writer thread: opens the store for the reader, writes the records and the
 * settings, waits for the reader to stop, and checks the store after a reopen. */
static void writer_entry(void *first, void *second, void *third)
{
    ARG_UNUSED(first);
    ARG_UNUSED(second);
    ARG_UNUSED(third);
    erase_flash();
    open_store_for_reader();
    reader_turns = true;
    for (uint32_t sequence = 0U; sequence < RECORD_COUNT; ++sequence) {
        put_record(sequence);
        if ((sequence + 1U) % RECORDS_PER_VERSION == 0U) {
            commit_settings((sequence + 1U) / RECORDS_PER_VERSION);
        }
    }
    writer_done = true;
    k_sem_give(&turn_start);
    while (!reader_stopped) {
        k_yield();
    }
    if (fkv_close(&store) != FKV_OK) {
        fail("close");
    }
    check_reopened_store();
    report_and_exit();
}

/* The entry of the reader thread: takes one turn for each write, until the writer is done. */
static void reader_entry(void *first, void *second, void *third)
{
    ARG_UNUSED(first);
    ARG_UNUSED(second);
    ARG_UNUSED(third);
    for (;;) {
        k_sem_take(&turn_start, K_FOREVER);
        if (writer_done) {
            break;
        }
        reader_turn();
        k_sem_give(&turn_done);
    }
    reader_stopped = true;
}

/* Creates the lock of the store and the two threads, and waits for the writer, which ends the
 * process. */
int main(void)
{
    flashkv_zephyr_lock_port(&store_mutex, &lock);
    (void)k_thread_create(&writer_thread, writer_stack, THREAD_STACK_BYTES, writer_entry, NULL,
                          NULL, NULL, K_PRIO_PREEMPT(0), 0, K_NO_WAIT);
    (void)k_thread_create(&reader_thread, reader_stack, THREAD_STACK_BYTES, reader_entry, NULL,
                          NULL, NULL, K_PRIO_PREEMPT(0), 0, K_NO_WAIT);
    (void)k_thread_join(&writer_thread, K_FOREVER);
    return 0;
}
