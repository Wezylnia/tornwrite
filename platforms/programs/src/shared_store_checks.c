#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <shared_store_checks.h>

/* The check word of record i is i times this odd constant, modulo 2 to the 32. */
#define RECORD_CHECK_MULTIPLIER 2654435761U
#define BITS_PER_BYTE           8U

/* The first byte of every record key. */
static const uint8_t record_prefix = (uint8_t)'r';

/* The records of a snapshot: the sequence under each key, and the newest one. */
struct snapshot_records {
    bool present[SHARED_STORE_RECORD_KEY_COUNT];
    uint32_t sequence[SHARED_STORE_RECORD_KEY_COUNT];
    bool any;
    uint32_t newest;
};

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

void shared_store_record_key(uint32_t sequence, uint8_t key[SHARED_STORE_RECORD_KEY_BYTES])
{
    key[0] = record_prefix;
    key[1] = (uint8_t)('0' + (sequence % SHARED_STORE_RECORD_KEY_COUNT));
}

void shared_store_record_value(uint32_t sequence, uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES])
{
    store_u32(value, sequence);
    store_u32(&value[sizeof(uint32_t)], sequence * RECORD_CHECK_MULTIPLIER);
}

void shared_store_setting_value(uint32_t version, uint8_t value[SHARED_STORE_SETTING_VALUE_BYTES])
{
    store_u32(value, version);
}

uint32_t shared_store_last_record_of_key(uint32_t newest, uint32_t key_index)
{
    return newest - ((newest - key_index) % SHARED_STORE_RECORD_KEY_COUNT);
}

uint32_t shared_store_version_after(uint32_t newest, bool after_its_commit)
{
    const uint32_t written = newest + 1U;

    if (written % SHARED_STORE_RECORDS_PER_VERSION == 0U && !after_its_commit) {
        return (written / SHARED_STORE_RECORDS_PER_VERSION) - 1U;
    }
    return written / SHARED_STORE_RECORDS_PER_VERSION;
}

bool shared_store_record_is_valid(const uint8_t *value, size_t length, uint32_t key_index,
                                  uint32_t oldest, uint32_t started)
{
    uint32_t sequence = 0U;

    if (length != SHARED_STORE_RECORD_VALUE_BYTES) {
        return false;
    }
    sequence = load_u32(value);
    return load_u32(&value[sizeof(uint32_t)]) == sequence * RECORD_CHECK_MULTIPLIER &&
           sequence % SHARED_STORE_RECORD_KEY_COUNT == key_index && sequence >= oldest &&
           sequence < started;
}

const char *shared_store_read_newest_record(const struct fkv_store *store, uint32_t newest,
                                            const struct shared_store_progress *progress)
{
    uint8_t key[SHARED_STORE_RECORD_KEY_BYTES];
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];
    size_t length = 0U;

    shared_store_record_key(newest, key);
    if (fkv_get(store, key, sizeof(key), value, sizeof(value), &length) != FKV_OK ||
        !shared_store_record_is_valid(value, length, newest % SHARED_STORE_RECORD_KEY_COUNT, newest,
                                      progress->records_started)) {
        return "record read";
    }
    return NULL;
}

/* Reads the version of the setting under key from the snapshot into version_out. Returns false when
 * the read fails or the value has the wrong length. */
static bool read_setting_version(const struct fkv_snapshot *snapshot, const uint8_t *key,
                                 uint32_t *version_out)
{
    uint8_t value[SHARED_STORE_SETTING_VALUE_BYTES];
    size_t length = 0U;

    if (fkv_snapshot_get(snapshot, key, SHARED_STORE_SETTING_KEY_BYTES, value, sizeof(value),
                         &length) != FKV_OK ||
        length != SHARED_STORE_SETTING_VALUE_BYTES) {
        return false;
    }
    *version_out = load_u32(value);
    return true;
}

/* Adds the record with sequence under key key_index, which is below SHARED_STORE_RECORD_KEY_COUNT.
 */
static void add_record(struct snapshot_records *records, uint32_t key_index, uint32_t sequence)
{
    records->present[key_index] = true;
    records->sequence[key_index] = sequence;
    if (!records->any || sequence > records->newest) {
        records->newest = sequence;
    }
    records->any = true;
}

/* Walks the keys of the snapshot that begin with "r", checks each record against started, and
 * collects them. The walk ends at NOT_FOUND; any other status that is not OK is a failure. Returns
 * the name of the failed step, or NULL. */
