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

# The FlashDB write granularity in bits is fixed at compile time: 1 for NOR flash, programmed one byte
# at a time (the default), or 32 for a device whose program unit is a four-byte word. A build tree
# takes one value.
set(FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS 1 CACHE STRING
    "FlashDB write granularity in bits: 1 (one byte programs) or 32 (four-byte program units)")
if(NOT FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS MATCHES "^(1|32)$")
    message(FATAL_ERROR "FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS must be 1 or 32: "
                        "${FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS}")
endif()
target_compile_definitions(flashdb_vendor PUBLIC
    FLASHDB_KV_WRITE_GRAN_BITS=${FLASH_DURABILITY_FLASHDB_WRITE_GRAN_BITS})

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
# The NVS store that the adapter links: the pinned one, unless the option below names a pre-fix tree.
set(zephyr_nvs_store_vendor zephyr_nvs_vendor)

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

# One store compiled from a zephyr-at-<commit> tree of docs/third-party.md, for the regressions that run
# on a tree of parent commits. Both options are empty by default, and then nothing is compiled from a
# tree. The layout of the sources differs between trees, so each tree lists its own CRC8 path.
set(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE "" CACHE STRING
    "Folder under third_party/ of the zephyr-at-<commit> tree to compile a store from; empty for none")
set(FLASH_DURABILITY_ZEPHYR_PREFIX_STORE "" CACHE STRING
    "Store to compile from that tree: nvs or zms")

if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE)
    if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE STREQUAL "zephyr-at-f1c83bca")
        set(prefix_crc8_source lib/crc/crc8_sw.c)
    elseif(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE STREQUAL "zephyr-at-c200ff1e")
        set(prefix_crc8_source subsys/crc/crc8_sw.c)
    elseif(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE MATCHES "^zephyr-at-(50ed105d|c387a0dd)$")
        set(prefix_crc8_source lib/os/crc8_sw.c)
    elseif(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE STREQUAL "zephyr")
        # The pinned tree itself: the option builds its store, so the regressions run on it as well.
        set(prefix_crc8_source subsys/crc/crc8_sw.c)
    else()
        message(FATAL_ERROR "FLASH_DURABILITY_ZEPHYR_PREFIX_TREE names no tree of docs/third-party.md: "
                            "${FLASH_DURABILITY_ZEPHYR_PREFIX_TREE}")
    endif()
    set(prefix_attach "")
    if(FLASH_DURABILITY_ZEPHYR_PREFIX_STORE STREQUAL "nvs")
        if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE MATCHES "^zephyr-at-(50ed105d|c387a0dd)$")
            # These trees predate nvs_mount: they name the API fs/nvs.h and attach the device by name.
            set(prefix_compat ${PROJECT_SOURCE_DIR}/adapters/zephyr_nvs/compat-unprefixed
                ${PROJECT_SOURCE_DIR}/adapters/zephyr_nvs/compat)
            set(prefix_attach ${PROJECT_SOURCE_DIR}/adapters/zephyr_nvs/src/prefix_tree_attach.c)
            set(zephyr_nvs_prefix_api_old TRUE)
        elseif(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE STREQUAL "zephyr")
            set(prefix_compat ${PROJECT_SOURCE_DIR}/adapters/zephyr_nvs/compat)
        else()
            set(prefix_compat ${PROJECT_SOURCE_DIR}/adapters/zephyr_nvs/compat-fs-api
                ${PROJECT_SOURCE_DIR}/adapters/zephyr_nvs/compat)
        endif()
    elseif(FLASH_DURABILITY_ZEPHYR_PREFIX_STORE STREQUAL "zms")
        set(prefix_compat ${PROJECT_SOURCE_DIR}/adapters/zms/compat)
    else()
        message(FATAL_ERROR "FLASH_DURABILITY_ZEPHYR_PREFIX_STORE must be nvs or zms: "
                            "${FLASH_DURABILITY_ZEPHYR_PREFIX_STORE}")
    endif()

    set(prefix_tree ${PROJECT_SOURCE_DIR}/third_party/${FLASH_DURABILITY_ZEPHYR_PREFIX_TREE})
    if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE STREQUAL "zephyr")
        set(prefix_store_dir kvss)
    else()
        set(prefix_store_dir fs)
    endif()
    set(prefix_sources
        ${prefix_tree}/subsys/${prefix_store_dir}/${FLASH_DURABILITY_ZEPHYR_PREFIX_STORE}/${FLASH_DURABILITY_ZEPHYR_PREFIX_STORE}.c
        ${prefix_tree}/${prefix_crc8_source}
        ${prefix_attach})
    foreach(prefix_source IN LISTS prefix_sources)
        if(NOT EXISTS ${prefix_source})
            message(FATAL_ERROR "The tree is not checked out at its commit, or lacks ${prefix_source}. "
                                "Check the tree out as docs/third-party.md describes.")
        endif()
    endforeach()

    add_library(zephyr_prefix_store_vendor STATIC ${prefix_sources})
    target_include_directories(zephyr_prefix_store_vendor SYSTEM PUBLIC
        ${prefix_compat}
        ${prefix_tree}/include
    )
    if(FLASH_DURABILITY_ZEPHYR_PREFIX_STORE STREQUAL "nvs")
        target_link_libraries(zephyr_prefix_store_vendor PUBLIC zephyr_nvs_flash)
        set(zephyr_nvs_store_vendor zephyr_prefix_store_vendor)
    endif()
endif()
