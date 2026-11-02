#ifndef SAMPLE_IOT_SAMPLE_IOT_H
#define SAMPLE_IOT_SAMPLE_IOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <flashkv/flashkv.h>

/* Result of a sample application call. SAMPLE_IOT_STATUS_OK is zero; every failure is negative. */
enum sample_iot_status {
    SAMPLE_IOT_STATUS_OK = 0,
    SAMPLE_IOT_STATUS_INVALID_ARGUMENT = -1,
    SAMPLE_IOT_STATUS_NOT_FOUND = -2,
    SAMPLE_IOT_STATUS_BUFFER_TOO_SMALL = -3,
    SAMPLE_IOT_STATUS_STORE_ERROR = -4,
    SAMPLE_IOT_STATUS_CORRUPT = -5
};

/* Records one periodic cycle of the sensor with the sample number `sequence` in the open store: its
 * reading under the key "sensor/" and eight hexadecimal digits of the sequence, and, on every
 * fourth sequence number, an event under "event/" with the same digits. Returns INVALID_ARGUMENT
 * for a NULL store and STORE_ERROR for any failure of the store, such as a full store. */
enum sample_iot_status sample_iot_record_cycle(struct fkv_store *store, uint32_t sequence);

/* Reads the reading of sample `sequence` into temperature_centi_c_out. Returns NOT_FOUND for a
 * sequence that no cycle recorded, and CORRUPT for a stored value of another length. */
enum sample_iot_status sample_iot_read_reading(const struct fkv_store *store, uint32_t sequence,
                                               uint32_t *temperature_centi_c_out);

/* Stores value, a text of up to 64 bytes, under "setting/" and name, a name of up to eight bytes.
 * Returns INVALID_ARGUMENT for a NULL argument or a name or value that is too long. */
enum sample_iot_status sample_iot_store_setting(struct fkv_store *store, const char *name,
                                                const char *value);

/* Copies the setting of name into value, with a terminating zero, and sets length_out to its
 * length without the zero. Returns NOT_FOUND for an absent setting and BUFFER_TOO_SMALL when
 * capacity does not hold the value and its zero. */
enum sample_iot_status sample_iot_read_setting(const struct fkv_store *store, const char *name,
                                               char *value, size_t capacity, size_t *length_out);

/* Counts the events of the store into count_out. */
enum sample_iot_status sample_iot_count_events(const struct fkv_store *store, size_t *count_out);

/* The number of sample cycles that the start-up check expects: the sequence numbers 0 to 23. */
#define SAMPLE_IOT_CYCLE_COUNT 24U

/* What a start-up check found in a store: the readings recovered, which are the cycles 0 to
 * readings_recovered - 1; the events recovered; and whether the event of the last recovered reading
 * is missing, which is the state that a cut between the two records of that cycle leaves. */
struct sample_iot_start_up_report {
    size_t readings_recovered;
    size_t events_recovered;
    bool last_event_missing;
};

/* Checks the store of a start-up against the expected readings of the cycles below
 * SAMPLE_IOT_CYCLE_COUNT and writes what it found into report_out. The recovered readings must be
 * the cycles from 0 up to the first absent one, each equal to its expected value, with no reading
 * after that one. Each event of a fourth sequence number below the recovered readings must hold the
 * text "sample recorded", except that the event of the last recovered reading may be absent, and
 * the store holds no other event. Returns INVALID_ARGUMENT for a NULL argument, CORRUPT when a
 * check fails, and STORE_ERROR when a read of the store fails. report_out is unchanged unless the
 * result is OK. */
enum sample_iot_status sample_iot_check_start_up(const struct fkv_store *store,
                                                 struct sample_iot_start_up_report *report_out);

/* Returns the sequence number at which a start-up resumes recording: the last recovered reading,
 * which the cycle writes again together with its event, or 0 when no reading was recovered. The
 * report must not be NULL. */
uint32_t sample_iot_resume_sequence(const struct sample_iot_start_up_report *report);

#endif