static const char *collect_records(const struct fkv_snapshot *snapshot, uint32_t started,
                                   struct snapshot_records *records)
{
    struct fkv_iterator iterator;
    uint8_t key[SHARED_STORE_RECORD_KEY_BYTES];
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];
    size_t key_length = 0U;
    size_t value_length = 0U;

    if (fkv_snapshot_iterator_begin_prefix(snapshot, &record_prefix, 1U, &iterator) != FKV_OK) {
        return "iteration of a snapshot";
    }
    for (;;) {
        const enum fkv_status status = fkv_iterator_next(&iterator, key, sizeof(key), &key_length,
                                                         value, sizeof(value), &value_length);

        if (status == FKV_NOT_FOUND) {
            return NULL;
        }
        if (status != FKV_OK || key_length != SHARED_STORE_RECORD_KEY_BYTES) {
            return "iteration of a snapshot";
        }
        const uint32_t key_index = (uint32_t)(key[1] - (uint8_t)'0');

        if (key_index >= SHARED_STORE_RECORD_KEY_COUNT ||
            !shared_store_record_is_valid(value, value_length, key_index, 0U, started)) {
            return "record read from a snapshot";
        }
        add_record(records, key_index, load_u32(value));
    }
}

/* Checks that the records and the version of the snapshot are one state of the store: each key
 * holds the last record of its key up to the newest record, and the version is the one of that
 * record. Returns the name of the failed step, or NULL. */
static const char *check_one_state(const struct snapshot_records *records, uint32_t version)
{
    for (uint32_t key_index = 0U; key_index < SHARED_STORE_RECORD_KEY_COUNT; ++key_index) {
        const bool expected = records->any && key_index <= records->newest;

        if (records->present[key_index] != expected ||
            (expected && records->sequence[key_index] !=
                             shared_store_last_record_of_key(records->newest, key_index))) {
            return "records of a snapshot";
        }
    }
    const bool version_matches =
        records->any ? version == shared_store_version_after(records->newest, false) ||
                           version == shared_store_version_after(records->newest, true)
                     : version == 0U;

    if (!version_matches) {
        return "version of a snapshot";
    }
    return NULL;
}

const char *shared_store_read_snapshot(const struct fkv_store *store, struct fkv_snapshot *snapshot,
                                       const struct shared_store_progress *progress)
{
    const uint32_t acknowledged = progress->versions_acknowledged;
    const uint32_t records_before = progress->records_acknowledged;
    struct snapshot_records records = {{false}, {0U}, false, 0U};
    uint32_t version = 0U;
    uint32_t other_version = 0U;
    const char *failed_step = NULL;

    if (fkv_snapshot_take(store, snapshot) != FKV_OK) {
        return "snapshot";
    }
    if (!read_setting_version(snapshot, (const uint8_t *)SHARED_STORE_SETTING_A_KEY, &version) ||
        !read_setting_version(snapshot, (const uint8_t *)SHARED_STORE_SETTING_B_KEY,
                              &other_version)) {
        return "setting read from a snapshot";
    }
    if (other_version != version || version < acknowledged ||
        version > progress->versions_started) {
        return "settings of a snapshot";
    }
    failed_step = collect_records(snapshot, progress->records_started, &records);
    if (failed_step != NULL) {
        return failed_step;
    }
    if (records_before > 0U && (!records.any || records.newest + 1U < records_before)) {
        return "record of a snapshot older than the acknowledged one";
    }
    return check_one_state(&records, version);
}

/* Reads the setting under key after the reopen and reports whether it holds version. */
static bool setting_holds_after_reopen(const struct fkv_store *reopened, const uint8_t *key,
                                       uint32_t version)
{
    uint8_t value[SHARED_STORE_SETTING_VALUE_BYTES];
    size_t length = 0U;

    if (fkv_get(reopened, key, SHARED_STORE_SETTING_KEY_BYTES, value, sizeof(value), &length) !=
            FKV_OK ||
        length != SHARED_STORE_SETTING_VALUE_BYTES) {
        return false;
    }
    return load_u32(value) == version;
}

const char *shared_store_check_reopened(struct fkv_store *reopened,
                                        const struct fkv_flash_port *port, uint32_t record_count)
{
    const uint32_t newest = record_count - 1U;
    const uint32_t version = record_count / SHARED_STORE_RECORDS_PER_VERSION;
    uint8_t key[SHARED_STORE_RECORD_KEY_BYTES];
    uint8_t value[SHARED_STORE_RECORD_VALUE_BYTES];
    size_t length = 0U;

    if (fkv_open(reopened, port) != FKV_OK) {
        return "reopen";
    }
    for (uint32_t key_index = 0U; key_index < SHARED_STORE_RECORD_KEY_COUNT; ++key_index) {
        const uint32_t last = shared_store_last_record_of_key(newest, key_index);

        shared_store_record_key(last, key);
        if (fkv_get(reopened, key, sizeof(key), value, sizeof(value), &length) != FKV_OK ||
            !shared_store_record_is_valid(value, length, key_index, last, last + 1U)) {
            return "record after reopen";
        }
    }
    if (!setting_holds_after_reopen(reopened, (const uint8_t *)SHARED_STORE_SETTING_A_KEY,
                                    version) ||
        !setting_holds_after_reopen(reopened, (const uint8_t *)SHARED_STORE_SETTING_B_KEY,
                                    version)) {
        return "version after reopen";
    }
    if (fkv_close(reopened) != FKV_OK) {
        return "close after reopen";
    }
    return NULL;
}
