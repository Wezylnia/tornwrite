# Zephyr settings over its FCB backend. The settings and FCB sources are compiled from the pinned
# submodule by the zephyr_settings_vendor target of cmake/third-party.cmake. The flash areas that the
# backend opens are implemented on the simulated flash by zephyr_settings_flash.
flash_durability_add_module(zephyr_settings_flash
    SOURCES src/settings_flash.c
    DEPENDS flashsim
)
target_include_directories(zephyr_settings_flash SYSTEM PUBLIC compat)

flash_durability_add_module(zephyr_settings_kv
    SOURCES src/zephyr_settings_kv.c
    DEPENDS flashsim kvapi zephyr_settings_flash zephyr_settings_vendor
)

# Scan target: the only part of the Zephyr settings adapter that knows the scanner.
flash_durability_add_module(zephyr_settings_scan_target
    SOURCES src/scan_target.c
    DEPENDS zephyr_settings_kv scan
)
