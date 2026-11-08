# The programs that every RTOS platform runs, independent of the RTOS. A platform calls them from its
# own tasks with its flash port and its console.
flash_durability_add_module(platform_programs
    SOURCES src/decimal_text.c src/shared_store_checks.c src/stack_margin.c src/store_recover.c
            src/tick_clock.c src/time_series_program.c
    DEPENDS flashkv
)
