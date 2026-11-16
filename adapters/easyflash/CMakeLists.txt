# EasyFlash environment store over flashsim. The library sources are compiled from the pinned
# submodule by the easyflash_vendor target.
flash_durability_add_module(easyflash_kv
    SOURCES src/easyflash_kv.c
    DEPENDS flashsim kvapi easyflash_vendor
)

# Scan target: the only part of the EasyFlash adapter that knows the scanner.
flash_durability_add_module(easyflash_scan_target
    SOURCES src/scan_target.c
    DEPENDS easyflash_kv scan
)
