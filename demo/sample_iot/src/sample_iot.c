#include "sample_iot/sample_iot.h"

#include <stdbool.h>
#include <string.h>

#define SAMPLE_IOT_SEQUENCE_DIGITS          8U
#define SAMPLE_IOT_HEX_BITS_PER_DIGIT       4U
#define SAMPLE_IOT_HEX_DIGIT_MASK           0xFU
#define SAMPLE_IOT_BYTE_BITS                8U
#define SAMPLE_IOT_BYTE_MASK                0xFFU
#define SAMPLE_IOT_READING_BYTES            4U
#define SAMPLE_IOT_EVENT_PERIOD_CYCLES      4U
#define SAMPLE_IOT_TEMPERATURE_BASE_CENTI_C 2000U
#define SAMPLE_IOT_TEMPERATURE_STEP_CENTI_C 37U
#define SAMPLE_IOT_TEMPERATURE_SPAN_CENTI_C 500U
#define SAMPLE_IOT_SETTING_NAME_MAX_BYTES   8U
#define SAMPLE_IOT_VALUE_MAX_BYTES          64U
#define SAMPLE_IOT_PREFIX_LENGTH(prefix)    (sizeof(prefix) - 1U)

static const char sensor_prefix[] = "sensor/";
static const char event_prefix[] = "event/";
static const char setting_prefix[] = "setting/";
static const char event_text[] = "sample recorded";
static const char hex_digits[] = "0123456789abcdef";

/* Maps a status of the engine to the status of this application. */
static enum sample_iot_status status_of_engine(enum fkv_status status)
{
    switch (status) {
    case FKV_OK:
        return SAMPLE_IOT_STATUS_OK;
    case FKV_NOT_FOUND:
        return SAMPLE_IOT_STATUS_NOT_FOUND;
    case FKV_BUFFER_TOO_SMALL:
        return SAMPLE_IOT_STATUS_BUFFER_TOO_SMALL;
    default:
        return SAMPLE_IOT_STATUS_STORE_ERROR;
    }
}

/* Copies the first length bytes of text to bytes. The caller gives room for length bytes. */
static void copy_text(uint8_t *bytes, const char *text, size_t length)
{
    for (size_t index = 0U; index < length; ++index) {
        bytes[index] = (uint8_t)text[index];
    }
}

/* Writes prefix and the eight lowercase hexadecimal digits of sequence to key. The caller gives a
 * key of at least the prefix length plus the digit count. */
static void put_sequence_key(const char *prefix, size_t prefix_length, uint32_t sequence,
                             uint8_t *key)
{
    copy_text(key, prefix, prefix_length);
    for (size_t digit = 0U; digit < SAMPLE_IOT_SEQUENCE_DIGITS; ++digit) {
        const size_t shift =
            (SAMPLE_IOT_SEQUENCE_DIGITS - 1U - digit) * SAMPLE_IOT_HEX_BITS_PER_DIGIT;
        key[prefix_length + digit] =
            (uint8_t)hex_digits[(sequence >> shift) & SAMPLE_IOT_HEX_DIGIT_MASK];
    }
}

/* The simulated reading of sample sequence, in hundredths of a degree: a base plus the remainder of
 * sequence times the step, modulo the span. */
static uint32_t temperature_of(uint32_t sequence)
{
    const uint64_t offset = ((uint64_t)sequence * SAMPLE_IOT_TEMPERATURE_STEP_CENTI_C) %
                            SAMPLE_IOT_TEMPERATURE_SPAN_CENTI_C;
    return SAMPLE_IOT_TEMPERATURE_BASE_CENTI_C + (uint32_t)offset;
}

static void put_u32_le(uint8_t *bytes, uint32_t value)
{
    for (size_t index = 0U; index < SAMPLE_IOT_READING_BYTES; ++index) {
        bytes[index] = (uint8_t)((value >> (index * SAMPLE_IOT_BYTE_BITS)) & SAMPLE_IOT_BYTE_MASK);
    }
}

