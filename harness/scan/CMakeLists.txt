flash_durability_add_module(scan
    SOURCES src/scan.c src/case.c src/fault_cases.c src/record.c src/replay.c
    DEPENDS jsonl choice flashsim kvapi workload refmodel oracle
)
