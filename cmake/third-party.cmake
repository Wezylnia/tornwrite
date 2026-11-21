# Library targets for the pinned Git submodules under third_party/. Their sources are compiled
# without the project warning set and are never modified.

# Zero-initialises the automatic variables of a vendor target, so that its code never reads a stack byte
# that it did not write. The flag applies to C and to C++ sources.
function(flash_durability_vendor_compile_flags target)
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:-ftrivial-auto-var-init=zero>)
endfunction()

add_library(unity STATIC ${PROJECT_SOURCE_DIR}/third_party/unity/src/unity.c)
target_include_directories(unity PUBLIC ${PROJECT_SOURCE_DIR}/third_party/unity/src)

add_library(littlefs_vendor STATIC
    ${PROJECT_SOURCE_DIR}/third_party/littlefs/lfs.c
    ${PROJECT_SOURCE_DIR}/third_party/littlefs/lfs_util.c
)
target_include_directories(littlefs_vendor SYSTEM PUBLIC ${PROJECT_SOURCE_DIR}/third_party/littlefs)

# The block-device emulator of the library's test runner: erase values, power-loss hook and bad
# blocks. Its one source file is compiled from the pinned tree without the project warning set.
add_library(littlefs_emubd_vendor STATIC ${PROJECT_SOURCE_DIR}/third_party/littlefs/bd/lfs_emubd.c)
target_link_libraries(littlefs_emubd_vendor PUBLIC littlefs_vendor)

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

# EasyFlash environment store. The port functions, the logging functions and the configuration
# header are in adapters/easyflash; the vendor's port file is not compiled. The configuration
# directory comes first on the include path, so its ef_cfg.h replaces the vendor template.
add_library(easyflash_vendor_raw STATIC
    ${PROJECT_SOURCE_DIR}/third_party/easyflash/easyflash/src/easyflash.c
    ${PROJECT_SOURCE_DIR}/third_party/easyflash/easyflash/src/ef_env.c
    ${PROJECT_SOURCE_DIR}/third_party/easyflash/easyflash/src/ef_utils.c
)
target_include_directories(easyflash_vendor_raw SYSTEM PUBLIC
    ${PROJECT_SOURCE_DIR}/adapters/easyflash/config
    ${PROJECT_SOURCE_DIR}/third_party/easyflash/easyflash/inc
)
# ef_env.c:534 compares an unsigned 32-bit length with ~0UL. Clang reports that comparison as always
# false; the library's code is not edited, so only that clang check is disabled for this target.
target_compile_options(easyflash_vendor_raw PRIVATE
    $<$<C_COMPILER_ID:Clang>:-Wno-tautological-constant-out-of-range-compare>)
# The sanitizers stay on for the library's objects, except for three parts. Global instrumentation
# moves the library's zero-initialised state from .bss to .data, out of the reach of the reset, so it
# is turned off. Use-after-scope reports a defect of the library in del_env (ef_env.c, outside the
# medium models), so it is turned off too. The shift-base check of UBSan reports a left shift in
# ef_env.c that the library performs, so it is turned off as well. Stack and heap checks and the other
# UBSan checks stay on.
if(FLASH_DURABILITY_ENABLE_SANITIZERS)
    target_compile_options(easyflash_vendor_raw PRIVATE
        $<$<C_COMPILER_ID:GNU>:--param;asan-globals=0>
        $<$<C_COMPILER_ID:Clang>:-mllvm;-asan-globals=0>
        -fno-sanitize-address-use-after-scope
        -fno-sanitize=shift-base)
endif()
# The library keeps its mutable state in .bss; scripts/check-easyflash-state.sh checks that no named
# symbol of the archive is in .data (the sanitizers' anonymous data is allowed). The archive's objects
# are linked into one relocatable object whose .bss is renamed to the
# section easyflash_state. The linker then defines __start_easyflash_state and __stop_easyflash_state,
# which the adapter uses to zero the state at each create.
set(easyflash_state_object ${CMAKE_BINARY_DIR}/easyflash/easyflash_state.o)
add_custom_command(
    OUTPUT ${easyflash_state_object}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/easyflash
    COMMAND ${CMAKE_LINKER} -r -o ${easyflash_state_object} --whole-archive
            $<TARGET_FILE:easyflash_vendor_raw> --no-whole-archive
    COMMAND ${CMAKE_OBJCOPY} --rename-section .bss=easyflash_state ${easyflash_state_object}
    DEPENDS easyflash_vendor_raw
    VERBATIM)