static uint32_t get_u32_le(const uint8_t *bytes)
{
    uint32_t value = 0U;
    for (size_t index = 0U; index < SAMPLE_IOT_READING_BYTES; ++index) {
        value |= (uint32_t)bytes[index] << (index * SAMPLE_IOT_BYTE_BITS);
    }
    return value;
}

/* Appends the event of sequence: its key and the fixed text of an event. */
static enum sample_iot_status append_event(struct fkv_store *store, uint32_t sequence)
{
    uint8_t key[FKV_MAX_KEY_BYTES];
    const size_t prefix_length = SAMPLE_IOT_PREFIX_LENGTH(event_prefix);
    put_sequence_key(event_prefix, prefix_length, sequence, key);
    return status_of_engine(fkv_put(store, key, prefix_length + SAMPLE_IOT_SEQUENCE_DIGITS,
                                    (const uint8_t *)event_text,
                                    SAMPLE_IOT_PREFIX_LENGTH(event_text)));
}

/* Returns true when name has between one and SAMPLE_IOT_SETTING_NAME_MAX_BYTES bytes. */
static bool setting_name_is_valid(const char *name)
{
    const size_t length = strlen(name);
    return length > 0U && length <= SAMPLE_IOT_SETTING_NAME_MAX_BYTES;
}

/* Writes the key of the setting name to key and returns its length. The caller checks the name. */
static size_t put_setting_key(const char *name, uint8_t *key)
{
    const size_t prefix_length = SAMPLE_IOT_PREFIX_LENGTH(setting_prefix);
    const size_t name_length = strlen(name);
    copy_text(key, setting_prefix, prefix_length);
    copy_text(key + prefix_length, name, name_length);
    return prefix_length + name_length;
}

enum sample_iot_status sample_iot_record_cycle(struct fkv_store *store, uint32_t sequence)
{
    if (store == NULL) {
        return SAMPLE_IOT_STATUS_INVALID_ARGUMENT;
    }
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[SAMPLE_IOT_READING_BYTES];
    const size_t prefix_length = SAMPLE_IOT_PREFIX_LENGTH(sensor_prefix);
    put_sequence_key(sensor_prefix, prefix_length, sequence, key);
    put_u32_le(value, temperature_of(sequence));
    const enum sample_iot_status status = status_of_engine(
        fkv_put(store, key, prefix_length + SAMPLE_IOT_SEQUENCE_DIGITS, value, sizeof(value)));
    if (status != SAMPLE_IOT_STATUS_OK || sequence % SAMPLE_IOT_EVENT_PERIOD_CYCLES != 0U) {
        return status;
    }
    return append_event(store, sequence);
}

enum sample_iot_status sample_iot_read_reading(const struct fkv_store *store, uint32_t sequence,
                                               uint32_t *temperature_centi_c_out)
{
    if (store == NULL || temperature_centi_c_out == NULL) {
        return SAMPLE_IOT_STATUS_INVALID_ARGUMENT;
    }
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[SAMPLE_IOT_READING_BYTES];
    size_t length = 0U;
    const size_t prefix_length = SAMPLE_IOT_PREFIX_LENGTH(sensor_prefix);
    put_sequence_key(sensor_prefix, prefix_length, sequence, key);
    const enum fkv_status status = fkv_get(store, key, prefix_length + SAMPLE_IOT_SEQUENCE_DIGITS,
                                           value, sizeof(value), &length);
    if (status == FKV_BUFFER_TOO_SMALL) {
        return SAMPLE_IOT_STATUS_CORRUPT;
    }
    if (status != FKV_OK) {
        return status_of_engine(status);
    }
    if (length != SAMPLE_IOT_READING_BYTES) {
        return SAMPLE_IOT_STATUS_CORRUPT;
    }
    *temperature_centi_c_out = get_u32_le(value);
    return SAMPLE_IOT_STATUS_OK;
}

