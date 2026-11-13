# Zephyr NVS over flashsim. This directory holds the flash driver that NVS calls, the compatibility
# headers for the Zephyr headers that the pinned sources include, and the kvapi adapter; the library
# sources are compiled from the pinned submodule by the zephyr_nvs_vendor target, or from a pre-fix
# tree by the option of cmake/third-party.cmake, which sets zephyr_nvs_store_vendor to that store.
flash_durability_add_module(zephyr_nvs_flash
    SOURCES src/flash_device.c
    DEPENDS flashsim
)
target_include_directories(zephyr_nvs_flash SYSTEM PUBLIC compat)

flash_durability_add_module(zephyr_nvs_kv
    SOURCES src/zephyr_nvs_kv.c
    DEPENDS flashsim kvapi zephyr_nvs_flash ${zephyr_nvs_store_vendor}
)
# The trees before nvs_mount keep the sector size and count of nvs_fs in 16-bit fields.
if(zephyr_nvs_prefix_api_old)
    target_compile_definitions(zephyr_nvs_kv PRIVATE ZEPHYR_NVS_SECTOR_FIELDS_16_BIT)
endif()

# Scan target: the only part of the Zephyr NVS adapter that knows the scanner.
flash_durability_add_module(zephyr_nvs_scan_target
    SOURCES src/scan_target.c
    DEPENDS zephyr_nvs_kv scan
)