set_source_files_properties(${easyflash_state_object} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
add_library(easyflash_vendor STATIC ${easyflash_state_object})
set_target_properties(easyflash_vendor PROPERTIES LINKER_LANGUAGE C)
target_include_directories(easyflash_vendor SYSTEM PUBLIC
    ${PROJECT_SOURCE_DIR}/adapters/easyflash/config
    ${PROJECT_SOURCE_DIR}/third_party/easyflash/easyflash/inc
)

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

# LevelX NOR flash manager in its standalone mode, without the extended cache. The driver calls take
# the control block, so the flash driver of the adapter reaches its state through the driver
# information pointer. LevelX names ULONG `unsigned long`, 64 bits on a 64-bit host, and stores
# flash words of ULONG; adapters/levelx/config/levelx_types.h, included before every file, makes it
# 32 bits. The library's simulator driver is not compiled. The shift-base check of UBSan reports a
# left shift of 1 by 31 places in lx_nor_flash_open_extended.c for a block of 31 sectors, so it is
# turned off for the library's objects; the other checks stay on.
set(levelx_source_dir ${PROJECT_SOURCE_DIR}/third_party/levelx/common/src)
add_library(levelx_vendor STATIC
    ${levelx_source_dir}/lx_nor_flash_block_reclaim.c
    ${levelx_source_dir}/lx_nor_flash_close.c
    ${levelx_source_dir}/lx_nor_flash_defragment.c
    ${levelx_source_dir}/lx_nor_flash_driver_block_erase.c
    ${levelx_source_dir}/lx_nor_flash_driver_read.c
    ${levelx_source_dir}/lx_nor_flash_driver_write.c
    ${levelx_source_dir}/lx_nor_flash_extended_cache_enable.c
    ${levelx_source_dir}/lx_nor_flash_format.c
    ${levelx_source_dir}/lx_nor_flash_initialize.c
    ${levelx_source_dir}/lx_nor_flash_logical_sector_find.c
    ${levelx_source_dir}/lx_nor_flash_next_block_to_erase_find.c
    ${levelx_source_dir}/lx_nor_flash_open.c
    ${levelx_source_dir}/lx_nor_flash_open_extended.c
    ${levelx_source_dir}/lx_nor_flash_partial_defragment.c
    ${levelx_source_dir}/lx_nor_flash_physical_sector_allocate.c
    ${levelx_source_dir}/lx_nor_flash_sector_mapping_cache_invalidate.c
    ${levelx_source_dir}/lx_nor_flash_sector_read.c
    ${levelx_source_dir}/lx_nor_flash_sector_release.c
    ${levelx_source_dir}/lx_nor_flash_sector_write.c
    ${levelx_source_dir}/lx_nor_flash_system_error.c
)
target_include_directories(levelx_vendor SYSTEM PUBLIC
    ${PROJECT_SOURCE_DIR}/third_party/levelx/common/inc
)
target_compile_definitions(levelx_vendor PUBLIC
    LX_STANDALONE_ENABLE
    LX_NOR_ENABLE_CONTROL_BLOCK_FOR_DRIVER_INTERFACE
    LX_NOR_DISABLE_EXTENDED_CACHE
)
target_compile_options(levelx_vendor PUBLIC
    "SHELL:-include ${PROJECT_SOURCE_DIR}/adapters/levelx/config/levelx_types.h")
if(FLASH_DURABILITY_ENABLE_SANITIZERS)
    target_compile_options(levelx_vendor PRIVATE -fno-sanitize=shift-base)
endif()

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

# Zephyr settings over its FCB backend: the settings and FCB sources, and the CRC8 routine of the FCB
# entries. The Zephyr headers these sources include from outside the checked-out files come from
# adapters/zephyr_settings/compat, which is searched before Zephyr's own include directory. The flash
# areas that the backend opens are the zephyr_settings_flash target. The two CONFIG_ macros are the
# ones the compiled sources test; settings_backend_init is compiled but never called, and the store
# sets its own FCB magic.
add_library(zephyr_settings_vendor STATIC
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/settings/src/settings.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/settings/src/settings_store.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/settings/src/settings_line.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/settings/src/settings_fcb.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/fs/fcb/fcb.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/fs/fcb/fcb_append.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/fs/fcb/fcb_elem_info.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/fs/fcb/fcb_getnext.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/fs/fcb/fcb_rotate.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/fs/fcb/fcb_walk.c
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/crc/crc8_sw.c
)
target_include_directories(zephyr_settings_vendor SYSTEM PUBLIC
    ${PROJECT_SOURCE_DIR}/adapters/zephyr_settings/compat
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/include
    ${PROJECT_SOURCE_DIR}/third_party/zephyr/subsys/settings/include
)
target_link_libraries(zephyr_settings_vendor PUBLIC zephyr_settings_flash)
target_compile_definitions(zephyr_settings_vendor PRIVATE
    CONFIG_SETTINGS_FCB_NUM_AREAS=1
    CONFIG_SETTINGS_FCB_MAGIC=0x5E7F3C0DU
)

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
set(FLASH_DURABILITY_ZEPHYR_TREE_ROOT "${PROJECT_SOURCE_DIR}/third_party" CACHE PATH
    "Folder that holds the zephyr-at-<commit> trees that FLASH_DURABILITY_ZEPHYR_PREFIX_TREE names")

if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE)
    if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE STREQUAL "zephyr-at-f1c83bca")
        set(prefix_crc8_source lib/crc/crc8_sw.c)
    elseif(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE MATCHES "^zephyr-at-(1c128d59|c200ff1e)$")
        set(prefix_crc8_source subsys/crc/crc8_sw.c)
    elseif(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE MATCHES "^zephyr-at-(004296ca|50ed105d|c387a0dd)$")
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
        if(FLASH_DURABILITY_ZEPHYR_PREFIX_TREE MATCHES "^zephyr-at-(004296ca|50ed105d|c387a0dd)$")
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

    set(prefix_tree ${FLASH_DURABILITY_ZEPHYR_TREE_ROOT}/${FLASH_DURABILITY_ZEPHYR_PREFIX_TREE})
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

foreach(vendor_target IN ITEMS unity littlefs_vendor littlefs_emubd_vendor flashdb_vendor
                               easyflash_vendor_raw easyflash_vendor spiffs_vendor levelx_vendor
                               zephyr_nvs_vendor zephyr_settings_vendor zms_vendor zephyr_prefix_store_vendor)
    if(TARGET ${vendor_target})
        flash_durability_vendor_compile_flags(${vendor_target})
    endif()
endforeach()
