# The time-series program of platforms/zephyr, as an application for native_sim: a time-series store on
# the simulated flash, with the clock of k_uptime_get. platforms/zephyr/run-native-sim.sh builds it with
# the module and runs it.
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(time_series_clock LANGUAGES C)

target_sources(app PRIVATE src/main.c)
