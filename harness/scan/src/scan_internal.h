#ifndef SCAN_SCAN_INTERNAL_H
#define SCAN_SCAN_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <choice/choice.h>
#include <flashsim/flashsim.h>
#include <flashsim/trace.h>
#include <kvapi/kvapi.h>
#include <refmodel/refmodel.h>
#include <scan/scan.h>
#include <scan/target.h>
#include <workload/workload.h>

/* Shared by the campaign (scan.c), the case lifecycle (case.c) and the fault cases (fault_cases.c).
 */

enum {
    SCAN_VALUE_OLD_GENERATION = 1,
    SCAN_VALUE_NEW_GENERATION = 2,
    SCAN_KEY_CAPACITY = 1,
    SCAN_BITS_PER_BYTE = 8,
    SCAN_WRITE_CHOICE_CAPACITY = 65536,
    SCAN_INITIAL_TRACE_CAPACITY = 64
};

/* One campaign: the library under test and the flash geometry it runs on. */
struct scan_campaign {
    const struct scan_target *target;
    struct fsim_geometry geometry;
};

/* One flash operation of the uninterrupted update, in completion order. */
struct scan_update_operation {
    enum fsim_trace_operation kind;
    uint64_t address_bytes;
};

/* The operations of the uninterrupted update. The campaign arms torn faults only on operations of
 * a matching kind, so each entry decides which targets exist. */
struct scan_update_trace {
    struct scan_update_operation *operations;
    size_t count;
    size_t capacity;
    bool growth_failed;
};

struct scan_case {
    struct fsim_device *device;
    const struct scan_target *target;
    struct fsim_geometry geometry;
    void *adapter;
    struct ref_model *before;
    struct ref_model *after;
    uint8_t key[WL_KEY_BYTES];
    uint8_t old_value[WL_VALUE_BYTES];
    uint8_t new_value[WL_VALUE_BYTES];
    uint64_t base_operation_count;
};

/* case.c: case lifecycle. */
void scan_destroy_adapter(struct scan_case *scan_case);
struct kv_store scan_case_store(const struct scan_case *scan_case);
enum scan_status scan_case_mount(const struct scan_case *scan_case);
void scan_case_destroy(struct scan_case *scan_case);
enum scan_status scan_case_create(const struct scan_campaign *campaign, uint64_t seed,
                                  struct choice_driver *choices, struct scan_case *scan_case);
enum scan_status scan_case_update(struct scan_case *scan_case);
enum scan_status scan_create_adapter(struct scan_case *scan_case, struct choice_driver *choices);
enum scan_status scan_restart_library(struct scan_case *scan_case, struct choice_driver *choices);

/* fault_cases.c: the fault cases and the weak-sector choice count. */
struct scan_fault_outcome {
    bool triggered;
    const char *rule;
    const char *details;
};

enum scan_status scan_evaluate_fault(struct scan_case *scan_case, struct choice_driver *choices,
                                     uint64_t target_operation_index,
                                     struct scan_fault_outcome *outcome_out);
enum scan_status scan_weak_choice_capacity(const struct fsim_geometry *geometry,
                                           size_t *capacity_out);
enum scan_status scan_clean_target(const struct scan_campaign *campaign, FILE *stream,
                                   uint64_t seed, uint64_t offset, uint32_t phase,
                                   struct scan_summary *summary);
enum scan_status scan_torn_program_target(const struct scan_campaign *campaign, FILE *stream,
                                          uint64_t seed, uint64_t offset,
                                          struct scan_summary *summary);
enum scan_status scan_torn_erase_target(const struct scan_campaign *campaign, FILE *stream,
                                        uint64_t seed, uint64_t offset, size_t sector,
                                        struct scan_summary *summary);
enum scan_status scan_weak_sector_case(const struct scan_campaign *campaign, FILE *stream,
                                       uint64_t seed, size_t choice_capacity,
                                       struct scan_summary *summary);
enum scan_status scan_nested_recovery_case(const struct scan_campaign *campaign, FILE *stream,
                                           uint64_t seed, struct scan_summary *summary);

#endif
