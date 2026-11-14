flash_durability_add_module(scan
    SOURCES src/scan.c src/case.c src/case_checks.c src/fault_cases.c src/weak_sector.c
            src/record.c src/replay.c src/deferred_case.c src/degradation_case.c src/degradation_record.c
            src/degradation_campaign.c src/preload.c src/residency.c
            src/sample.c src/nested_sweep.c
            src/sample_record.c src/workload_run.c src/workload_sample.c src/workload_record.c
    DEPENDS jsonl choice flashsim kvapi workload refmodel oracle
)
