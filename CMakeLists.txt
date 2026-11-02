cmake_minimum_required(VERSION 3.25)

project(flash_durability LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
endif()

include(cmake/build-options.cmake)
include(cmake/third-party.cmake)
include(CTest)

add_subdirectory(engine)
add_subdirectory(harness)
add_subdirectory(adapters)
add_subdirectory(tools)
add_subdirectory(platforms/programs)
add_subdirectory(demo)

if(BUILD_TESTING)
    include(cmake/testing.cmake)
    add_subdirectory(tests)
endif()
