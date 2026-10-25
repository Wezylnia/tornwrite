# Library targets for the pinned Git submodules under third_party/. Their sources are compiled
# without the project warning set and are never modified.

add_library(unity STATIC ${PROJECT_SOURCE_DIR}/third_party/unity/src/unity.c)
target_include_directories(unity PUBLIC ${PROJECT_SOURCE_DIR}/third_party/unity/src)

add_library(littlefs_vendor STATIC
    ${PROJECT_SOURCE_DIR}/third_party/littlefs/lfs.c
    ${PROJECT_SOURCE_DIR}/third_party/littlefs/lfs_util.c
)
target_include_directories(littlefs_vendor SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/third_party/littlefs)

# FlashDB key-value database and the Flash Abstraction Layer it reads through. The adapter's
# configuration headers come from adapters/flashdb/config.
add_library(flashdb_vendor STATIC
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/src/fdb.c
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/src/fdb_kvdb.c
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/src/fdb_utils.c
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/port/fal/src/fal.c
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/port/fal/src/fal_flash.c
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/port/fal/src/fal_partition.c
)
target_include_directories(flashdb_vendor SYSTEM PUBLIC
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/inc
    ${PROJECT_SOURCE_DIR}/third_party/flashdb/port/fal/inc
    ${PROJECT_SOURCE_DIR}/adapters/flashdb/config
)
# FAL prints a size_t with a signed field width in its partition loader. The warning is in the
# pinned code, which is not edited, so only that format check is disabled for this target.
target_compile_options(flashdb_vendor PRIVATE -Wno-format)

# SPIFFS file system used as a key-value store. The adapter's configuration header comes from
# adapters/spiffs/config.
add_library(spiffs_vendor STATIC
    ${PROJECT_SOURCE_DIR}/third_party/spiffs/src/spiffs_cache.c
    ${PROJECT_SOURCE_DIR}/third_party/spiffs/src/spiffs_check.c
    ${PROJECT_SOURCE_DIR}/third_party/spiffs/src/spiffs_gc.c
    ${PROJECT_SOURCE_DIR}/third_party/spiffs/src/spiffs_hydrogen.c
    ${PROJECT_SOURCE_DIR}/third_party/spiffs/src/spiffs_nucleus.c
)
target_include_directories(spiffs_vendor SYSTEM PUBLIC
    ${PROJECT_SOURCE_DIR}/third_party/spiffs/src
    ${PROJECT_SOURCE_DIR}/adapters/spiffs/config
)

# Zephyr NVS and the CRC8 routine that checks its entries. The Zephyr headers these sources include
# from outside the checked-out files come from adapters/zephyr_nvs/compat, which is searched before
# Zephyr's own include directory; the flash driver they call is the zephyr_nvs_flash target.
add_library(zephyr_nvs_vendor STATIC
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/kvss/nvs/nvs.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/crc/crc8_sw.c
)
target_include_directories(zephyr_nvs_vendor SYSTEM PUBLIC
    ${PROJECT_SOURCE_DIR}/adapters/zephyr_nvs/compat
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/include
)
target_link_libraries(zephyr_nvs_vendor PUBLIC zephyr_nvs_flash)

# Zephyr ZMS and the CRC8 routine that its entries use. The Zephyr headers these sources include from
# outside the checked-out files come from adapters/zms/compat, which is searched before Zephyr's own
# include directory; the flash driver they call is the zms_flash target.
add_library(zms_vendor STATIC
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/kvss/zms/zms.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/crc/crc8_sw.c
)
target_include_directories(zms_vendor SYSTEM PUBLIC
    ${PROJECT_SOURCE_DIR}/adapters/zms/compat
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/include
)
target_link_libraries(zms_vendor PUBLIC zms_flash)
