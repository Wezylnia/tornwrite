# SPIFFS key-value store over flashsim. The library sources are compiled from the pinned submodule
# by the spiffs_vendor target.
flash_durability_add_module(spiffs_kv
    SOURCES src/spiffs_kv.c
    DEPENDS flashsim kvapi spiffs_vendor
)
