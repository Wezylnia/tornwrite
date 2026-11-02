#include "unstable_bit/unstable_bit_compare.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <flashdb_kv/scan_target.h>
#include <flashkv_kv/scan_target.h>
#include <scan/target.h>

#define UNSTABLE_BIT_NO_VIOLATION_MARK "\"violation_rule\":null"

/* Copies a violating record line, without its line feed, into the next kept slot of side. Returns
 * TOO_MANY_VIOLATIONS when every slot is taken. */
static enum unstable_bit_status keep_record(struct unstable_bit_side *side, const char *line)
{
    if (side->kept_record_count >= UNSTABLE_BIT_MAX_KEPT_RECORDS) {
        return UNSTABLE_BIT_STATUS_TOO_MANY_VIOLATIONS;
    }
    char *slot = side->kept_records[side->kept_record_count];
    const size_t length = strcspn(line, "\n");
    memcpy(slot, line, length);
    slot[length] = '\0';
    ++side->kept_record_count;
    return UNSTABLE_BIT_STATUS_OK;
}

/* Keeps one line of the campaign's stream unless it is a clean record. A line that holds no line
 * feed and is not the last line of the stream does not fit the buffer. */
static enum unstable_bit_status keep_line(struct unstable_bit_side *side, const char *line,
                                          FILE *stream)
{
    const bool line_is_complete = strchr(line, '\n') != NULL || feof(stream) != 0;
    if (!line_is_complete) {
        return UNSTABLE_BIT_STATUS_RECORD_TOO_LONG;
    }
    if (strstr(line, UNSTABLE_BIT_NO_VIOLATION_MARK) != NULL) {
        return UNSTABLE_BIT_STATUS_OK;
    }
    return keep_record(side, line);
}

/* Reads the campaign's stream from its start and keeps its violating records. The kept records must
 * match the summary's violation count. */
static enum unstable_bit_status keep_violations(FILE *stream, struct unstable_bit_side *side)
{
    char line[UNSTABLE_BIT_RECORD_BYTES];
    enum unstable_bit_status status = UNSTABLE_BIT_STATUS_OK;
    while (status == UNSTABLE_BIT_STATUS_OK && fgets(line, sizeof(line), stream) != NULL) {
        status = keep_line(side, line, stream);
    }
    if (status == UNSTABLE_BIT_STATUS_OK && ferror(stream) != 0) {
        return UNSTABLE_BIT_STATUS_IO_ERROR;
    }
    if (status == UNSTABLE_BIT_STATUS_OK && side->kept_record_count != side->violation_count) {
        return UNSTABLE_BIT_STATUS_RECORDS_DISAGREE;
    }
    return status;
}

/* Runs the default campaign of one target into a temporary stream, and keeps its violating records.
 * The stream is closed on every path, and a failure to close it is reported unless a failure is
 * already reported. */
static enum unstable_bit_status run_side(const struct scan_target *target,
                                         const struct scan_config *config,
                                         struct unstable_bit_side *side)
{
    FILE *stream = tmpfile();
    if (stream == NULL) {
        return UNSTABLE_BIT_STATUS_IO_ERROR;
    }
    struct scan_summary summary = {0};
    enum unstable_bit_status status = UNSTABLE_BIT_STATUS_OK;
    if (scan_run_campaign(target, config, stream, &summary) != SCAN_STATUS_OK) {
        status = UNSTABLE_BIT_STATUS_SCAN_FAILED;
    } else if (fseek(stream, 0L, SEEK_SET) != 0) {
        status = UNSTABLE_BIT_STATUS_IO_ERROR;
    } else {
        side->record_count = summary.record_count;
        side->violation_count = summary.violation_count;
        side->kept_record_count = 0U;
        status = keep_violations(stream, side);
    }
    if (fclose(stream) != 0 && status == UNSTABLE_BIT_STATUS_OK) {
        status = UNSTABLE_BIT_STATUS_IO_ERROR;
    }
    return status;
}

enum unstable_bit_status unstable_bit_compare(const struct scan_config *config,
                                              struct unstable_bit_comparison *comparison_out)
{
    if (config == NULL || comparison_out == NULL) {
        return UNSTABLE_BIT_STATUS_INVALID_ARGUMENT;
    }
    memset(comparison_out, 0, sizeof(*comparison_out));
    const enum unstable_bit_status flashdb_status =
        run_side(flashdb_scan_target(), config, &comparison_out->flashdb);
    if (flashdb_status != UNSTABLE_BIT_STATUS_OK) {
        return flashdb_status;
    }
    return run_side(flashkv_scan_target(), config, &comparison_out->engine);
}
