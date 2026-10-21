# Zephyr NVS over flashsim. This directory holds the flash driver that NVS calls, the compatibility
# headers for the Zephyr headers that the pinned sources include, and the kvapi adapter; the library
# sources are compiled from the pinned submodule by the zephyr_nvs_vendor target.
flash_durability_add_module(zephyr_nvs_flash
    SOURCES src/flash_device.c
    DEPENDS flashsim
)
target_include_directories(zephyr_nvs_flash SYSTEM PUBLIC compat)

flash_durability_add_module(zephyr_nvs_kv
    SOURCES src/zephyr_nvs_kv.c
    DEPENDS flashsim kvapi zephyr_nvs_flash zephyr_nvs_vendor
)

# Scan target: the only part of the Zephyr NVS adapter that knows the scanner.
flash_durability_add_module(zephyr_nvs_scan_target
    SOURCES src/scan_target.c
    DEPENDS zephyr_nvs_kv scan
)
