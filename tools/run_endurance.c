/* Runs the endurance measure of one storage library for one seed of the standard comparison, one
 * mix of operations and one endurance, and writes its comparison_endurance record to the file named
 * by the last argument. The endurance is the erases per sector at which a sector wears out in the
 * run. The summary line goes to standard output. */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <comparison/endurance.h>

#include "scan_cli.h"

/* The arguments after the program name: library, seed, mix, endurance, operation cap and output. */
#define RUN_ENDURANCE_ARGUMENTS 7

/* The key count of the overwrite mix: few keys, so that each key is rewritten often and the same
 * sectors wear. */
#define RUN_ENDURANCE_OVERWRITE_KEY_COUNT 4U

/* The characters that hold an operation index in decimal, or "none", and the end of the string. */
#define RUN_ENDURANCE_EVENT_TEXT_BYTES 21U

/* One mix of operations. A key count of 0 keeps the key count of the standard configuration. */
struct run_endurance_mix {
    const char *name;
    uint32_t key_count;
    struct wl_mix weights;
};

static const struct run_endurance_mix run_endurance_mixes[] = {
    {"comparison", 0U, {{1U, 1U, 1U, 0U, 0U, 0U, 0U, 0U, 0U}}},
    {"overwrite", RUN_ENDURANCE_OVERWRITE_KEY_COUNT, {{1U, 8U, 1U, 0U, 0U, 0U, 0U, 0U, 0U}}},
};

/* The words of one run that name its measure. */
struct run_endurance_request {
    const struct scan_target *target;
    const struct run_endurance_mix *mix;
    uint64_t seed;
    uint64_t endurance_erases;
    uint32_t operation_cap;
};

/* Returns the mix named `name`, or NULL when no mix has that name. */
static const struct run_endurance_mix *run_endurance_find_mix(const char *name)
{
    for (size_t index = 0U; index < sizeof(run_endurance_mixes) / sizeof(run_endurance_mixes[0]);
         ++index) {
        if (strcmp(run_endurance_mixes[index].name, name) == 0) {
            return &run_endurance_mixes[index];
        }
    }
    return NULL;
}

/* Writes the operation index of `event`, or "none", to `text`, which holds
 * RUN_ENDURANCE_EVENT_TEXT_BYTES characters. */
static void run_endurance_format_event(char *text, const struct comparison_endurance_event *event)
{
    /* Both texts fit in the buffer, so the results need no check. */
    if (event->reached) {
        (void)snprintf(text, RUN_ENDURANCE_EVENT_TEXT_BYTES, "%" PRIu64, event->operation_index);
    } else {
        (void)snprintf(text, RUN_ENDURANCE_EVENT_TEXT_BYTES, "none");
    }
}

/* Prints the summary line: the operations run, the stop reason, the totals and the operation of
 * each event but the stop. */
static bool run_endurance_print_summary(const struct comparison_endurance *endurance)
{
    char failed[RUN_ENDURANCE_EVENT_TEXT_BYTES];
    char error[RUN_ENDURANCE_EVENT_TEXT_BYTES];
    char lost[RUN_ENDURANCE_EVENT_TEXT_BYTES];

    run_endurance_format_event(
        failed, &endurance->events[COMPARISON_ENDURANCE_EVENT_FAILED_FLASH_OPERATION]);
    run_endurance_format_event(error,
                               &endurance->events[COMPARISON_ENDURANCE_EVENT_USER_VISIBLE_ERROR]);
    run_endurance_format_event(lost,
                               &endurance->events[COMPARISON_ENDURANCE_EVENT_LOST_ACKNOWLEDGEMENT]);
    return printf("operations_run=%" PRIu64 " stop_reason=%s failed_flash_operations=%" PRIu64
                  " refused_puts=%" PRIu64
                  " first_failed_flash_operation=%s first_user_visible_error=%s"
                  " first_lost_acknowledgement=%s\n",
                  endurance->operations_run, comparison_endurance_stop_name(endurance->stop_reason),
                  endurance->failed_flash_operation_count, endurance->refused_put_count, failed,
                  error, lost) >= 0;
}

/* Fills the configuration of the run: the standard comparison for the seed, with the endurance, the
 * operation cap and the key count of the mix. */
static enum comparison_status run_endurance_configure(const struct run_endurance_request *request,
                                                      struct comparison_config *config_out)
{
    const enum comparison_status status = comparison_standard_config(config_out, request->seed);

    if (status == COMPARISON_STATUS_OK) {
        config_out->profile.endurance_erases = request->endurance_erases;
        config_out->operation_count = request->operation_cap;
        config_out->key_count =
            request->mix->key_count != 0U ? request->mix->key_count : config_out->key_count;
    }
    return status;
}

/* Runs the measure and writes its record and the summary line. */
static int run_endurance_measure(const struct run_endurance_request *request, FILE *output)
{
    struct comparison_config config = {0};
    const struct comparison_library library = {.target = request->target, .key_limit = 0U};
    struct comparison_endurance endurance = {0};
    enum comparison_status status = run_endurance_configure(request, &config);

    if (status == COMPARISON_STATUS_OK) {
        status =
            comparison_measure_endurance(&config, &request->mix->weights, &library, &endurance);
    }
    if (status == COMPARISON_STATUS_OK) {
        status = comparison_write_endurance_record(output, request->target->name, &config,
                                                   &request->mix->weights, &endurance);
    }
    if (status != COMPARISON_STATUS_OK) {
        scan_cli_diagnose("Endurance run failed (status=%d)\n", (int)status);
        comparison_endurance_destroy(&endurance);
        return EXIT_FAILURE;
    }
    const bool printed = run_endurance_print_summary(&endurance);

    comparison_endurance_destroy(&endurance);
    return printed ? EXIT_SUCCESS : EXIT_FAILURE;
}

/* Runs the tool on an open output and closes it. */
static int run_endurance_and_close(const struct run_endurance_request *request, FILE *output)
{
    const int run_status = run_endurance_measure(request, output);
    const int flush_status = fflush(output);
    const int close_status = fclose(output);

    if (flush_status != 0 || close_status != 0) {
        scan_cli_diagnose("Could not write the output (flush=%d, close=%d)\n", flush_status,
                          close_status);
        return EXIT_FAILURE;
    }
    return run_status;
}

int main(int argc, char **argv)
{
    struct run_endurance_request request = {0};

    if (argc != RUN_ENDURANCE_ARGUMENTS) {
        scan_cli_diagnose("Usage: %s <library> <seed> <comparison|overwrite> <endurance-erases> "
                          "<operation-cap> <output.jsonl>\n",
                          argv[0]);
        return EXIT_FAILURE;
    }
    request.target = scan_cli_find_target(argv[1]);
    request.mix = run_endurance_find_mix(argv[3]);
    if (request.target == NULL || request.mix == NULL) {
        scan_cli_diagnose("Unknown library or mix: %s %s\n", argv[1], argv[3]);
        return EXIT_FAILURE;
    }
    if (!scan_cli_parse_uint64(argv[2], &request.seed) ||
        !scan_cli_parse_uint64(argv[4], &request.endurance_erases) ||
        !scan_cli_parse_uint32(argv[5], &request.operation_cap)) {
        scan_cli_diagnose("Invalid seed, endurance or operation cap\n");
        return EXIT_FAILURE;
    }
    FILE *output = fopen(argv[6], "wb");
    if (output == NULL) {
        perror("Could not open the endurance output");
        return EXIT_FAILURE;
    }
    return run_endurance_and_close(&request, output);
}
