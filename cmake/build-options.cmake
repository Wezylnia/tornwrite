# Project-wide build options and the helpers that every module uses.

option(FLASH_DURABILITY_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(FLASH_DURABILITY_ENABLE_COVERAGE "Instrument the build for gcov line coverage" OFF)
option(FLASH_DURABILITY_ENABLE_FUZZERS
       "Build the libFuzzer targets, with coverage feedback and the sanitizers (Clang only)" OFF)

if(FLASH_DURABILITY_ENABLE_SANITIZERS OR FLASH_DURABILITY_ENABLE_COVERAGE)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        message(FATAL_ERROR "Sanitizers and coverage require GCC or Clang")
    endif()
endif()

if(FLASH_DURABILITY_ENABLE_SANITIZERS)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

if(FLASH_DURABILITY_ENABLE_FUZZERS)
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang")
        message(FATAL_ERROR "The fuzzers require Clang")
    endif()
    if(FLASH_DURABILITY_ENABLE_SANITIZERS OR FLASH_DURABILITY_ENABLE_COVERAGE)
        message(FATAL_ERROR "The fuzzers bring their own sanitizers and exclude the coverage build")
    endif()
    add_compile_options(-fsanitize=fuzzer-no-link,address,undefined
                        -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

if(FLASH_DURABILITY_ENABLE_COVERAGE)
    add_compile_options(--coverage)
    add_link_options(--coverage)
endif()

# Turns every compiler warning that the project relies on into an error for `target_name`.
function(flash_durability_enable_warnings target_name)
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target_name} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wconversion
            -Wsign-conversion
            -Wstrict-prototypes
            -Werror
        )
    endif()
endfunction()

# Defines one module as a static library. Sources are given relative to the module directory,
# public headers live in its include/ directory, and DEPENDS lists the modules it may use.
function(flash_durability_add_module name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "SOURCES;DEPENDS")
    add_library(${name} STATIC ${ARG_SOURCES})
    target_include_directories(${name} PUBLIC include)
    target_link_libraries(${name} PUBLIC ${ARG_DEPENDS})
    flash_durability_enable_warnings(${name})
endfunction()
