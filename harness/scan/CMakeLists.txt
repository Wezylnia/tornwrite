flash_durability_add_module(scan
    SOURCES src/scan.c src/case.c src/case_checks.c src/fault_cases.c src/weak_sector.c
            src/record.c src/replay.c src/deferred_case.c
    DEPENDS jsonl choice flashsim kvapi workload refmodel oracle
)
