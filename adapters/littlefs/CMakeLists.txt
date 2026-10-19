flash_durability_add_module(littlefs_kv
    SOURCES src/littlefs_kv.c
    DEPENDS flashsim kvapi littlefs_vendor
)

# Scan target: the only part of the LittleFS adapter that knows the scanner.
flash_durability_add_module(littlefs_scan_target
    SOURCES src/scan_target.c
    DEPENDS littlefs_kv scan
)
