# The flashkv engine as a Zephyr module: the engine's sources and the flash area port, and the
# programs that every RTOS platform runs when CONFIG_FLASHKV_PROGRAMS is set. The sources of the
# repository are compiled with the project's warnings as errors.
if(CONFIG_FLASHKV)
    set(FLASHKV_ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)
    file(GLOB FLASHKV_ENGINE_SOURCES ${FLASHKV_ROOT}/engine/src/*.c)
    set(FLASHKV_SOURCES ${FLASHKV_ENGINE_SOURCES} ${CMAKE_CURRENT_LIST_DIR}/src/flash_area_port.c
        ${CMAKE_CURRENT_LIST_DIR}/src/zephyr_lock.c ${CMAKE_CURRENT_LIST_DIR}/src/zephyr_clock.c)
    if(CONFIG_FLASHKV_PROGRAMS)
        list(APPEND FLASHKV_SOURCES ${FLASHKV_ROOT}/platforms/programs/src/shared_store_checks.c
            ${FLASHKV_ROOT}/platforms/programs/src/store_recover.c
            ${FLASHKV_ROOT}/platforms/programs/src/time_series_program.c)
        zephyr_include_directories(${FLASHKV_ROOT}/platforms/programs/include)
    endif()

    zephyr_library_named(flashkv)
    zephyr_library_sources(${FLASHKV_SOURCES})
    zephyr_library_include_directories(${FLASHKV_ROOT}/engine/src)
    zephyr_include_directories(${FLASHKV_ROOT}/engine/include ${CMAKE_CURRENT_LIST_DIR}/include)
    set_source_files_properties(${FLASHKV_SOURCES} PROPERTIES COMPILE_OPTIONS
        "-Wall;-Wextra;-Wshadow;-Wconversion;-Wsign-conversion;-Wstrict-prototypes;-Werror")
    # Zephyr's own headers do not build under the project's conversion warnings, so the port reads
    # them as system headers; the port's own lines keep every warning.
    foreach(port_source flash_area_port.c zephyr_lock.c zephyr_clock.c)
        set_property(SOURCE ${CMAKE_CURRENT_LIST_DIR}/src/${port_source} APPEND PROPERTY
            COMPILE_OPTIONS "-isystem${ZEPHYR_BASE}/include")
    endforeach()
endif()
