#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>
#include <flashkv/lock_port.h>
#include <flashkv_zephyr/flash_area_port.h>
#include <flashkv_zephyr/zephyr_lock.h>
#include <shared_store_checks.h>
#include <zephyr/kernel.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/printk.h>

#include "posix_board_if.h"

/* The shared-store program on native_sim: a writer thread and a reader thread share one store,
 * opened with fkv_open_shared and the lock port of flashkv_zephyr_lock_port, which takes
 * store_mutex.
 *
 * - The writer puts SHARED_STORE_RECORD_COUNT records under the keys "r0" to "r7" in turn, record i
 *   under key i mod 8, and after every fourth record commits a transaction that sets "setting-a"
 *   and "setting-b" to the same version.
 * - After the store is opened, each write gives the reader one turn. A turn reads the newest
 *   record, when one is acknowledged, and takes a snapshot.
 *
 * A write holds store_mutex from before it starts until it is acknowledged. The writer gives the
 * reader its turn while it holds the mutex, so the reader's calls wait on the lock until the write
 * is acknowledged. A turn ends only after the write that it started in is acknowledged, and the
 * program checks that. Two semaphores alternate the turns with the writes, so the schedule does not
 * depend on the choices of the scheduler.
 *
 * The checks of the values and snapshots that the reader sees are in platforms/programs, in
 * shared_store_checks.c. When the writer is done, the reader stops. The writer closes the store,
 * opens it again, and checks it. The program prints the counts of the reads and ends the process
 * with its status. */

#define THREAD_STACK_BYTES 8192U
/* The writes after the store is opened: SHARED_STORE_RECORD_COUNT puts and one commit after every
 * SHARED_STORE_RECORDS_PER_VERSION records. Each write gives the reader one turn, which takes one
 * snapshot. The first put has no acknowledged record, so its turn takes no record read, and every
 * other turn takes one. */
#define COMMIT_COUNT      (SHARED_STORE_RECORD_COUNT / SHARED_STORE_RECORDS_PER_VERSION)
#define TURN_COUNT        (SHARED_STORE_RECORD_COUNT + COMMIT_COUNT)
#define RECORD_READ_COUNT (TURN_COUNT - 1U)

static struct fkv_store store;
static struct fkv_store reopened_store;
static struct fkv_snapshot snapshot;
static struct fkv_flash_port port;
static struct flashkv_zephyr_port port_state;
static struct fkv_lock_port lock;
static struct shared_store_progress progress;

static K_MUTEX_DEFINE(store_mutex);
static K_SEM_DEFINE(turn_start, 0, 1);
static K_SEM_DEFINE(turn_done, 0, 1);
K_THREAD_STACK_DEFINE(writer_stack, THREAD_STACK_BYTES);
K_THREAD_STACK_DEFINE(reader_stack, THREAD_STACK_BYTES);
static struct k_thread writer_thread;
static struct k_thread reader_thread;

/* The writes acknowledged so far, and the state of the writer that the reader reads. */
static volatile uint32_t writes_acknowledged;
static volatile bool writing;
static volatile bool writer_done;
static volatile bool reader_stopped;
/* Set by the writer once the store is opened. The writes before it run without a turn. */
static bool reader_turns;

/* The counts of the reader. */
static uint32_t record_reads;
static uint32_t snapshot_reads;

static void fail(const char *step)
{
    printk("shared-store-threads: FAIL %s\n", step);
    posix_exit(1);
}

/* Ends the process with the failed step, when a check of the reader or of the writer failed. */
static void check_step(const char *failed_step)
{
    if (failed_step != NULL) {
        fail(failed_step);
    }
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
    uint8_t key[SHARED_STORE_RECORD_KEY_BYTES];
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];

    shared_store_record_key(sequence, key);
    shared_store_record_value(sequence, value);
    progress.records_started = sequence + 1U;
    begin_write();
    if (fkv_put(&store, key, sizeof(key), value, sizeof(value)) != FKV_OK) {
        fail("put of a record");
    }
    progress.records_acknowledged = sequence + 1U;
    end_write();
}

/* Commits a transaction that sets both settings to version, as one write. */
static void commit_settings(uint32_t version)
{
    uint8_t value[SHARED_STORE_SETTING_VALUE_BYTES];

    shared_store_setting_value(version, value);
    progress.versions_started = version;
    begin_write();
    if (fkv_transaction_begin(&store) != FKV_OK ||
        fkv_transaction_put(&store, (const uint8_t *)SHARED_STORE_SETTING_A_KEY,
                            SHARED_STORE_SETTING_KEY_BYTES, value, sizeof(value)) != FKV_OK ||
        fkv_transaction_put(&store, (const uint8_t *)SHARED_STORE_SETTING_B_KEY,
                            SHARED_STORE_SETTING_KEY_BYTES, value, sizeof(value)) != FKV_OK ||
        fkv_transaction_commit(&store) != FKV_OK) {
        fail("commit of the settings");
    }
    progress.versions_acknowledged = version;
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
    const uint32_t acknowledged = progress.records_acknowledged;

    if (acknowledged > 0U) {
        check_step(shared_store_read_newest_record(&store, acknowledged - 1U, &progress));
        record_reads += 1U;
    }
    check_step(shared_store_read_snapshot(&store, &snapshot, &progress));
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
    for (uint32_t sequence = 0U; sequence < SHARED_STORE_RECORD_COUNT; ++sequence) {
        put_record(sequence);
        if ((sequence + 1U) % SHARED_STORE_RECORDS_PER_VERSION == 0U) {
            commit_settings((sequence + 1U) / SHARED_STORE_RECORDS_PER_VERSION);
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
    check_step(shared_store_check_reopened(&reopened_store, &port, SHARED_STORE_RECORD_COUNT));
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
