#ifndef PLATFORM_PROGRAMS_SHARED_STORE_CHECKS_H
#define PLATFORM_PROGRAMS_SHARED_STORE_CHECKS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>

/* The checks of the shared-store programs of the RTOS platforms and of the Zephyr application. A
 * writer puts records under the keys "r0" to "r7" in turn, record i under key i mod 8, and after
 * every fourth record it commits a transaction that sets "setting-a" and "setting-b" to the same
 * version. The readers check every value they read against the progress counters of the writer,
 * and every snapshot against one state of the store. A check returns the name of the step that
 * failed, or NULL when it passed. */

#define SHARED_STORE_RECORD_COUNT        6000U
#define SHARED_STORE_RECORD_KEY_COUNT    8U
#define SHARED_STORE_RECORD_KEY_BYTES    2U
#define SHARED_STORE_RECORD_VALUE_BYTES  8U
#define SHARED_STORE_RECORDS_PER_VERSION 4U
#define SHARED_STORE_SETTING_KEY_BYTES   9U
#define SHARED_STORE_SETTING_VALUE_BYTES 4U
#define SHARED_STORE_SETTING_A_KEY       "setting-a"
#define SHARED_STORE_SETTING_B_KEY       "setting-b"

/* The progress counters of the writer. The writer sets each counter, and the checks read them. The
 * counters are volatile, because the readers run beside the writer. */
struct shared_store_progress {
    volatile uint32_t records_started;
    volatile uint32_t records_acknowledged;
    volatile uint32_t versions_started;
    volatile uint32_t versions_acknowledged;
};

/* Writes the key of record sequence into key: "r" and the digit of sequence mod 8. */
void shared_store_record_key(uint32_t sequence, uint8_t key[SHARED_STORE_RECORD_KEY_BYTES]);

/* Writes the value of record sequence into value: its sequence and its check word. */
void shared_store_record_value(uint32_t sequence, uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES]);

/* Writes the value of a setting of version into value. */
void shared_store_setting_value(uint32_t version, uint8_t value[SHARED_STORE_SETTING_VALUE_BYTES]);

/* Returns the sequence of the last record up to newest under key key_index. newest must be at least
 * key_index. */
uint32_t shared_store_last_record_of_key(uint32_t newest, uint32_t key_index);

/* Returns the settings version after the records up to newest. It is the version before the commit
 * that may follow record newest when after_its_commit is false, and the version after that commit
 * when it is true. */
uint32_t shared_store_version_after(uint32_t newest, bool after_its_commit);

/* Returns whether a record value of length bytes, read from key key_index, is a record of the
 * writer: its length is the value size, its check word matches its sequence, its sequence sits
 * under key_index, and its sequence lies in oldest to started - 1. */
bool shared_store_record_is_valid(const uint8_t *value, size_t length, uint32_t key_index,
                                  uint32_t oldest, uint32_t started);

/* Reads the key of record newest from store, which must be acknowledged, and checks its value
 * against the progress. Returns "record read" when the read fails or the value is not a valid
 * record, and NULL otherwise. */
const char *shared_store_read_newest_record(const struct fkv_store *store, uint32_t newest,
                                            const struct shared_store_progress *progress);

/* Takes a snapshot of store into snapshot and checks it against the progress: both settings hold
 * one version, which is no older than the version acknowledged before the take and no newer than
 * the version started; the records under the keys "r" hold one state with the newest record
 * acknowledged before the take or a newer one. Returns the name of the failed step, or NULL. */
const char *shared_store_read_snapshot(const struct fkv_store *store, struct fkv_snapshot *snapshot,
                                       const struct shared_store_progress *progress);

/* Opens the closed store reopened on port and checks that it holds record_count records, with the
 * last record of each key and the version of the last commit, and closes it. record_count must be
 * a multiple of SHARED_STORE_RECORDS_PER_VERSION and at least SHARED_STORE_RECORD_KEY_COUNT.
 * Returns the name of the failed step, or NULL. */
const char *shared_store_check_reopened(struct fkv_store *reopened,
                                        const struct fkv_flash_port *port, uint32_t record_count);

#endif
