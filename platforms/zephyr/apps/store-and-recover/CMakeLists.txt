# The store-and-recover program of platforms/programs on Zephyr, as an application for native_sim.
# platforms/zephyr/run-native-sim.sh builds it with the module and runs it.
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(store_and_recover LANGUAGES C)

target_sources(app PRIVATE src/main.c)
