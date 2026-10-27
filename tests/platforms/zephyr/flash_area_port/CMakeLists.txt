# The Unity tests of the flash area port of platforms/zephyr, as a Zephyr application for native_sim.
# platforms/zephyr/run-native-sim.sh builds it with the module and runs it.
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(flash_area_port_tests LANGUAGES C)

set(REPOSITORY_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../..)
target_sources(app PRIVATE test_flash_area_port.c ${REPOSITORY_ROOT}/third_party/unity/src/unity.c)
target_include_directories(app PRIVATE ${REPOSITORY_ROOT}/third_party/unity/src)
