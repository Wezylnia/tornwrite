#include <stdlib.h>
#include <string.h>

#include <choice/choice.h>
#include <scan/deferred_case.h>
#include <scan/replay.h>
#include <scan/sample.h>

#include "scan_internal.h"

/* The details of a sample result in which no sample violated a rule. */
#define SCAN_SAMPLE_NO_VIOLATION_DETAILS "no sample violated an oracle rule"

/* The inputs of one sampled cut, with the campaign and the preload plan that its samples run in. A
 * per-byte request also holds the cut state that its samples share; the per-bit model has none. */
struct sample_request {
    const struct scan_target *target;
    const struct scan_config *config;
    struct scan_campaign campaign;
    struct scan_preload_plan plan;
    uint64_t cut_operation_index;
    uint64_t offset;
    enum scan_sample_model model;
    uint32_t max_value_changes;
    uint64_t sample_count;
    struct scan_deferred_cut *cut;
};

/* Stores a copy of the choices that `driver` recorded in `result`, as the choices of the first
 * violating sample. */
static enum scan_status scan_keep_sample_choices(const struct choice_driver *driver,
                                                 struct scan_sample_result *result)
{
    const uint32_t *values = NULL;
    size_t count = 0U;
    if (choice_get_recorded(driver, &values, &count) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_DEVICE_ERROR;
    }
    uint32_t *copy = NULL;
    if (count > 0U) {
        copy = malloc(count * sizeof(*copy));
        if (copy == NULL) {
            return SCAN_STATUS_NO_MEMORY;
        }
        memcpy(copy, values, count * sizeof(*copy));
    }
    result->choices = copy;
    result->choice_count = count;
    return SCAN_STATUS_OK;
}

/* Runs one sample of `request` with `driver`. Stores the violated rule and its details in
 * `*rule_out` and `*details_out`, and NULL in `*rule_out` when the sample passed. */
static enum scan_status scan_run_sample(const struct sample_request *request,
                                        struct choice_driver *driver, const char **rule_out,
                                        const char **details_out)
{
    if (request->model == SCAN_SAMPLE_PER_BIT) {
        struct scan_replay_result replay = {0};
        const enum scan_status status = scan_run_torn_program_at(
            &request->campaign, request->config->workload_seed, request->cut_operation_index,
            request->config->program_settles_unstable_bits, driver, &replay);
        *rule_out = replay.violation_rule;
        *details_out = replay.details;
        return status;
    }
    struct scan_deferred_result deferred = {0};
    const enum scan_status status = scan_deferred_cut_run(request->cut, driver, NULL, &deferred);
    *rule_out = deferred.violation_rule;
    *details_out = deferred.details;
    return status;
}

/* Records one sample in `result`: counts it when it violated a rule, and keeps the first violating
 * sample's rule, details and choices. */
static enum scan_status scan_tally_sample(uint64_t sample_index, const struct choice_driver *driver,
                                          const char *rule, const char *details,
                                          struct scan_sample_result *result)
{
    if (rule == NULL) {
        return SCAN_STATUS_OK;
    }
    ++result->violating_sample_count;
    if (result->first_violation_sample != 0U) {
        return SCAN_STATUS_OK;
    }
    result->first_violation_sample = sample_index + 1U;
    result->violation_rule = rule;
    result->details = details;
    return scan_keep_sample_choices(driver, result);
}

/* Finds the preload plan of the request's configuration, the campaign that its samples run in, and
 * the offset of the cut in that campaign. A per-byte request also creates the cut state that its
 * samples share. Returns INVALID_ARGUMENT when the plan is not reached and when the cut is not a
 * program operation of the update. */
