# EasyFlash environment store over flashsim. The library sources are compiled from the pinned
# submodule by the easyflash_vendor target.
flash_durability_add_module(easyflash_kv
    SOURCES src/easyflash_kv.c
    DEPENDS flashsim kvapi easyflash_vendor
)
