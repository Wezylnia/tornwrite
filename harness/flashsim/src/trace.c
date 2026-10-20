#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <flashsim/trace.h>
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
