# ESP-IDF NVS over flashsim: the library target of the NVS component, the partition shim over the
# flash and the kvapi adapter. The NVS component of ESP-IDF is written in C++, so this file is the
# one place of the build that enables the C++ compiler, and only the third-party sources of the
# esp_idf_nvs_vendor target below are compiled with it; the shim and the adapter are C11. The compatibility headers in compat/ replace the
# ESP-IDF headers that the component includes and the sparse checkout leaves out.
enable_language(CXX)
include(CheckCXXCompilerFlag)

set(ESP_IDF_DIR ${PROJECT_SOURCE_DIR}/third_party/esp-idf)
set(NVS_FLASH_DIR ${ESP_IDF_DIR}/components/nvs_flash)

# The C++ standard of the host build of ESP-IDF: the first of these that the compiler accepts, in the
# order of __linux_build_set_lang_version in tools/cmake/build.cmake.
set(esp_idf_nvs_cxx_standard "")
foreach(cxx_version gnu++2b gnu++20 gnu++2a gnu++17 gnu++14)
    string(MAKE_C_IDENTIFIER "esp_idf_nvs_accepts_${cxx_version}" accepted_variable)
    check_cxx_compiler_flag("-std=${cxx_version}" ${accepted_variable})
    if(${accepted_variable})
        set(esp_idf_nvs_cxx_standard ${cxx_version})
        break()
    endif()
endforeach()
if(esp_idf_nvs_cxx_standard STREQUAL "")
    message(FATAL_ERROR "The C++ compiler accepts none of the standards of the ESP-IDF host build")
endif()

if(CCACHE_PROGRAM)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

# The C++ sources of the nvs_flash component that its host build compiles (components/nvs_flash/
# CMakeLists.txt, target linux), without the bootloader reader nvs_bootloader.c, which the C
# interface of nvs.h and nvs_flash.h does not reach, and the host CRC32 routine of esp_rom
# (components/esp_rom/linux/esp_rom_crc.c) that checks the NVS entries. The sources are compiled
# as they are, with the flags of the host build and without the project warnings:
# - C++: the standard chosen above, no exceptions and no RTTI (the defaults of
#   COMPILER_CXX_EXCEPTIONS and COMPILER_CXX_RTTI in the top-level CMakeLists.txt of ESP-IDF);
# - C: gnu17, the first C standard of the host build;
# - both: each function and each object in a section of its own, as below;
# - ESP_PLATFORM, which the ESP-IDF build defines for every component (tools/cmake/build.cmake),
#   and LINUX_TARGET, which the component defines for its host build.
add_library(esp_idf_nvs_vendor STATIC
    ${NVS_FLASH_DIR}/src/nvs_api.cpp
    ${NVS_FLASH_DIR}/src/nvs_cxx_api.cpp
    ${NVS_FLASH_DIR}/src/nvs_item_hash_list.cpp
    ${NVS_FLASH_DIR}/src/nvs_page.cpp
    ${NVS_FLASH_DIR}/src/nvs_pagemanager.cpp
    ${NVS_FLASH_DIR}/src/nvs_storage.cpp
    ${NVS_FLASH_DIR}/src/nvs_handle_simple.cpp
    ${NVS_FLASH_DIR}/src/nvs_handle_locked.cpp
    ${NVS_FLASH_DIR}/src/nvs_partition.cpp
    ${NVS_FLASH_DIR}/src/nvs_partition_lookup.cpp
    ${NVS_FLASH_DIR}/src/nvs_partition_manager.cpp
    ${NVS_FLASH_DIR}/src/nvs_types.cpp
    ${NVS_FLASH_DIR}/src/nvs_platform.cpp
    ${ESP_IDF_DIR}/components/esp_rom/linux/esp_rom_crc.c
)
set_target_properties(esp_idf_nvs_vendor PROPERTIES C_STANDARD 17 C_EXTENSIONS ON)
target_compile_options(esp_idf_nvs_vendor PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-std=${esp_idf_nvs_cxx_standard} -fno-exceptions -fno-rtti>
    -ffunction-sections -fdata-sections
)
# The ESP-IDF build compiles every component with -ffunction-sections and -fdata-sections and links
# with --gc-sections (tools/cmake/build.cmake and the top-level CMakeLists.txt of ESP-IDF), and the
# host build of NVS needs it: the secure init path of nvs_partition_manager.cpp, which the adapter
# never calls, names the encrypted partition lookup that nvs_partition_lookup.cpp leaves out for
# LINUX_TARGET. Every executable that links NVS drops the unused sections in the same way.
target_link_options(esp_idf_nvs_vendor INTERFACE -Wl,--gc-sections)
target_compile_definitions(esp_idf_nvs_vendor PRIVATE ESP_PLATFORM LINUX_TARGET)
flash_durability_vendor_compile_flags(esp_idf_nvs_vendor)
target_include_directories(esp_idf_nvs_vendor SYSTEM PUBLIC ${NVS_FLASH_DIR}/include)
target_include_directories(esp_idf_nvs_vendor SYSTEM PRIVATE
    ${NVS_FLASH_DIR}/private_include
    ${ESP_IDF_DIR}/components/esp_rom/include
)
# The executables that link NVS are C programs, linked by the C compiler, so the library names the
# runtime libraries that the C++ compiler links on its own (libstdc++ among them).
target_link_libraries(esp_idf_nvs_vendor INTERFACE ${CMAKE_CXX_IMPLICIT_LINK_LIBRARIES})
target_link_libraries(esp_idf_nvs_vendor PUBLIC esp_idf_nvs_partition)

# The partition calls of ESP-IDF that NVS makes, on a flashsim device. Its include directories bring
# the compatibility headers and the ESP-IDF headers of the partition interface to every target that
# uses NVS.
flash_durability_add_module(esp_idf_nvs_partition
    SOURCES src/partition.c
    DEPENDS flashsim
)
target_include_directories(esp_idf_nvs_partition SYSTEM PUBLIC
    compat
    ${ESP_IDF_DIR}/components/esp_common/include
    ${ESP_IDF_DIR}/components/esp_partition/include
)

flash_durability_add_module(esp_idf_nvs_kv
    SOURCES src/esp_idf_nvs_kv.c
    DEPENDS flashsim kvapi esp_idf_nvs_partition esp_idf_nvs_vendor
)

# Scan target: the only part of the ESP-IDF NVS adapter that knows the scanner.
flash_durability_add_module(esp_idf_nvs_scan_target
    SOURCES src/scan_target.c
    DEPENDS esp_idf_nvs_kv scan
)
