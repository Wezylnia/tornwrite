#ifndef SAMPLE_IOT_SAMPLE_IOT_H
#define SAMPLE_IOT_SAMPLE_IOT_H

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

#endif