static enum scan_status scan_prepare_request(struct sample_request *request)
{
    enum scan_status status = scan_plan_preload(request->target, request->config, &request->plan);
    if (status != SCAN_STATUS_OK) {
        return status;
    }
    if (!request->plan.reached) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    request->campaign = (struct scan_campaign){
        .target = request->target,
        .geometry = request->config->flash_geometry,
        .erase_starts_with_pre_program = request->config->erase_starts_with_pre_program,
        .retry_interrupted_update = request->config->retry_interrupted_update,
        .filler_put_count = request->plan.filler_put_count,
        .preload_before_update = request->config->preload_before_update,
        .resident_keys = request->config->resident_keys,
    };
    if (request->model == SCAN_SAMPLE_PER_BYTE) {
        status = scan_deferred_cut_create(request->target, request->config, &request->plan,
                                          request->cut_operation_index, request->max_value_changes,
                                          &request->cut);
        if (status != SCAN_STATUS_OK) {
            return status;
        }
    }
    return scan_torn_program_offset(&request->campaign, request->config->workload_seed,
                                    request->cut_operation_index, &request->offset);
}

/* Draws the sample with the number `sample_index` of `request` and tallies it into `result_out`.
 * The sample's driver is seeded with the workload seed plus the offset plus the sample index
 * shifted by 32 bits. */
static enum scan_status scan_draw_sample(const struct sample_request *request,
                                         uint64_t sample_index,
                                         struct scan_sample_result *result_out)
{
    struct choice_driver *driver = NULL;
    const uint64_t seed = request->config->workload_seed + request->offset + (sample_index << 32U);
    if (choice_create_random(seed, &driver) != CHOICE_STATUS_OK) {
        return SCAN_STATUS_NO_MEMORY;
    }
    const char *rule = NULL;
    const char *details = NULL;
    enum scan_status status = scan_run_sample(request, driver, &rule, &details);
    if (status == SCAN_STATUS_OK) {
        status = scan_tally_sample(sample_index, driver, rule, details, result_out);
    }
    choice_driver_destroy(driver);
    return status;
}

/* Draws every sample of `request` in order, and tallies them into `result_out`. */
static enum scan_status scan_draw_samples(const struct sample_request *request,
                                          struct scan_sample_result *result_out)
{
    enum scan_status status = SCAN_STATUS_OK;
    for (uint64_t sample = 0U; status == SCAN_STATUS_OK && sample < request->sample_count;
         ++sample) {
        status = scan_draw_sample(request, sample, result_out);
    }
    return status;
}

void scan_sample_result_destroy(struct scan_sample_result *result)
{
    if (result == NULL) {
        return;
    }
    free(result->choices);
    result->choices = NULL;
    result->choice_count = 0U;
}

enum scan_status scan_sample_cut(const struct scan_target *target, const struct scan_config *config,
                                 uint64_t cut_operation_index, enum scan_sample_model model,
                                 uint32_t max_value_changes, uint64_t sample_count,
                                 struct scan_sample_result *result_out)
{
    if (result_out == NULL) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    *result_out = (struct scan_sample_result){0};
    if (target == NULL || config == NULL || cut_operation_index == 0U || sample_count == 0U ||
        (model != SCAN_SAMPLE_PER_BIT && model != SCAN_SAMPLE_PER_BYTE) ||
        !target->supports_geometry(&config->flash_geometry)) {
        return SCAN_STATUS_INVALID_ARGUMENT;
    }
    struct sample_request request = {
        .target = target,
        .config = config,
        .cut_operation_index = cut_operation_index,
        .model = model,
        .max_value_changes = max_value_changes,
        .sample_count = sample_count,
    };
    enum scan_status status = scan_prepare_request(&request);
    if (status == SCAN_STATUS_OK) {
        status = scan_draw_samples(&request, result_out);
    }
    scan_deferred_cut_destroy(request.cut);
    if (status != SCAN_STATUS_OK) {
        scan_sample_result_destroy(result_out);
        *result_out = (struct scan_sample_result){0};
        return status;
    }
    result_out->sample_count = sample_count;
    if (result_out->violation_rule == NULL) {
        result_out->details = SCAN_SAMPLE_NO_VIOLATION_DETAILS;
    }
    return SCAN_STATUS_OK;
}