enum sample_iot_status sample_iot_store_setting(struct fkv_store *store, const char *name,
                                                const char *value)
{
    if (store == NULL || name == NULL || value == NULL || !setting_name_is_valid(name)) {
        return SAMPLE_IOT_STATUS_INVALID_ARGUMENT;
    }
    const size_t value_length = strlen(value);
    if (value_length == 0U || value_length > SAMPLE_IOT_VALUE_MAX_BYTES) {
        return SAMPLE_IOT_STATUS_INVALID_ARGUMENT;
    }
    uint8_t key[FKV_MAX_KEY_BYTES];
    const size_t key_length = put_setting_key(name, key);
    return status_of_engine(fkv_put(store, key, key_length, (const uint8_t *)value, value_length));
}

enum sample_iot_status sample_iot_read_setting(const struct fkv_store *store, const char *name,
                                               char *value, size_t capacity, size_t *length_out)
{
    if (store == NULL || name == NULL || value == NULL || length_out == NULL ||
        !setting_name_is_valid(name) || capacity == 0U) {
        return SAMPLE_IOT_STATUS_INVALID_ARGUMENT;
    }
    uint8_t key[FKV_MAX_KEY_BYTES];
    const size_t key_length = put_setting_key(name, key);
    size_t length = 0U;
    /* One byte of the capacity stays free for the terminating zero. */
    const enum fkv_status status =
        fkv_get(store, key, key_length, (uint8_t *)value, capacity - 1U, &length);
    if (status != FKV_OK) {
        return status_of_engine(status);
    }
    value[length] = '\0';
    *length_out = length;
    return SAMPLE_IOT_STATUS_OK;
}

enum sample_iot_status sample_iot_count_events(const struct fkv_store *store, size_t *count_out)
{
    if (store == NULL || count_out == NULL) {
        return SAMPLE_IOT_STATUS_INVALID_ARGUMENT;
    }
    struct fkv_iterator iterator;
    const enum fkv_status begin_status = fkv_iterator_begin_prefix(
        store, (const uint8_t *)event_prefix, SAMPLE_IOT_PREFIX_LENGTH(event_prefix), &iterator);
    if (begin_status != FKV_OK) {
        return status_of_engine(begin_status);
    }
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[SAMPLE_IOT_VALUE_MAX_BYTES];
    size_t count = 0U;
    for (;;) {
        size_t key_length = 0U;
        size_t value_length = 0U;
        const enum fkv_status status = fkv_iterator_next(&iterator, key, sizeof(key), &key_length,
                                                         value, sizeof(value), &value_length);
        if (status == FKV_NOT_FOUND) {
            break;
        }
        if (status != FKV_OK) {
            return status_of_engine(status);
        }
        ++count;
    }
    *count_out = count;
    return SAMPLE_IOT_STATUS_OK;
}

/* The expected readings of the cycles below SAMPLE_IOT_CYCLE_COUNT, in hundredths of a degree. They
 * are derived by hand from the formula of temperature_of: 2000 + (sequence * 37) mod 500. */
static const uint32_t expected_centi_c[SAMPLE_IOT_CYCLE_COUNT] = {
    2000U, 2037U, 2074U, 2111U, 2148U, 2185U, 2222U, 2259U, 2296U, 2333U, 2370U, 2407U,
    2444U, 2481U, 2018U, 2055U, 2092U, 2129U, 2166U, 2203U, 2240U, 2277U, 2314U, 2351U};

/* Finds the readings that the store holds from sequence 0 up to the first absent one. Each
 * recovered reading must equal its expected value, and no reading may follow the first absent one.
 * Writes the number of recovered readings into readings_out. */
