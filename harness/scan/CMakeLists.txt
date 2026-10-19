flash_durability_add_module(scan
    SOURCES src/scan.c src/record.c
    DEPENDS jsonl choice flashsim littlefs_kv workload refmodel oracle
)
