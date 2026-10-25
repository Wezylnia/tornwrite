#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <flashsim/trace.h>
#include <flashsim/trace_replay.h>
#include <jsonl/jsonl.h>

/* The record schema version of docs/record-schema.md. */
#define FSIM_TRACE_SCHEMA_VERSION 1U

static const char *fsim_trace_operation_name(enum fsim_trace_operation operation)
{
    switch (operation) {
    case FSIM_TRACE_OPERATION_INVALID:
        return NULL;
    case FSIM_TRACE_OPERATION_READ:
        return "read";
    case FSIM_TRACE_OPERATION_PROGRAM:
        return "program";
    case FSIM_TRACE_OPERATION_ERASE:
        return "erase";
    }
    return NULL;
}

/* Maps a builder status to the simulator status with the same meaning. */
static enum fsim_status fsim_status_from_jsonl(enum jsonl_status status)
{
    static const struct {
        enum jsonl_status from;
        enum fsim_status to;
    } mapping[] = {
        {JSONL_STATUS_OK, FSIM_STATUS_OK},
        {JSONL_STATUS_INVALID_ARGUMENT, FSIM_STATUS_INVALID_ARGUMENT},
        {JSONL_STATUS_NO_MEMORY, FSIM_STATUS_NO_MEMORY},
        {JSONL_STATUS_COUNTER_OVERFLOW, FSIM_STATUS_COUNTER_OVERFLOW},
        {JSONL_STATUS_IO_ERROR, FSIM_STATUS_IO_ERROR},
    };
    for (size_t index = 0U; index < sizeof(mapping) / sizeof(mapping[0]); ++index) {
        if (mapping[index].from == status) {
            return mapping[index].to;
        }
    }
    return FSIM_STATUS_IO_ERROR;
}

static enum jsonl_status fsim_build_flash_operation(struct jsonl_record *json,
                                                    uint64_t operation_index,
                                                    const char *operation_name,
                                                    uint64_t address_bytes, uint64_t length_bytes,
                                                    int32_t result)
{
    enum jsonl_status status = jsonl_begin_object(json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "schema_version", FSIM_TRACE_SCHEMA_VERSION);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "flash_operation");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operation_index", operation_index);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "operation", operation_name);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "address_bytes", address_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "length_bytes", length_bytes);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_int(json, "result", (int64_t)result);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

enum fsim_status fsim_trace_write_flash_operation(FILE *stream, uint64_t operation_index,
                                                  enum fsim_trace_operation operation,
                                                  uint64_t address_bytes, uint64_t length_bytes,
                                                  int32_t result)
{
    const char *operation_name = fsim_trace_operation_name(operation);
    if (stream == NULL || operation_index == 0U || operation_name == NULL || result > 0) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = fsim_build_flash_operation(json, operation_index, operation_name, address_bytes,
                                            length_bytes, result);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return fsim_status_from_jsonl(status);
}

/* Writes the key sector_erase_counts and the array of the erase count of each sector, in sector
 * order. */
static enum jsonl_status fsim_put_sector_erase_counts(struct jsonl_record *json,
                                                      const struct fsim_device *device,
                                                      size_t sector_count)
{
    enum jsonl_status status = jsonl_key(json, "sector_erase_counts");
    if (status == JSONL_STATUS_OK) {
        status = jsonl_begin_array(json);
    }
    for (size_t sector = 0U; status == JSONL_STATUS_OK && sector < sector_count; ++sector) {
        uint64_t erase_count = 0U;
        if (fsim_get_erase_count(device, sector, &erase_count) != FSIM_STATUS_OK) {
            return JSONL_STATUS_INVALID_ARGUMENT;
        }
        status = jsonl_add_uint(json, erase_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_array(json);
    }
    return status;
}

static enum jsonl_status fsim_build_replay_result(struct jsonl_record *json,
                                                  const struct fsim_device *device,
                                                  size_t sector_count,
                                                  const struct fsim_trace_replay_summary *summary,
                                                  const struct fsim_stats *stats)
{
    enum jsonl_status status = jsonl_begin_object(json);
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "schema_version", FSIM_TRACE_SCHEMA_VERSION);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_string(json, "record_type", "trace_replay_result");
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "operation_count", summary->operation_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "read_count", summary->read_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "program_count", summary->program_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "erase_count", summary->erase_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "nonzero_result_count", summary->nonzero_result_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_put_uint(json, "simulated_time_ns", stats->simulated_time_ns);
    }
    if (status == JSONL_STATUS_OK) {
        status = fsim_put_sector_erase_counts(json, device, sector_count);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_end_object(json);
    }
    return status;
}

enum fsim_status fsim_trace_write_replay_result(FILE *stream, const struct fsim_device *device,
                                                const struct fsim_trace_replay_summary *summary)
{
    struct fsim_geometry geometry = {0U, 0U, 0U, 0U};
    struct fsim_stats stats = {0U, 0U};
    /* The geometry getter refuses a NULL device. */
    if (stream == NULL || summary == NULL ||
        fsim_device_get_geometry(device, &geometry) != FSIM_STATUS_OK ||
        fsim_device_get_stats(device, &stats) != FSIM_STATUS_OK) {
        return FSIM_STATUS_INVALID_ARGUMENT;
    }

    struct jsonl_record *json = NULL;
    enum jsonl_status status = jsonl_record_create(&json);
    if (status == JSONL_STATUS_OK) {
        status = fsim_build_replay_result(json, device, geometry.sector_count, summary, &stats);
    }
    if (status == JSONL_STATUS_OK) {
        status = jsonl_write_line(json, stream);
    }
    jsonl_record_destroy(json);
    return fsim_status_from_jsonl(status);
}