static enum sample_iot_status check_reading_prefix(const struct fkv_store *store,
                                                   size_t *readings_out)
{
    size_t readings = 0U;
    uint32_t temperature_centi_c = 0U;
    enum sample_iot_status status;

    while (readings < SAMPLE_IOT_CYCLE_COUNT) {
        status = sample_iot_read_reading(store, (uint32_t)readings, &temperature_centi_c);
        if (status == SAMPLE_IOT_STATUS_NOT_FOUND) {
            break;
        }
        if (status != SAMPLE_IOT_STATUS_OK) {
            return status;
        }
        if (temperature_centi_c != expected_centi_c[readings]) {
            return SAMPLE_IOT_STATUS_CORRUPT;
        }
        ++readings;
    }
    for (size_t sequence = readings; sequence < SAMPLE_IOT_CYCLE_COUNT; ++sequence) {
        status = sample_iot_read_reading(store, (uint32_t)sequence, &temperature_centi_c);
        if (status == SAMPLE_IOT_STATUS_OK) {
            return SAMPLE_IOT_STATUS_CORRUPT;
        }
        if (status != SAMPLE_IOT_STATUS_NOT_FOUND) {
            return status;
        }
    }
    *readings_out = readings;
    return SAMPLE_IOT_STATUS_OK;
}

/* Checks the events of the recovered readings: the event of each fourth sequence number below
 * readings must hold the text, except that the event of the last recovered reading may be absent.
 * Writes the number of events found into events_out and whether the last event is absent into
 * last_missing_out. */
static enum sample_iot_status check_events(const struct fkv_store *store, size_t readings,
                                           size_t *events_out, bool *last_missing_out)
{
    uint8_t key[FKV_MAX_KEY_BYTES];
    uint8_t value[SAMPLE_IOT_VALUE_MAX_BYTES];
    const size_t prefix_length = SAMPLE_IOT_PREFIX_LENGTH(event_prefix);
    const size_t text_length = SAMPLE_IOT_PREFIX_LENGTH(event_text);
    size_t events = 0U;
    bool last_missing = false;

    for (size_t sequence = 0U; sequence < readings; sequence += SAMPLE_IOT_EVENT_PERIOD_CYCLES) {
        size_t length = 0U;
        put_sequence_key(event_prefix, prefix_length, (uint32_t)sequence, key);
        const enum fkv_status status = fkv_get(
            store, key, prefix_length + SAMPLE_IOT_SEQUENCE_DIGITS, value, sizeof(value), &length);
        if (status == FKV_NOT_FOUND && sequence == readings - 1U) {
            last_missing = true;
            continue;
        }
        if (status == FKV_NOT_FOUND || status == FKV_BUFFER_TOO_SMALL) {
            return SAMPLE_IOT_STATUS_CORRUPT;
        }
        if (status != FKV_OK) {
            return status_of_engine(status);
        }
        if (length != text_length || memcmp(value, event_text, text_length) != 0) {
            return SAMPLE_IOT_STATUS_CORRUPT;
        }
        ++events;
    }
    *events_out = events;
    *last_missing_out = last_missing;
    return SAMPLE_IOT_STATUS_OK;
}

enum sample_iot_status sample_iot_check_start_up(const struct fkv_store *store,
                                                 struct sample_iot_start_up_report *report_out)
{
    if (store == NULL || report_out == NULL) {
        return SAMPLE_IOT_STATUS_INVALID_ARGUMENT;
    }
    struct sample_iot_start_up_report report = {0U, 0U, false};
    size_t stored_events = 0U;
    enum sample_iot_status status = check_reading_prefix(store, &report.readings_recovered);
    if (status == SAMPLE_IOT_STATUS_OK) {
        status = check_events(store, report.readings_recovered, &report.events_recovered,
                              &report.last_event_missing);
    }
    if (status == SAMPLE_IOT_STATUS_OK) {
        status = sample_iot_count_events(store, &stored_events);
    }
    if (status != SAMPLE_IOT_STATUS_OK) {
        return status;
    }
    if (stored_events != report.events_recovered) {
        return SAMPLE_IOT_STATUS_CORRUPT;
    }
    *report_out = report;
    return SAMPLE_IOT_STATUS_OK;
}

uint32_t sample_iot_resume_sequence(const struct sample_iot_start_up_report *report)
{
    return report->readings_recovered > 0U ? (uint32_t)(report->readings_recovered - 1U) : 0U;
}
