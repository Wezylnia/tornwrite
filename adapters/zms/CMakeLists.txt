# Zephyr ZMS over flashsim. This directory holds the flash driver that ZMS calls, the compatibility
# headers for the Zephyr headers that the pinned sources include, and the kvapi adapter; the library
# sources are compiled from the pinned submodule by the zms_vendor target.
flash_durability_add_module(zms_flash
    SOURCES src/flash_device.c
    DEPENDS flashsim kvapi
)
target_include_directories(zms_flash SYSTEM PUBLIC compat)

flash_durability_add_module(zms_kv
    SOURCES src/zms_kv.c
    DEPENDS flashsim kvapi zms_flash zms_vendor
)

# Scan target: the only part of the ZMS adapter that knows the scanner.
flash_durability_add_module(zms_scan_target
    SOURCES src/scan_target.c
    DEPENDS zms_kv scan
)
