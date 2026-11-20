#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <explore/record.h>
#include <scan/deferred_case.h>
#include <scan/scan.h>
#include <scan/target.h>

#include "scan_cli.h"

/* The longest line of an exploration output, which holds one record with its choice sequence. */
#define REPLAY_MAX_LINE_BYTES (1U << 22)

struct replay_request {
    const struct scan_target *target;
    struct scan_config config;
    uint64_t record_number;
    uint64_t cut_index;
    bool erase_cut;
    uint32_t max_value_changes;
    uint32_t *values;
    size_t value_count;
};

/* Copies the line numbered `number`, counted from 1, of the file at `path` into `line`. Returns
 * false, after a diagnostic, when the file cannot be read or closed, has no such line, or has a
 * line longer than the buffer before that line. */
static bool read_numbered_line(const char *path, uint64_t number, char *line, size_t line_bytes)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        perror("Could not open exploration output");
        return false;
    }
    uint64_t current = 0U;
    bool found = false;
    bool too_long = false;
    while (!found && !too_long && fgets(line, (int)line_bytes, file) != NULL) {
        ++current;
        too_long = strchr(line, '\n') == NULL && !feof(file);
        found = !too_long && current == number;
    }
    if (fclose(file) != 0) {
        perror("Could not close exploration output");
        return false;
    }
    if (too_long) {
        scan_cli_diagnose("Line %llu of the exploration output is longer than %zu bytes\n",
                          (unsigned long long)current, line_bytes);
        return false;
    }
    if (!found) {
        scan_cli_diagnose("The exploration output has no record %llu\n",
                          (unsigned long long)number);
        return false;
    }
    return true;
}

/* Reads the record named by the command line into `request_out`: the library and the geometry, the
 * exploration output, and the number of the record in it. The record gives the seed, the cut index,
 * the value-change bound, the choice sequence, and the workload and switches of the configuration.
 * On failure, a diagnostic is written and `request_out` holds no allocation. */
static bool parse_request(char **arguments, char *line, struct replay_request *request_out)
{
    request_out->target = scan_cli_find_target(arguments[1]);
    const struct fsim_geometry *geometry = scan_cli_find_geometry(arguments[2]);
    if (request_out->target == NULL || geometry == NULL) {
        scan_cli_diagnose("Unknown library or geometry: %s %s\n", arguments[1], arguments[2]);
        return false;
    }
    uint64_t number = 0U;
    if (!scan_cli_parse_uint64(arguments[4], &number) || number == 0U) {
        scan_cli_diagnose("Invalid record number, expected a number from 1: %s\n", arguments[4]);
        return false;
    }
    if (!read_numbered_line(arguments[3], number, line, REPLAY_MAX_LINE_BYTES)) {
        return false;
    }
    struct explore_result_line fields = {0};
    if (explore_read_result_line(line, request_out->target->name, &fields) != SCAN_STATUS_OK) {
        scan_cli_diagnose("Record %llu is not an explore_result line of %s\n",
                          (unsigned long long)number, arguments[1]);
        return false;
    }
    scan_cli_config_from_result_line(geometry, &fields, &request_out->config);
    request_out->record_number = number;
    request_out->cut_index = fields.cut_operation_index;
    request_out->erase_cut = fields.cut_kind == EXPLORE_CUT_ERASE;
    request_out->max_value_changes = fields.limits.max_value_changes;
    request_out->values = fields.choices;
    request_out->value_count = fields.choice_count;
    return true;
}

/* Replays the choice sequence of `request` through a replay driver and writes the outcome of the
 * deferred case to `result_out`. Returns false, after a diagnostic, when the driver cannot be
 * created or the case fails. */
static bool run_replay(const struct replay_request *request,
                       struct scan_deferred_result *result_out)
{
    struct choice_driver *choices = NULL;
    const enum choice_status choice_status =
        choice_create_replay(request->values, request->value_count, &choices);
    if (choice_status != CHOICE_STATUS_OK) {
        scan_cli_diagnose("Could not create the replay driver (status=%d)\n", choice_status);
        return false;
    }
    struct scan_preload_plan plan = {false, 0U};
    enum scan_status status = scan_plan_preload(request->target, &request->config, &plan);
    if (status == SCAN_STATUS_OK && request->erase_cut) {
        status = scan_run_deferred_erase_case_watched(
            request->target, &request->config, &plan, request->cut_index,
            request->max_value_changes, choices, NULL, NULL, result_out);
    } else if (status == SCAN_STATUS_OK) {
        status = scan_run_deferred_case_watched(request->target, &request->config, &plan,
                                                request->cut_index, request->max_value_changes,
                                                choices, NULL, NULL, result_out);
    }
    choice_driver_destroy(choices);
    if (status != SCAN_STATUS_OK) {
        scan_cli_diagnose("Replay failed (status=%d)\n", status);
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        scan_cli_diagnose("Usage: %s <library> <geometry> <explore output.jsonl> "
                          "<record number, counted from 1>\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    char *line = malloc(REPLAY_MAX_LINE_BYTES);
    if (line == NULL) {
        scan_cli_diagnose("Out of memory while reading the exploration output\n");
        return EXIT_FAILURE;
    }
    struct replay_request request = {0};
    const bool parsed = parse_request(argv, line, &request);
    free(line);
    if (!parsed) {
        return EXIT_FAILURE;
    }
    struct scan_deferred_result result = {0};
    const bool replayed = run_replay(&request, &result);
    free(request.values);
    if (!replayed) {
        return EXIT_FAILURE;
    }
    if (result.choices_exhausted) {
        scan_cli_diagnose(
            "The choices of record %llu end before its run does, so the replay is not "
            "that run; only a record with a violating run holds the choices of its "
            "run\n",
            (unsigned long long)request.record_number);
        return EXIT_FAILURE;
    }

    /* A deferred case always takes its cut at a program operation, so the line reports the cut as
     * taken. A replay that reaches this line has not exhausted its choices, and the line keeps the
     * field of replay_scan. */
    const int printed = printf("cut_triggered=1 violation_rule=%s details=%s choices_exhausted=0\n",
                               result.violation_rule != NULL ? result.violation_rule : "none",
                               result.details != NULL ? result.details : "none");
    return printed < 0 ? EXIT_FAILURE : EXIT_SUCCESS;
}
