#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <flashsim/trace_replay.h>

#include "flashsim_internal.h"

/* A record holds 64-bit addresses and lengths, which the replay passes to the device as size_t. The
 * device refuses a range outside its bytes, so nothing else bounds them. */
_Static_assert(SIZE_MAX == UINT64_MAX, "the trace replay needs a 64-bit size_t");

/* The bytes that a replay reads into and programs from: a read fills `read_bytes`, and a program
 * writes the zero bytes of `zero_bytes`. Each holds the whole device. */
struct fsim_replay_buffers {
    uint8_t *zero_bytes;
    uint8_t *read_bytes;
    size_t size_bytes;
};

/* Reads one line of `stream`, without its line end, into `line`, which holds
 * FSIM_TRACE_LINE_MAX_BYTES bytes, and stores its length. Sets `*end_out` when the stream ends
 * before a line starts. A last line needs no line end. Returns INVALID_TRACE for a line longer than
 * FSIM_TRACE_LINE_MAX_BYTES, and IO_ERROR when the stream cannot be read. */
static enum fsim_status fsim_trace_read_line(FILE *stream, char *line, size_t *length_out,
                                             bool *end_out)
{
    size_t length = 0U;
    int next = getc(stream);

    *end_out = false;
    while (next != EOF && next != '\n') {
        if (length == FSIM_TRACE_LINE_MAX_BYTES) {
            return FSIM_STATUS_INVALID_TRACE;
        }
        line[length] = (char)next;
        ++length;
        next = getc(stream);
    }
    if (next == EOF && ferror(stream) != 0) {
        return FSIM_STATUS_IO_ERROR;
    }
    *end_out = next == EOF && length == 0U;
    *length_out = length;
    return FSIM_STATUS_OK;
}

/* Replays an erase: its address is the start of a sector and its length the sector size. */
static enum fsim_status fsim_trace_replay_erase(struct fsim_device *device,
                                                const struct fsim_geometry *geometry,
                                                const struct fsim_trace_record *record)
{
    const uint64_t sector_size_bytes = (uint64_t)geometry->sector_size_bytes;
    if (record->address_bytes % sector_size_bytes != 0U ||
        record->length_bytes != sector_size_bytes) {
        return FSIM_STATUS_INVALID_TRACE;
    }
    return fsim_erase_sector(device, (size_t)(record->address_bytes / sector_size_bytes));
}

/* Replays a read or a program of the range of `record`. */
static enum fsim_status fsim_trace_replay_range(struct fsim_device *device,
                                                const struct fsim_replay_buffers *buffers,
                                                const struct fsim_trace_record *record)
{
    if (record->operation == FSIM_TRACE_OPERATION_READ) {
        return fsim_read(device, (size_t)record->address_bytes, buffers->read_bytes,
                         (size_t)record->length_bytes);
    }
    return fsim_program(device, (size_t)record->address_bytes, buffers->zero_bytes,
                        (size_t)record->length_bytes);
}

/* Applies one record whose result is 0 and counts it when the device accepts it. */
static enum fsim_status fsim_trace_apply_record(struct fsim_device *device,
                                                const struct fsim_geometry *geometry,
                                                const struct fsim_replay_buffers *buffers,
                                                const struct fsim_trace_record *record,
                                                struct fsim_trace_replay_summary *summary)
{
    enum fsim_status status = FSIM_STATUS_INVALID_TRACE;
    uint64_t *kind_count = &summary->erase_count;

    if (record->operation == FSIM_TRACE_OPERATION_ERASE) {
        status = fsim_trace_replay_erase(device, geometry, record);
    } else {
        status = fsim_trace_replay_range(device, buffers, record);
        kind_count = record->operation == FSIM_TRACE_OPERATION_READ ? &summary->read_count
                                                                    : &summary->program_count;
    }
    if (status == FSIM_STATUS_OK) {
        ++summary->operation_count;
        ++*kind_count;
    }
    return status;
}

/* Handles one line: parses it, and applies it or counts it as not applied. */
static enum fsim_status fsim_trace_replay_line(struct fsim_device *device,
                                               const struct fsim_geometry *geometry,
                                               const struct fsim_replay_buffers *buffers,
                                               const char *line, size_t length,
                                               struct fsim_trace_replay_summary *summary)
{
    struct fsim_trace_record record = {0U, FSIM_TRACE_OPERATION_INVALID, 0U, 0U, 0};
    const enum fsim_status status = fsim_trace_parse_record(line, length, &record);
    if (status != FSIM_STATUS_OK) {
        return status;
    }
    if (record.result != 0) {
        ++summary->nonzero_result_count;
        return FSIM_STATUS_OK;
    }
    return fsim_trace_apply_record(device, geometry, buffers, &record, summary);
}

/* Replays every line of `stream`. */
static enum fsim_status fsim_trace_replay_lines(struct fsim_device *device, FILE *stream,
                                                const struct fsim_geometry *geometry,
                                                const struct fsim_replay_buffers *buffers,
                                                struct fsim_trace_replay_summary *summary)
{
    char line[FSIM_TRACE_LINE_MAX_BYTES];
    for (;;) {
        size_t length = 0U;
        bool end = false;
        enum fsim_status status = fsim_trace_read_line(stream, line, &length, &end);
        if (status == FSIM_STATUS_IO_ERROR || end) {
            return status;
        }
        ++summary->record_count;
        if (status == FSIM_STATUS_OK) {
            status = fsim_trace_replay_line(device, geometry, buffers, line, length, summary);
        }
        if (status != FSIM_STATUS_OK) {
            return status;
        }
    }
}

enum fsim_status fsim_trace_replay(struct fsim_device *device, FILE *stream,
                                   struct fsim_trace_replay_summary *summary_out)
{
    if (summary_out != NULL) {
        memset(summary_out, 0, sizeof(*summary_out));
    }
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    /* The geometry getter refuses a NULL device. */
    if (stream == NULL || summary_out == NULL ||
        fsim_device_get_geometry(device, &geometry) != FSIM_STATUS_OK) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }
    struct fsim_replay_buffers buffers = {NULL, NULL,
                                          geometry.sector_size_bytes * geometry.sector_count};
    buffers.zero_bytes = calloc(buffers.size_bytes, sizeof(*buffers.zero_bytes));
    buffers.read_bytes = calloc(buffers.size_bytes, sizeof(*buffers.read_bytes));
    enum fsim_status status = FSIM_STATUS_NO_MEMORY;
    if (buffers.zero_bytes != NULL && buffers.read_bytes != NULL) {
        status = fsim_trace_replay_lines(device, stream, &geometry, &buffers, summary_out);
    }
    free(buffers.read_bytes);
    free(buffers.zero_bytes);
    return status;
}
