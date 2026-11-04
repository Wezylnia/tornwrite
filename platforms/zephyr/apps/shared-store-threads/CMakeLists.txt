# The shared-store program of platforms/zephyr, as an application for native_sim: a writer thread and a
# reader thread share one store on the simulated flash. platforms/zephyr/run-native-sim.sh builds it
# with the module and runs it.
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(shared_store_threads LANGUAGES C)

target_sources(app PRIVATE src/main.c)
